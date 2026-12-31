// One virtual board: implements the Arduino/ESP-IDF shims plus the display_*
// API (replacing display.ino and display_async.cpp), then runs the unmodified
// firmware's setup()/loop().

#include <Arduino.h>
#include <Preferences.h>
#include <TouchDrv.hpp>
#include <WiFi.h>
#include <errno.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_random.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "display_async.h"
#include "display_sketch.h"
#include "eye_sync.h"
#include "sim_shared.h"
#include "wifi_ota.h"

void setup();
void loop();

SimSerial Serial;
SimWiFi   WiFi;
TwoWire   Wire;

static SimShm*           s_shm;
static BoardShm*         s_me;
static int               s_side;
static int               s_radio_fd;
static uint64_t          s_boot_us;
static esp_now_recv_cb_t s_recv_cb;
static int               s_touch_irq = -1;
static uint8_t           s_channel   = 1;

// What goes over the simulated radio: sender, channel, data.
static const size_t kRadioHeader = 7;

// --- Time ------------------------------------------------------------------

static uint64_t host_us() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

// Work that happens in the background on real hardware (WiFi task).
static void background() {
  if (getppid() == 1) _exit(0);  // simulator window is gone

  uint8_t buf[kRadioHeader + ESP_NOW_MAX_DATA_LEN];
  ssize_t n;
  while ((n = recv(s_radio_fd, buf, sizeof(buf), MSG_DONTWAIT)) > (ssize_t)kRadioHeader) {
    if (!s_recv_cb) continue;  // not listening yet: packet is lost
    if (buf[6] != s_channel) continue;
    wifi_pkt_rx_ctrl_t ctrl = {};
    ctrl.rssi               = -38;
    esp_now_recv_info_t info = {};
    info.src_addr            = buf;
    info.rx_ctrl             = &ctrl;
    s_recv_cb(&info, buf + kRadioHeader, (int)(n - kRadioHeader));
  }
}

static void wait_until(uint64_t deadline_us) {
  for (;;) {
    background();
    const uint64_t now = host_us();
    if (now >= deadline_us) return;
    usleep((useconds_t)std::min<uint64_t>(deadline_us - now, 2000));
  }
}

uint32_t micros(void) { return (uint32_t)(host_us() - s_boot_us); }
uint32_t millis(void) { return (uint32_t)((host_us() - s_boot_us) / 1000u); }
void     delay(uint32_t ms) { wait_until(host_us() + ms * 1000ull); }
void     delayMicroseconds(uint32_t us) { wait_until(host_us() + us); }

// --- Core helpers (same algorithms as the ESP32 core / newlib) -------------

static bool     s_random_hw = true;
static uint64_t s_rand_state = 1;

uint32_t esp_random(void) {
  uint32_t v;
  getentropy(&v, sizeof(v));
  return v;
}

void randomSeed(unsigned long seed) {
  if (seed != 0) {
    s_rand_state = (uint32_t)seed;
    s_random_hw  = false;
  }
}

long random(long howbig) {
  if (howbig == 0) return 0;
  if (howbig < 0) return random(0, -howbig);
  uint32_t v;
  if (s_random_hw) {
    v = esp_random();
  } else {
    s_rand_state = s_rand_state * 6364136223846793005ull + 1;
    v            = (uint32_t)(s_rand_state >> 32) & 0x7FFFFFFFu;
  }
  return v % howbig;
}

long random(long howsmall, long howbig) {
  return howsmall >= howbig ? howsmall : random(howbig - howsmall) + howsmall;
}

long map(long x, long in_min, long in_max, long out_min, long out_max) {
  const long run = in_max - in_min;
  if (run == 0) return -1;
  return ((x - in_min) * (out_max - out_min)) / run + out_min;
}

// --- Serial ----------------------------------------------------------------

void SimSerial::write_text(const char* s) {
  static std::string line;
  for (; *s; s++) {
    line += *s;
    if (*s == '\n') {
      line.insert(0, s_side == EYE_SIDE_LEFT ? "[L] " : "[R] ");
      (void)!write(STDOUT_FILENO, line.data(), line.size());
      line.clear();
    }
  }
}

