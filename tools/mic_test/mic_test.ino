/*
 * mic_test.ino
 *
 * Can the microphones of the Waveshare ESP32-S3-Touch-AMOLED-1.75 follow loud techno?
 * Standalone, shares no code with the eyes yet. Instructions: README.md.
 *
 * The display shows
 *   count      1 to 32, the beat within the phrase; gray while the 1 is a guess
 *   ring       the same as 32 dots, filled up to the current beat
 *   top        NO KICK with its length in beats and a bar that fills over 8 bars;
 *              when it is back DROP, or KICK after a short gap
 *   dot left   beat of the grid (predicted)      dot right   kick (heard)
 *   bars       bass, low mids, mids, highs, relative to the last seconds
 *   bottom     level of both microphones, peak, gain, red CLIP
 *
 * Serial commands (115200, single keys, ? prints them): see HELP.
 * mic_test.py uses the same port to record the sound and to evaluate everything.
 */

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include <freertos/idf_additions.h>
#include <freertos/message_buffer.h>

#include "beat_detector.h"
#include "es7210.h"
#include "packet.h"
#include "song_structure.h"

static const char HELP[] =
    "keys: s/x stream sound on/off  +/- gain  a automatic gain  1/2/b microphone 1, 2, both\n"
    "      r restart detection  o turn display  d registers  wRRVV write register (hex)\n"
    "lines: B sample bpm | K sample strength | C sample count known\n"
    "       X sample beats (kick missing) | D sample beats (kick back) | S sample locked bpm confidence low lowmid mid\n"
    "       high gain peak clipped lost rms1 rms2 cpu_us";

// --- State shared between the tasks ----------------------------------------
struct Shown {
  BeatOutput out;
  SongOutput song;
  uint32_t   back_ms;             // when the kick came back, 0 = not yet
  int        back_after;          // after so many beats
  float      gain, peak_db, rms_db[2];
  uint32_t   beats, kicks;        // counters, so that the display misses none
  uint32_t   clip_ms;             // time of the last clipped sample, 0 = never
};
static Shown        s_shown;
static portMUX_TYPE s_shown_lock = portMUX_INITIALIZER_UNLOCKED;

static volatile bool    s_streaming = false;
static volatile bool    s_restart = false;
static volatile bool    s_auto_gain = true;
static volatile int     s_gain_steps = 0;         // requested by key, +1 = 3 dB
static volatile uint8_t s_mic = 3;                // bit 0 = microphone 1, bit 1 = 2
static volatile uint8_t s_rotation = 3;           // 90 degrees counterclockwise
static const char      *s_error = nullptr;

static MessageBufferHandle_t s_messages;          // audio task -> USB task

static float db_of(float amplitude) { return 20 * log10f(amplitude + 1e-6f); }

// --- Output ----------------------------------------------------------------
// Only the audio task sends: a message buffer allows one writer.
static uint32_t s_lost = 0;

static void send(char type, const void *payload, size_t length) {
  static uint8_t message[600];
  message[0] = type;
  memcpy(message + 1, payload, length);
  if (xMessageBufferSend(s_messages, message, length + 1, 0) == 0) s_lost++;
}

static void send_line(const char *format, ...) {
  char text[200];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  send('T', text, strlen(text));
}

// --- Audio -----------------------------------------------------------------
// Down at once when it clips, up slowly. Only up to where the bass suffers.
static float next_gain(float gain, float peak_db) {
  static uint32_t since_change = 0, quiet = 0;
  since_change++;
  quiet = peak_db < -18 ? quiet + 1 : 0;
  if (peak_db > -1 && since_change > BEAT_HOPS_PER_S / 4 && gain > 0) {
    since_change = 0;
    return gain - 3;
  }
  if (quiet > 8 * BEAT_HOPS_PER_S && gain < ES7210_GAIN_FULL_BASS) {
    quiet = 0;
    since_change = 0;
    return gain + 3;
  }
  return gain;
}

