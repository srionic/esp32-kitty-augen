// Renders a fixed set of frames with the firmware's renderer and prints one hash
// per frame. Built twice by compare_pixels.sh, against the old and new sources.
//
// The renderer is included as source to reach its static functions. Only
// drawEye(), placeLids(), frame() and the display_* calls are assumed.
#include <Arduino.h>

#include "display_async.h"
#include "display_sketch.h"
#include "eye_functions.cpp"
#include "settings.h"

uint16_t  line_src[EYE_GALLERY_MAX_SCREEN_W];  // used by older commits
uint16_t  line_dst[RENDER_WIDTH];  // used by older commits
EyeState  eye;
uint8_t   g_eye_side;
uint32_t  startTime;  // used by older commits
SimSerial Serial;

// --- Deterministic stand-ins -------------------------------------------------
static uint32_t s_now_us;
static uint64_t s_rand = 1;
uint32_t micros(void) { return s_now_us; }
uint32_t millis(void) { return s_now_us / 1000; }
void     delay(uint32_t) {}
void     randomSeed(unsigned long seed) { s_rand = seed; }
long     random(long n) {
  s_rand = s_rand * 6364136223846793005ull + 1;
  return n > 0 ? (long)((uint32_t)(s_rand >> 33) % (uint32_t)n) : 0;
}
long random(long lo, long hi) { return lo >= hi ? lo : lo + random(hi - lo); }
long map(long x, long a, long b, long c, long d) { return (x - a) * (d - c) / (b - a) + c; }
void SimSerial::write_text(const char*) {}
void SimSerial::printf(const char*, ...) {}
int  SimSerial::available() { return 0; }
int  SimSerial::read() { return -1; }

void eye_gallery_init(void) {}
void eye_gallery_poll(void) {}
void eye_gallery_poll_touch_during_render(void) {}
void eye_gallery_check_fast_touch(void) {}
void eye_sync_tick(void) {}
void wifi_ota_poll(void) {}
void eye_gallery_auto_change(void) {}
void settings_tick(void) {}  // used by older commits
bool menu_visible(void) { return false; }
void menu_begin_frame(void) {}
void menu_render_line(bool, uint16_t, uint16_t*) {}
const Settings& settings(void) {  // unused by older commits
  static Settings s = {};
#ifdef EYE_MUSIC_DANCE
  s.dance = true;
#endif
  return s;
}
uint32_t eye_gallery_touch_ms(void) { return 0; }  // unused by older commits
uint32_t eye_sync_clock_ms(void) { return millis(); }  // unused by older commits

// --- Display: hash of the pixel stream ---------------------------------------
static uint64_t s_hash;
static uint32_t s_pixels;

void display_setAddrWindow(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (x || y || w != PANEL_WIDTH || h != PANEL_HEIGHT) abort();
}
void display_pixelsBegin(void) {
  s_hash   = 0xcbf29ce484222325ull;
  s_pixels = 0;
}
static uint16_t s_picture[PANEL_WIDTH * PANEL_HEIGHT];  // the frame itself, for eye_shots.cpp
static void hash_pixel(uint16_t p) {
  if (s_pixels < PANEL_WIDTH * PANEL_HEIGHT) s_picture[s_pixels] = p;
  s_hash = (s_hash ^ p) * 0x100000001b3ull;
  s_pixels++;
}
#ifdef QSPI_ASYNC_CHUNK_ROWS
// Two buffers like the real driver; acquiring one spoils its old content.
static uint16_t s_chunk_mem[2][QSPI_ASYNC_CHUNK_PX];
static int      s_slot;
uint16_t*       display_pixelsAcquireChunk(void) {
  memset(s_chunk_mem[s_slot], 0xA5, sizeof(s_chunk_mem[0]));
  return s_chunk_mem[s_slot];
}
void display_pixelsSubmitChunk(uint32_t len) {
  if (len > QSPI_ASYNC_CHUNK_PX) abort();
  for (uint32_t i = 0; i < len; i++) hash_pixel(__builtin_bswap16(s_chunk_mem[s_slot][i]));
  s_slot ^= 1;
}
#else
void display_pixelsQueueChunk(const uint16_t* px, uint32_t len) {
  if (len > QSPI_ASYNC_CHUNK_PX) abort();
  for (uint32_t i = 0; i < len; i++) hash_pixel(px[i]);
}
#endif
void display_pixelsEnd(void) {
  if (s_pixels != PANEL_WIDTH * PANEL_HEIGHT) abort();
}

static void report(const char* kind, unsigned n) {
  printf("%s %s side=%d #%u %016llx\n", g_eye->name, kind, g_eye_side, n,
         (unsigned long long)s_hash);
}

int main() {
  for (unsigned e = 0; e < EYE_GALLERY_NUM; e++) {
    eye_renderer_set_active(&eye_gallery[e]);
    const int maxX = g_eye->sclera_width - g_eye->screen_w;
    const int maxY = g_eye->sclera_height - g_eye->screen_h;

    for (int side = 0; side < 2; side++) {
      g_eye_side = side;

      // Every combination of gaze, pupil, tracking and blink.
      // Computed eyes have no sclera and take none of these, only frame().
      unsigned n = 0;
      for (int gx = 0; gx <= 4 && g_eye->sclera_width; gx++) {
        for (int gy = 0; gy <= 4; gy++) {
          for (int pupil = 0; pupil <= 2; pupil++) {
            for (int track : {0, 90, 200}) {
              for (int s : {257, 256, 180, 97, 20, 1}) {  // 257 = no blink
                const int u0 = g_eye->full_disc ? 0 : track;
                const int l0 = g_eye->full_disc ? 0 : 254 - track;
                const int uT = (u0 * s + 254 * (257 - s)) / 256;
                const int lT = (l0 * s + 254 * (257 - s)) / 256;
                if (g_eye->lid_curves) {
                  const int drop = 16 * g_eye->lid_drop_min +
                                   16 * (g_eye->lid_drop_max - g_eye->lid_drop_min) * track / 200;
                  placeLids(drop, s > 256 ? 256 : s);
                }
                const bool open = s == 257;
                drawEye(g_eye->iris_min + (g_eye->iris_max - g_eye->iris_min) * pupil / 2,
                        maxX * gx / 4, maxY * gy / 4, open ? u0 : uT, open ? l0 : lT);
                report("grid", n++);
              }
            }
          }
        }
      }

      // The real animation at about 30 FPS with sync pulses every 100 ms.
      s_now_us = 1000000;
      eye_anim_init();
      uint32_t seed = 1234;  // from the name: independent of the order of the eyes
      for (const char* c = g_eye->name; *c; c++) seed = seed * 31 + (uint8_t)*c;
      eye_anim_reset_epoch(seed);
      eye.blink.state = NOBLINK;
      uint32_t step   = 0;
      for (n = 0; n < 600; n++) {
        s_now_us += 33000;
        if (s_now_us / 100000 != (s_now_us - 33000) / 100000) eye_anim_on_pulse(++step);
        frame(g_eye->iris_min + n % (g_eye->iris_max - g_eye->iris_min));
        report("anim", n);
      }
    }
  }
  return 0;
}