void SimSerial::printf(const char* fmt, ...) {
  char    buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  write_text(buf);
}

int SimSerial::available() { return (int)(s_me->serial_head - s_me->serial_tail); }

int SimSerial::read() {
  if (!available()) return -1;
  const uint32_t tail = s_me->serial_tail;
  const char     c    = s_me->serial_buf[tail % sizeof(s_me->serial_buf)];
  s_me->serial_tail   = tail + 1;
  return (uint8_t)c;
}

// --- Touch / GPIO ----------------------------------------------------------

void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t, uint8_t) {}
int  digitalRead(uint8_t pin) {
  return (pin == s_touch_irq && s_me->touch_down) ? LOW : HIGH;
}

void TouchDrvCST92xx::setPins(int, int irq) { s_touch_irq = irq; }
bool TouchDrvCST92xx::isPressed() { return s_me->touch_down; }
const TouchPoints& TouchDrvCST92xx::getTouchPoints() {
  points_.count_    = s_me->touch_down ? (s_me->second_down ? 2 : 1) : 0;
  points_.point_[0] = {(int16_t)s_me->touch_x, (int16_t)s_me->touch_y};
  points_.point_[1] = {(int16_t)(PANEL_WIDTH - 1 - s_me->touch_x), (int16_t)(PANEL_HEIGHT - 1 - s_me->touch_y)};
  return points_;
}

// --- MAC / ESP-NOW ---------------------------------------------------------

esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t) {
  static const uint8_t macs[2][6] = {{EYE_SIDE_MAC_LEFT}, {EYE_SIDE_MAC_RIGHT}};
  memcpy(mac, macs[s_side], 6);
  return ESP_OK;
}

esp_err_t esp_wifi_get_mac(wifi_interface_t, uint8_t mac[6]) {
  return esp_read_mac(mac, ESP_MAC_WIFI_STA);
}
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t) {
  s_channel = primary;
  return ESP_OK;
}
esp_err_t esp_wifi_set_country_code(const char*, bool) { return ESP_OK; }

esp_err_t esp_now_init(void) { return ESP_OK; }
esp_err_t esp_now_add_peer(const esp_now_peer_info_t*) { return ESP_OK; }
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb) {
  s_recv_cb = cb;
  return ESP_OK;
}

esp_err_t esp_now_send(const uint8_t*, const uint8_t* data, size_t len) {
  if (len > ESP_NOW_MAX_DATA_LEN) return ESP_FAIL;
  if (s_shm->link_down) return ESP_OK;  // broadcasts are never acknowledged
  uint8_t buf[kRadioHeader + ESP_NOW_MAX_DATA_LEN];
  esp_read_mac(buf, ESP_MAC_WIFI_STA);
  buf[6] = s_channel;
  memcpy(buf + kRadioHeader, data, len);
  (void)send(s_radio_fd, buf, len + kRadioHeader, MSG_DONTWAIT);
  return ESP_OK;
}

// --- Home network ----------------------------------------------------------
// Instead of wifi_ota.cpp: only the status, with rough times for search and login.

static uint32_t s_net_ms = 0;  // start of the search

void wifi_ota_init(void) {}
void wifi_ota_poll(void) {}
bool wifi_ota_scanning(void) { return false; }
void wifi_ota_leave(void) { s_net_ms = millis(); }
WifiStatus wifi_ota_status(void) {
  const uint8_t router = (uint8_t)s_shm->router;
  if (millis() - s_net_ms < 1500) return {WifiNet::SEARCHING, 0, 0};
  if (!router) return {WifiNet::NOT_FOUND, 0, 0};
  if (router != eye_sync_channel()) return {WifiNet::ELSEWHERE, -58, router};
  if (millis() - s_net_ms < 3500) return {WifiNet::CONNECTING, -58, router};
  return {WifiNet::CONNECTED, -58, router};
}

// --- Music -----------------------------------------------------------------
// music.cpp makes something up; the user can go to the next gap in it
// or switch the kick off and on, or have a drop or a full break at once.