static void audio_task(void *) {
  static BeatDetector detector;
  static SongStructure song;
  static struct { uint32_t first; int16_t frames[BEAT_HOP][2]; } block;
  static float mono[BEAT_HOP];
  float    gain = ES7210_GAIN_FULL_BASS;
  uint32_t sample = 0, clipped = 0, hop = 0, slowest_us = 0;
  float    peak_status = 0, square[2] = {0, 0};

  for (;;) {
    if (!es7210_read(block.frames, BEAT_HOP)) {
      send_line("E no sound from the ES7210");
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    const uint32_t start = micros();
    block.first = sample;
    sample += BEAT_HOP;
    hop++;
    if (s_streaming) send('A', &block, sizeof(block));

    const uint8_t mic = s_mic;
    int   highest = 0;
    float sum[2] = {0, 0};
    for (int i = 0; i < BEAT_HOP; i++) {
      const int a = block.frames[i][0], b = block.frames[i][1];
      highest = max(highest, max(abs(a), abs(b)));
      if (abs(a) >= 32700 || abs(b) >= 32700) clipped++;
      sum[0] += (float)a * a;
      sum[1] += (float)b * b;
      mono[i] = (mic == 1 ? a : mic == 2 ? b : (a + b) * 0.5f) / 32768.0f;
    }
    for (int c = 0; c < 2; c++) {
      square[c] += (sum[c] / BEAT_HOP / (32768.0f * 32768.0f) - square[c]) * 0.03f;
    }
    const float peak = highest / 32768.0f;
    peak_status = max(peak_status, peak);

    if (s_restart) {
      s_restart = false;
      detector.reset();
      song.reset();
    }
    const BeatOutput &out = detector.process(mono, gain);
    const SongOutput &part = song.process(out);
    if (part.stopped) detector.forget_tempo();

    if (out.beat) send_line("B %lu %.2f", (unsigned long)sample, out.bpm);
    if (out.kick) send_line("K %lu %.1f", (unsigned long)sample, out.kick_strength);
    if (part.beat) send_line("C %lu %d %d", (unsigned long)sample, part.count, part.count_known);
    if (part.gone_start) send_line("X %lu %d", (unsigned long)sample, part.gone_beats);
    if (part.back) send_line("D %lu %d", (unsigned long)sample, part.gone_beats);
    if (hop % 31 == 0) {
      send_line("S %lu %d %.2f %.3f %.1f %.1f %.1f %.1f %.1f %.1f %lu %lu %.1f %.1f %lu",
                (unsigned long)sample, out.locked, out.bpm, out.confidence, out.level_db[0],
                out.level_db[1], out.level_db[2], out.level_db[3], gain, db_of(peak_status),
                (unsigned long)clipped, (unsigned long)(s_lost + es7210_overruns()),
                db_of(sqrtf(square[0])), db_of(sqrtf(square[1])), (unsigned long)slowest_us);
      peak_status = 0;
      slowest_us = 0;
    }

    portENTER_CRITICAL(&s_shown_lock);
    s_shown.out = out;
    s_shown.song = part;
    if (part.back) {
      s_shown.back_ms = millis();
      s_shown.back_after = part.gone_beats;
    }
    s_shown.gain = gain;
    s_shown.peak_db = max(db_of(peak), s_shown.peak_db - 0.15f);
    for (int c = 0; c < 2; c++) s_shown.rms_db[c] = db_of(sqrtf(square[c]));
    s_shown.beats += out.beat;
    s_shown.kicks += out.kick;
    if (highest >= 32700) s_shown.clip_ms = millis();
    portEXIT_CRITICAL(&s_shown_lock);

    // The detector gets the gain with every hop, so a change does not confuse it.
    float wanted = gain;
    const int steps = s_gain_steps;
    if (steps) {
      s_gain_steps = 0;
      s_auto_gain = false;
      wanted = constrain(gain + 3 * steps, 0.0f, ES7210_GAIN_MAX);
    } else if (s_auto_gain) {
      wanted = next_gain(min(gain, ES7210_GAIN_FULL_BASS), db_of(peak));
    }
    if (wanted != gain) gain = es7210_set_gain(wanted);
    slowest_us = max(slowest_us, (uint32_t)(micros() - start));
  }
}

// --- USB -------------------------------------------------------------------
static void dump_registers() {
  for (int reg = 0; reg <= 0x4C; reg++) {
    Serial.printf("%02X:%02X%s", reg, es7210_read_reg(reg) & 0xFF, reg % 12 == 11 ? "\n" : "  ");
  }
  Serial.println();
}

static void handle_key(char key) {
  switch (key) {
    case 's': s_streaming = true; break;
    case 'x': s_streaming = false; break;
    case '+': s_gain_steps = s_gain_steps + 1; break;
    case '-': s_gain_steps = s_gain_steps - 1; break;
    case 'a': s_auto_gain = true; break;
    case '1': s_mic = 1; break;
    case '2': s_mic = 2; break;
    case 'b': s_mic = 3; break;
    case 'r': s_restart = true; break;
    case 'o': s_rotation = (s_rotation + 1) % 4; break;
    case 'd': if (!s_streaming) dump_registers(); break;
    case 'w': {
      char hex[5] = {};
      if (Serial.readBytes(hex, 4) == 4) {
        const unsigned v = strtoul(hex, nullptr, 16);
        const bool ok = es7210_write_reg(v >> 8, v & 0xFF);
        if (!s_streaming) Serial.printf("register %02X = %02X %s\n", v >> 8, v & 0xFF, ok ? "ok" : "FAILED");
      }
      break;
    }
    case '?': if (!s_streaming) Serial.println(HELP); break;
  }
}

static void usb_task(void *) {
  static uint8_t message[600], frame[600 + PACKET_OVERHEAD];
  for (;;) {
    while (Serial.available()) handle_key((char)Serial.read());
    const size_t n = xMessageBufferReceive(s_messages, message, sizeof(message), pdMS_TO_TICKS(20));
    if (n < 2) continue;
    if (s_streaming) {
      Serial.write(frame, packet_build(frame, (char)message[0], message + 1, (uint16_t)(n - 1)));
    } else if (message[0] == 'T') {
      Serial.write(message + 1, n - 1);
      Serial.write('\n');
    }
  }
}

// --- Display ---------------------------------------------------------------
static Arduino_DataBus *s_bus;
static Arduino_CO5300  *s_panel;
static Arduino_Canvas  *s_gfx;

static uint16_t gray(uint8_t v) { return RGB565(v, v, v); }

static void centered(const char *text, int y, int size, uint16_t color) {
  s_gfx->setTextSize(size);
  s_gfx->setTextColor(color);
  s_gfx->setCursor(233 - (int)strlen(text) * 3 * size, y);
  s_gfx->print(text);
}

// Dot that jumps to full size on the event and shrinks. Small on purpose: nothing here
// may flash the whole display to the beat (photosensitive epilepsy, see main README).
static void draw_dot(int x, const char *name, uint32_t age_ms, uint16_t color) {
  const int r = age_ms < 250 ? 34 - (int)age_ms * 26 / 250 : 8;
  s_gfx->fillCircle(x, 98, r, color);
  s_gfx->setTextSize(2);
  s_gfx->setTextColor(gray(140));
  s_gfx->setCursor(x - (int)strlen(name) * 6, 140);
  s_gfx->print(name);
}

static void draw() {
  static uint32_t beats, kicks, beat_ms, kick_ms;
  Shown now;
  portENTER_CRITICAL(&s_shown_lock);
  now = s_shown;
  portEXIT_CRITICAL(&s_shown_lock);
  const uint32_t ms = millis();
  if (now.beats != beats) { beats = now.beats; beat_ms = ms; }
  if (now.kicks != kicks) { kicks = now.kicks; kick_ms = ms; }

  char text[48];
  s_gfx->fillScreen(RGB565_BLACK);
  draw_dot(163, "beat", ms - beat_ms, RGB565(60, 220, 120));
  draw_dot(303, "kick", ms - kick_ms, RGB565(250, 160, 40));

  const int count = now.song.count;
  for (int i = 0; i < 32; i++) {
    const float a = (i / 32.0f - 0.25f) * 2 * PI;
    const bool  reached = i < count;
    s_gfx->fillCircle(233 + (int)(222 * cosf(a)), 233 + (int)(222 * sinf(a)), i % 4 ? 3 : 6,
                      !reached ? gray(50) : now.song.count_known ? RGB565(60, 220, 120) : gray(130));
  }
  const uint32_t back = ms - now.back_ms;
  if (now.song.gone) {
    const uint16_t blue = RGB565(90, 170, 250);
    snprintf(text, sizeof(text), "NO KICK %d", now.song.gone_beats);
    centered(text, 38, 3, blue);
    s_gfx->fillRect(153, 70, 160, 6, gray(50));
    s_gfx->fillRect(153, 70, (int)(160 * now.song.depth), 6, blue);
  } else if (now.back_ms && now.back_after >= 20 && back < 4000) {
    centered("DROP", 32, 4, RGB565(250, 90, 60));
  } else if (now.back_ms && back < 1000) {
    centered("KICK", 38, 3, RGB565(250, 160, 40));
  }

  if (count) snprintf(text, sizeof(text), "%d", count);
  else strcpy(text, "--");
  centered(text, 172, 9, now.song.count_known ? RGB565_WHITE : gray(110));
  if (now.out.locked) snprintf(text, sizeof(text), "%.1f BPM  %d%%", now.out.bpm, (int)(now.out.confidence * 100));
  else strcpy(text, "searching");
  centered(text, 252, 2, gray(160));

  static const char *const NAMES[BAND_COUNT] = {"bass", "low", "mid", "high"};
  static const uint16_t COLORS[BAND_COUNT] = {RGB565(230, 60, 70), RGB565(240, 150, 40),
                                              RGB565(90, 200, 90), RGB565(80, 150, 250)};
  for (int b = 0; b < BAND_COUNT; b++) {
    const int x = 103 + b * 68, h = (int)(70 * now.out.level[b]);
    s_gfx->drawRect(x, 280, 56, 72, gray(60));
    s_gfx->fillRect(x + 1, 351 - h, 54, h, COLORS[b]);
    s_gfx->setTextSize(1);
    s_gfx->setTextColor(gray(140));
    s_gfx->setCursor(x + 28 - (int)strlen(NAMES[b]) * 3, 356);
    s_gfx->print(NAMES[b]);
  }

  snprintf(text, sizeof(text), "mic1 %.0f  mic2 %.0f dB", now.rms_db[0], now.rms_db[1]);
  centered(text, 374, 2, gray(180));
  snprintf(text, sizeof(text), "peak %.0f  gain %.0f%s", now.peak_db, now.gain, s_auto_gain ? "A" : "");
  centered(text, 398, 2, gray(180));
  if (now.clip_ms && ms - now.clip_ms < 1500) centered("CLIP", 420, 3, RGB565_RED);
  s_gfx->flush();
}

static void show_error() {
  s_gfx->fillScreen(RGB565_BLACK);
  centered("NO MICROPHONE", 180, 4, RGB565_RED);
  centered(s_error, 240, 1, RGB565_WHITE);
  s_gfx->flush();
}

static void scan_i2c() {
  Serial.print("I2C devices:");
  for (uint8_t address = 8; address < 0x78; address++) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) Serial.printf(" %02X", address);
  }
  Serial.println("   (expected: 18 speaker codec, 40 microphones, 5A touch and others)");
}