uint32_t sim_music_skips(void) { return s_shm->music_skips; }
uint32_t sim_music_kick(void) { return s_shm->music_kick; }
uint32_t sim_music_drops(void) { return s_shm->music_drops; }
uint32_t sim_music_breaks(void) { return s_shm->music_breaks; }

// --- Settings memory -------------------------------------------------------

uint32_t Preferences::getUInt(const char* key, uint32_t fallback) {
  for (const auto& e : s_shm->nvs[s_side].entry) {
    if (!strcmp(e.key, key)) return e.value;
  }
  return fallback;
}

size_t Preferences::putUInt(const char* key, uint32_t v) {
  for (auto& e : s_shm->nvs[s_side].entry) {
    if (e.key[0] && strcmp(e.key, key)) continue;
    strncpy(e.key, key, sizeof(e.key) - 1);
    e.value = v;
    return 4;
  }
  return 0;
}

// --- Display ---------------------------------------------------------------

static uint16_t s_gram[PANEL_WIDTH * PANEL_HEIGHT];
static int32_t  s_win_x, s_win_y, s_win_w = PANEL_WIDTH, s_win_h = PANEL_HEIGHT;
static uint32_t s_pushed;
static uint64_t s_frame_start_us;

static void present() {
  const uint32_t back = s_me->front ^ 1u;
  memcpy(s_me->fb[back], s_gram, sizeof(s_gram));
  s_me->front = back;
}

void display_begin(void) { display_async_init(); }
void display_async_init(void) { Serial.println("sim: display init ok"); }
void display_setBrightness(uint8_t value) { s_me->brightness = value; }

void display_fillScreen(uint16_t color) {
  std::fill(std::begin(s_gram), std::end(s_gram), color);
  present();
}

void display_setAddrWindow(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > PANEL_WIDTH ||
      y + h > PANEL_HEIGHT) {
    Serial.printf("sim: BAD address window x=%d y=%d w=%d h=%d\n", x, y, w, h);
    abort();
  }
  s_win_x = x;
  s_win_y = y;
  s_win_w = w;
  s_win_h = h;
}

void display_pixelsBegin(void) {
  s_pushed         = 0;
  s_frame_start_us = host_us();
}

static uint16_t s_chunk[2][QSPI_ASYNC_CHUNK_PX];
static int      s_slot;

uint16_t* display_pixelsAcquireChunk(void) { return s_chunk[s_slot]; }

void display_pixelsSubmitChunk(uint32_t len) {
  const uint32_t total = (uint32_t)(s_win_w * s_win_h);
  if (len > QSPI_ASYNC_CHUNK_PX || s_pushed + len > total) {
    Serial.printf("sim: BAD pixel chunk len=%u after %u of %u px\n",
                  (unsigned)len, (unsigned)s_pushed, (unsigned)total);
    abort();
  }
  const uint16_t* px = s_chunk[s_slot];
  s_slot ^= 1;
  for (uint32_t i = 0; i < len; i++, s_pushed++) {
    const int32_t x = s_win_x + (int32_t)(s_pushed % (uint32_t)s_win_w);
    const int32_t y = s_win_y + (int32_t)(s_pushed / (uint32_t)s_win_w);
    s_gram[y * PANEL_WIDTH + x] = __builtin_bswap16(px[i]);
  }
  // Spread the frame over its real duration, so that touch polling between
  // columns and packet arrival see the same timing as on the board.
  const uint64_t full = PANEL_WIDTH * PANEL_HEIGHT;
  wait_until(s_frame_start_us + s_shm->frame_us * (uint64_t)s_pushed / full);
}

void display_pixelsEnd(void) {
  if (s_pushed != (uint32_t)(s_win_w * s_win_h)) {
    Serial.printf("sim: WARNING frame has %u px, window needs %u\n",
                  (unsigned)s_pushed, (unsigned)(s_win_w * s_win_h));
  }
  present();
  s_me->frames++;
}

// --- Entry -----------------------------------------------------------------

void board_run(int side, SimShm* shm, int radio_fd) {
  s_side     = side;
  s_shm      = shm;
  s_me       = &shm->board[side];
  s_radio_fd = radio_fd;
  s_boot_us  = host_us();
  setup();
  for (;;) {
    loop();
  }
}