void setup() {
  Serial.setTxBufferSize(8192);
  Serial.begin(115200);
  Serial.setTimeout(200);
  delay(300);
  // 1 power, 3 software, 4 crash, 5-7 watchdog, 9 brownout, 11 USB (esp_reset_reason_t)
  Serial.printf("mic_test: boot, reset reason %d, ? for help\n", (int)esp_reset_reason());
  Wire.begin(15, 14, 400000);

  s_bus = new Arduino_ESP32QSPI(12, 38, 4, 5, 6, 7);
  s_panel = new Arduino_CO5300(s_bus, 39, 0, 466, 466, 6, 0, 0, 0);
  s_gfx = new Arduino_Canvas(466, 466, s_panel);
  if (!s_gfx->begin()) Serial.println("mic_test: display FAILED (PSRAM enabled?)");
  s_panel->setBrightness(200);

  scan_i2c();
  s_error = es7210_begin(ES7210_GAIN_FULL_BASS);
  if (s_error) return;
  Serial.println("mic_test: ES7210 ok");

  s_messages = xMessageBufferCreateWithCaps(64 * 1024, MALLOC_CAP_SPIRAM);
  if (!s_messages) {
    s_error = "no memory for the message buffer (PSRAM enabled?)";
    return;
  }
  // The display runs in loop() on core 1 and needs tens of milliseconds per picture.
  xTaskCreatePinnedToCore(usb_task, "usb", 6144, nullptr, 1, nullptr, 0);
  xTaskCreatePinnedToCore(audio_task, "audio", 8192, nullptr, 10, nullptr, 0);
}

void loop() {
  if (s_gfx->getRotation() != s_rotation) s_gfx->setRotation(s_rotation);
  if (s_error) {
    Serial.printf("mic_test: ERROR %s\n", s_error);
    show_error();
    delay(2000);
    return;
  }
  draw();
  delay(1);
}
