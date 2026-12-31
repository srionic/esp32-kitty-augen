// Scanline-streaming renderer for the Uncanny Eyes.
// Reads baked eye graphics (sclera / iris / upper / lower) from PROGMEM,
// computes per-pixel values, and enlarges them into the DMA buffers of
// display_async. Single-eye, single-display variant.
//
// Originally written by Phil Burgess / Paint Your Dragon for Adafruit
// Industries (MIT license). Adapted to this project's single-eye Waveshare
// ESP32-S3 AMOLED target.
//
// Built as .cpp (not .ino) so Arduino does not inject prototypes before
// EyeRuntime is visible.

#include <Arduino.h>
#include <string.h>
#include "beat_overlay.h"
#include "config.h"
#include "eyes.h"
#include "eye_runtime.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "eye_anim.h"
#include "fx_eyes.h"
#include "fx_touch.h"
#include "menu.h"
#include "music.h"
#include "render_cores.h"
#include "render_perf.h"
#include "stage.h"
#include "wifi_ota.h"

// Active asset (runtime gallery index); set before first render.
static const EyeRuntime* g_eye = nullptr;

void eye_renderer_set_active(const EyeRuntime* e) {
  g_eye = e;
}

// Autonomous iris motion uses a fractal behavior to simulate both the
// major reaction of the eye plus the continuous smaller adjustments.
uint16_t oldIris = 110, newIris = 110;

#include "display_async.h"
#include "display_sketch.h"

// The Arduino core builds with -Os; the pixel loops need speed.
#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

#if DISPLAY_ROTATE_CCW90
// Software 90° CCW rotation: the CO5300 panel cannot rotate in hardware
// (Arduino_CO5300.cpp:43, no MV bit in MADCTL), so we render the eye in
// column-major source order and stream the result into the chip's normal
// row-major framebuffer. Each rendered+expanded source column becomes one
// or more panel rows. The line buffers hold a source column instead
// of a source row; that requires them to be at least as long along the H
// axis as they are along W.
static_assert(EYE_GALLERY_MAX_SCREEN_H <= EYE_GALLERY_MAX_SCREEN_W,
              "DISPLAY_ROTATE_CCW90 reuses the line buffers (sized to "
              "EYE_GALLERY_MAX_SCREEN_W) to hold one source column; "
              "MAX_SCREEN_H must not exceed MAX_SCREEN_W");
template <bool burst>
static void drawEyeColumn(uint32_t sx, uint32_t scleraYsave, uint32_t scleraX,
                          int32_t irisX, uint32_t iScale,
                          uint32_t uT, uint32_t lT, uint16_t* out);
#else
template <bool burst>
static void drawEyeRow(uint32_t sy, uint32_t scleraXsave, uint32_t scleraY,
                       int32_t irisY, uint32_t iScale,
                       uint32_t uT, uint32_t lT, uint16_t* out);
#endif
static void drawEye(uint32_t iScale, uint32_t scleraX, uint32_t scleraY,
                    uint32_t uT, uint32_t lT);
static void frame(uint16_t iScale);
static void split(int16_t startValue, int16_t endValue, uint32_t startTime_local,
                  int32_t duration, int16_t range);

void initEyes(void) {
  eye_gallery_init();
  oldIris = (g_eye->iris_min + g_eye->iris_max) / 2;
  Serial.println("initEyes: runtime gallery v1");
  eye.blink.state = NOBLINK;
  eye_anim_init();
}

void updateEye(void) {
  newIris = random((long)g_eye->iris_min, (long)g_eye->iris_max);
  split(oldIris, newIris, micros(), 10000000L,
        g_eye->iris_max - g_eye->iris_min);
  oldIris = newIris;
}

// Lid edges of the current frame, for eyes with lid_curves (1/16 pixels).
static int16_t s_lid_top[EYE_GALLERY_MAX_SCREEN_W];
static int16_t s_lid_bottom[EYE_GALLERY_MAX_SCREEN_W];

// drop: gap between the painted outline and the upper lid. open: 256 = open,
// 0 = the upper lid has reached the lower one.
static void placeLids(int32_t drop, int32_t open) {
  const uint16_t w      = g_eye->screen_w;
  const int16_t* top    = g_eye->lid_curves + (g_eye_side == EYE_SIDE_LEFT ? 0 : 2 * w);
  const int16_t* bottom = top + w;
  for (uint16_t x = 0; x < w; x++) {
    const int32_t b = (int16_t)pgm_read_word(bottom + x);
    const int32_t t = (int16_t)pgm_read_word(top + x) + drop;
    s_lid_bottom[x] = b;
    s_lid_top[x]    = b + 32 + (t - b - 32) * open / 256;
  }
}

// How much light the lids let through to a pixel: 0 = covered .. 32 = all. There
// is a shadow below the upper lid and a soft edge at the lower one. mapIndex: the
// pixel in the lid maps, which are mirrored for the left eye.
static inline uint32_t lidLight(uint32_t sx, uint32_t sy, uint32_t mapIndex,
                                uint32_t uT, uint32_t lT) {
  uint32_t du, dl, shade = g_eye->lid_shade;
  if (g_eye->lid_curves) {
    const int32_t y = sy * 16 + 8;
    if (y <= s_lid_top[sx] || y >= s_lid_bottom[sx]) return 0;
    du = y - s_lid_top[sx];
    dl = s_lid_bottom[sx] - y;
    shade *= 16;
  } else {
    const uint32_t lower = pgm_read_byte(g_eye->lower + mapIndex);
    const uint32_t upper = pgm_read_byte(g_eye->upper + mapIndex);
    if (lower <= lT || upper <= uT) return 0;
    if (!shade || !uT) return 32;  // no shadow while the lids are fully open
    du = upper - uT;
    dl = lower - lT;
  }
  const uint32_t d = du < dl * 4 ? du : dl * 4;
  return d < shade ? d * 32 / shade : 32;
}

static inline uint32_t dim(uint32_t p, uint32_t light) {
  // Rounded per channel; truncating would tint dark orange green.
  return ((((p & 0xF81F) * light + 0x8010) >> 5) & 0xF81F) |
         ((((p & 0x07E0) * light + 0x0200) >> 5) & 0x07E0);
}

// --- Enlarging ---------------------------------------------------------------
// Turns one rendered line of n pixels into one panel row in panel byte order.
// Nearest neighbour; anything smoother only has to replace this function and the
// repetition of rows in emitLine().
static void scaleLine(const uint16_t* src, uint16_t n, uint16_t* dst) {
  if (n == RENDER_WIDTH) {
    for (uint32_t i = 0; i < RENDER_WIDTH; i++) dst[i] = __builtin_bswap16(src[i]);
    return;
  }
  static uint16_t source_of[RENDER_WIDTH];  // panel pixel -> source pixel
  static uint16_t source_n = 0;
  if (source_n != n) {
    source_n = n;
    for (uint32_t i = 0; i < RENDER_WIDTH; i++) source_of[i] = i * n / RENDER_WIDTH;
  }
  for (uint32_t i = 0; i < RENDER_WIDTH; i++) dst[i] = __builtin_bswap16(src[source_of[i]]);
}

// The same, but the picture is enlarged further around its middle (DancePose::zoom).
static struct {
  int32_t  step;  // source pixels per panel pixel, 16.16; 0 = no zoom
  uint32_t row;   // next panel row
  uint16_t source_of[RENDER_WIDTH];
} s_zoom;

static inline int32_t zoomed(int32_t i, uint16_t n) {
  // From the middle, in half pixels. The middle lies between two pixels.
  const int32_t at = ((int32_t)n << 15) + (2 * i - (RENDER_WIDTH - 1)) * (s_zoom.step / 2);
  return constrain(at >> 16, 0, n - 1);
}

static void startZoom(float zoom, uint16_t n) {
  s_zoom.row  = 0;
  s_zoom.step = zoom < 1.002f ? 0 : (int32_t)(65536.0f * n / RENDER_WIDTH / zoom);
  if (!s_zoom.step) return;
  for (int32_t i = 0; i < RENDER_WIDTH; i++) s_zoom.source_of[i] = (uint16_t)zoomed(i, n);
}

static uint16_t* s_chunk      = nullptr;
static uint32_t  s_chunk_rows = 0;

static void submitRows() {
  if (!s_chunk) return;
  display_pixelsSubmitChunk(s_chunk_rows * RENDER_WIDTH);
  s_chunk      = nullptr;
  s_chunk_rows = 0;
}

// Where the next panel row goes. The row before stays readable.
static uint16_t* nextPanelRow() {
  if (s_chunk_rows == QSPI_ASYNC_CHUNK_ROWS) submitRows();
  if (!s_chunk) s_chunk = display_pixelsAcquireChunk();
  return s_chunk + RENDER_WIDTH * s_chunk_rows++;
}

// Sends line number i of the picture, which has `lines` lines of n pixels, as often
// as it takes to fill the panel.
static void emitLine(const uint16_t* src, uint32_t i, uint32_t lines, uint16_t n) {
  static uint32_t accum, panel_row;
  if (i == 0) accum = panel_row = 0;
  const uint16_t* row = nullptr;
  // With the overlay on it, a row is no copy of the one before.
  const bool overlay = beat_overlay_on();
  const auto finish  = [&](uint16_t* done) {
    if (!overlay) row = done;
    else beat_overlay_line(DISPLAY_ROTATE_CCW90, DISPLAY_ROTATE_CCW90 ? RENDER_WIDTH - 1 - panel_row : panel_row, done);
    panel_row++;
  };
  if (s_zoom.step) {
    for (; s_zoom.row < RENDER_HEIGHT && s_zoom.source_of[s_zoom.row] == i; s_zoom.row++) {
      uint16_t* next = nextPanelRow();
      if (row) memcpy(next, row, RENDER_WIDTH * sizeof(uint16_t));
      else for (uint32_t x = 0; x < RENDER_WIDTH; x++) next[x] = __builtin_bswap16(src[s_zoom.source_of[x]]);
      finish(next);
    }
    PERF_LAP(PERF_SCALE);
    return;
  }
  for (accum += RENDER_HEIGHT; accum >= lines; accum -= lines) {
    uint16_t* next = nextPanelRow();
    if (row) memcpy(next, row, RENDER_WIDTH * sizeof(uint16_t));
    else scaleLine(src, n, next);
    finish(next);
  }
  PERF_LAP(PERF_SCALE);
}

// The settings menu instead of the eye, in the full resolution of the panel.
static void drawMenu() {
  menu_begin_frame();
  display_setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT);
  display_pixelsBegin();
  for (uint32_t i = 0; i < RENDER_HEIGHT; i++) {
    eye_gallery_check_fast_touch();
    uint16_t* row = nextPanelRow();
#if DISPLAY_ROTATE_CCW90
    menu_render_line(true, RENDER_WIDTH - 1 - i, row);
#else
    menu_render_line(false, i, row);
#endif
    for (uint32_t x = 0; x < RENDER_WIDTH; x++) row[x] = __builtin_bswap16(row[x]);
  }
  submitRows();
  display_pixelsEnd();
}

// What renderLine() needs to know about the frame.
static struct {
  uint32_t iScale, scleraX, scleraY, uT, lT;
} s_frame;
static const Spread::Node* s_spread;  // the iris is arranged around a finger; else nullptr

// --- Drop ----------------------------------------------------------------------
// The iris of the baked cat eyes: a white-hot front runs out of the pupil, behind it waves in
// neon versions of the eye's own color, and the fibers whirl around.
static struct {
  bool     on;
  uint32_t turn;            // of the fibers, 512 = once around
  uint8_t  keep[128];       // how much of the picture stays, of 32; by depth like the rows of iris
  uint32_t rb[128], g[128]; // the light
} s_burst;

static constexpr float kTurn = 6.2831853f;
static inline float smoothTo(float from, float to, float v) {
  v = constrain((v - from) / (to - from), 0.0f, 1.0f);
  return v * v * (3 - 2 * v);
}

// The own color of the eye with its hue turned, always equally bright: waves of different
// brightness would flicker.
static void burstColor(const float own[3], float turn, float out[3]) {
  const float c = cosf(turn * kTurn), s = sinf(turn * kTurn) * 0.57735f, m = (1 - c) / 3;
  for (int i = 0; i < 3; i++) {
    const float a = own[i], b = own[(i + 1) % 3], d = own[(i + 2) % 3];
    out[i] = a * (c + m) + b * (m - s) + d * (m + s);
  }
  const float low = min(out[0], min(out[1], out[2])), high = max(out[0], max(out[1], out[2]));
  for (int i = 0; i < 3; i++) out[i] = (out[i] - low) / max(0.01f, high - low);
  const auto light = [&]() {
    return 0.21f * out[0] * out[0] + 0.72f * out[1] * out[1] + 0.07f * out[2] * out[2];
  };
  static constexpr float kLight = 0.5f;
  const float is = light();
  if (is > kLight) {
    for (int i = 0; i < 3; i++) out[i] *= sqrtf(kLight / is);
  } else {
    for (int n = 0; n < 12 && light() < kLight; n++) for (int i = 0; i < 3; i++) out[i] += (1 - out[i]) * 0.06f;
  }
}

// Returns the size of the pupil for this frame. force: 0 .. 1, see DancePose.
static float startBurst(float age, float force, float pupil) {
  static constexpr float kBurstS = 3;
  s_burst.on = age < kBurstS && g_eye->iris && g_eye->full_disc && g_eye->iris_map_height <= 128;
  if (!s_burst.on) return pupil;
  static const EyeRuntime* known = nullptr;
  static float             own[3];
  const int rows = g_eye->iris_map_height;
  if (known != g_eye) {
    known = g_eye;
    own[0] = own[1] = own[2] = 0;
    for (int i = 0; i < 256; i++) {
      const uint32_t p = pgm_read_word(g_eye->iris + (rows / 4 + i % 16 * rows / 32) * g_eye->iris_map_width +
                                       i / 16 * g_eye->iris_map_width / 16);
      own[0] += (p >> 11) / 31.0f;
      own[1] += (p >> 5 & 63) / 63.0f;
      own[2] += (p & 31) / 31.0f;
    }
  }
  const float fade  = force * smoothTo(0.03f, 0.12f, age) * (1 - smoothTo(1.4f, kBurstS, age));
  const float left  = 1 - age / kBurstS;
  const float way   = 1 - left * left * left;           // fast, then slower and slower
  const float front = rows * (1 - (age - 0.05f) / 0.35f);  // the rim is 0
  s_burst.turn      = (uint32_t)(int32_t)(512 * (force < 0.75f ? 1 : 2) * way * (g_eye_side == EYE_SIDE_LEFT ? 1 : -1)) & 511;
  float a[3], b[3];
  burstColor(own, 0, a);
  // Green goes with turquoise and blue, yellow and red with pink.
  burstColor(own, own[1] > own[0] ? 0.27f : -0.2f, b);
  for (int d = 0; d < rows; d++) {
    const float wave = smoothTo(0.25f, 0.75f, 0.5f + 0.5f * sinf((d / 36.0f + 4 * way) * kTurn));
    const float hot  = age < 0.6f ? 1 - smoothTo(0, 22, fabsf(d - front)) : 0;
    const float part = d < front ? hot * fade : max(0.8f, hot) * fade;  // nothing before the front
    const uint32_t k = (uint32_t)lroundf(32 * part);
    const auto     c = [&](int i, int most) {
      const float v = a[i] + (b[i] - a[i]) * wave;
      return (uint32_t)lroundf((v + (1 - v) * hot) * most);
    };
    s_burst.keep[d] = (uint8_t)(32 - k);
    s_burst.rb[d]   = c(0, 31) << 11 | c(2, 31);
    s_burst.g[d]    = c(1, 63) << 5;
  }
  // The pupil snaps shut, then it bursts wide open.
  const float shut = force * smoothTo(0, 0.05f, age) * (1 - smoothTo(0.07f, 0.2f, age));
  const float wide = force * smoothTo(0.07f, 0.2f, age) * (1 - smoothTo(0.9f, kBurstS, age));
  pupil += (g_eye->iris_min - 4 - pupil) * shut;
  return pupil + (g_eye->iris_max + 2 - pupil) * wide;
}

// The iris at depth d and angle a (0 .. 511).
static inline uint32_t burstTexel(uint32_t d, uint32_t a) {
  a = (a + s_burst.turn) & 511;
  const uint32_t p = pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + g_eye->iris_map_width * a / 512);
  const uint32_t k = s_burst.keep[d];
  if (k == 32) return p;
  // The fibers stay visible: the light is weaker on dark ones.
  const uint32_t red = p >> 11, green = p >> 6 & 31, fiber = 12 + (red > green ? red : green) * 20 / 31;
  const uint32_t rb = (s_burst.rb[d] * fiber >> 5) & 0xF81F, g = (s_burst.g[d] * fiber >> 5) & 0x07E0;
  return (((p & 0xF81F) * k + rb * (32 - k)) >> 5 & 0xF81F) | (((p & 0x07E0) * k + g * (32 - k)) >> 5 & 0x07E0);
}

// The same as drawEyeColumn() and drawEyeRow() for an eye that looks at the finger.
static void drawSpread(bool column, uint32_t index, uint16_t* out) {
  Spread::Line line(s_spread, g_eye->screen_w, column, (int)index);
  const uint32_t length = column ? g_eye->screen_h : g_eye->screen_w;
  for (uint32_t i = 0; i < length; i++) {
    const uint32_t sx = column ? index : i, sy = column ? i : index;
    const uint32_t lidX  = g_eye_side == EYE_SIDE_LEFT ? g_eye->screen_w - 1 - sx : sx;
    const uint32_t light = lidLight(sx, sy, sy * g_eye->screen_w + lidX, s_frame.uT, s_frame.lT);
    out[i] = 0;
    if (!light) continue;
    int u, v;
    line.at((int)i, u, v);
    u += g_eye->iris_width / 2;
    v += g_eye->iris_height / 2;
    if (u < 0 || u >= g_eye->iris_width || v < 0 || v >= g_eye->iris_height) continue;
    const uint32_t p = pgm_read_word(g_eye->polar + v * g_eye->iris_width + u);
    const uint32_t d = s_frame.iScale * (p & 0x7F) / 128;
    if (d >= g_eye->iris_map_height) continue;  // the pupil
    const uint32_t c = s_burst.on ? burstTexel(d, p >> 7)
                                  : pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + g_eye->iris_map_width * (p >> 7) / 512);
    out[i] = (uint16_t)(light < 32 ? dim(c, light) : c);
  }
}

// Line i in the order of sending. Runs on both cores, see render_cores.h.
#if DISPLAY_ROTATE_CCW90
// 90° CCW rotation: feed the chip's row-major framebuffer with image
// columns read right-to-left. Panel row 0 = image column W-1 (rightmost);
// panel row W-1 = image column 0 (leftmost). Within each panel row, panel
// pixel px = image row iy = px (top-to-bottom of the source column).
static void renderEyeLine(uint32_t i, uint16_t* out, int core) {
  const uint32_t sx = g_eye->screen_w - 1 - i;
  if (g_eye->fx) {
    fx_render_line(true, (uint16_t)sx, out, core);
    return;
  }
  if (s_spread) {
    drawSpread(true, sx, out);
    return;
  }
  const int32_t irisX = (int32_t)s_frame.scleraX - (g_eye->sclera_width - g_eye->iris_width) / 2;
  (s_burst.on ? drawEyeColumn<true> : drawEyeColumn<false>)(
      sx, s_frame.scleraY, s_frame.scleraX + sx, irisX + (int32_t)sx, s_frame.iScale, s_frame.uT, s_frame.lT, out);
}
#else
static void renderEyeLine(uint32_t sy, uint16_t* out, int core) {
  if (g_eye->fx) {
    fx_render_line(false, (uint16_t)sy, out, core);
    return;
  }
  if (s_spread) {
    drawSpread(false, sy, out);
    return;
  }
  const int32_t irisY = (int32_t)s_frame.scleraY - (g_eye->sclera_height - g_eye->iris_height) / 2;
  (s_burst.on ? drawEyeRow<true> : drawEyeRow<false>)(
      sy, s_frame.scleraX, s_frame.scleraY + sy, irisY + (int32_t)sy, s_frame.iScale, s_frame.uT, s_frame.lT, out);
}
#endif

static void renderLine(uint32_t i, uint16_t* out, int core) {
  renderEyeLine(i, out, core);
#if DISPLAY_ROTATE_CCW90
  stage_line(true, g_eye->screen_w - 1 - i, out, g_eye->screen_h);
#else
  stage_line(false, i, out, g_eye->screen_w);
#endif
}

static void drawEye(uint32_t iScale, uint32_t scleraX, uint32_t scleraY,
                    uint32_t uT, uint32_t lT) {
  display_setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT);

  display_pixelsBegin();
  PERF_LAP(PERF_OTHER);

  // Rotated, the lines of the picture are its columns.
  const uint32_t lines  = DISPLAY_ROTATE_CCW90 ? g_eye->screen_w : g_eye->screen_h;
  const uint16_t length = DISPLAY_ROTATE_CCW90 ? g_eye->screen_h : g_eye->screen_w;
  s_frame = {iScale, scleraX, scleraY, uT, lT};
  startZoom(stage_pose().zoom, length);
  render_lines_begin(renderLine, lines, fx_block_lines(g_eye->fx));
  for (uint32_t i = 0; i < lines; i++) {
    eye_gallery_check_fast_touch();
    PERF_LAP(PERF_TOUCH);
    const uint16_t* const line = render_lines_take(i);
    PERF_LAP(PERF_RENDER);
    emitLine(line, i, lines, length);
    render_lines_release(i);
  }

  submitRows();
  display_pixelsEnd();
}

#if DISPLAY_ROTATE_CCW90
// Per-column dual of drawEyeRow: scleraX, irisX, lidX are constant for the
// column; scleraY, irisY, lidY (= sy) vary. Identical pixel formula, just
// transposed iteration order. Strided PROGMEM access into row-major eye
// assets — measurably slower than the row-major path (cache misses), but
// the only way to rotate without a full framebuffer.
template <bool burst>
static void drawEyeColumn(uint32_t sx, uint32_t scleraYsave, uint32_t scleraX,
                          int32_t irisX, uint32_t iScale,
                          uint32_t uT, uint32_t lT, uint16_t* out) {
  const uint16_t lidX = (g_eye_side == EYE_SIDE_LEFT)
                          ? (g_eye->screen_w - 1 - sx)
                          : sx;
  const int32_t  irisYstart = (int32_t)scleraYsave -
                              (g_eye->sclera_height - g_eye->iris_height) / 2;
  const bool     irisXok    = (irisX >= 0) && (irisX < g_eye->iris_width);

  uint32_t scleraY = scleraYsave;
  int32_t  irisY   = irisYstart;

  for (uint32_t sy = 0; sy < g_eye->screen_h;
       sy++, scleraY++, irisY++) {
    uint32_t p, a, d;
    const uint32_t light = lidLight(sx, sy, sy * g_eye->screen_w + lidX, uT, lT);
    if (light == 0) {
      out[sy] = 0;
      continue;
    } else if (!irisXok || (irisY < 0) || (irisY >= g_eye->iris_height)) {
      p = g_eye->sclera ? pgm_read_word(g_eye->sclera + scleraY * g_eye->sclera_width + scleraX) : 0;
    } else {
      p = pgm_read_word(g_eye->polar + irisY * g_eye->iris_width + irisX);
      d = (iScale * (p & 0x7F)) / 128;
      if (d < g_eye->iris_map_height) {
        if (burst) {
          p = burstTexel(d, p >> 7);
        } else {
          a = (g_eye->iris_map_width * (p >> 7)) / 512;
          p = pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + a);
        }
      } else {
        p = g_eye->sclera ? pgm_read_word(g_eye->sclera + scleraY * g_eye->sclera_width + scleraX) : 0;
      }
    }
    if (light < 32) p = dim(p, light);
    out[sy] = (uint16_t)p;
  }
}
#else
template <bool burst>
static void drawEyeRow(uint32_t sy, uint32_t scleraXsave, uint32_t scleraY,
                       int32_t irisY, uint32_t iScale,
                       uint32_t uT, uint32_t lT, uint16_t* out) {
  const uint16_t lidX_start =
      (g_eye_side == EYE_SIDE_LEFT) ? (g_eye->screen_w - 1) : 0;
  const int16_t lidX_step = (g_eye_side == EYE_SIDE_LEFT) ? -1 : 1;

  uint32_t scleraX = scleraXsave;
  int32_t  irisX =
      (int32_t)scleraXsave - (g_eye->sclera_width - g_eye->iris_width) / 2;
  uint16_t lidX = lidX_start;

  const uint16_t* const sclera_row =
      g_eye->sclera ? g_eye->sclera + scleraY * g_eye->sclera_width : nullptr;
  const bool irisYok =
      (irisY >= 0) && (irisY < g_eye->iris_height);
  const uint16_t* const polar_row = irisYok
                                        ? (g_eye->polar + irisY * g_eye->iris_width)
                                        : nullptr;

  for (uint32_t sx = 0; sx < g_eye->screen_w;
       sx++, scleraX++, irisX++, lidX += lidX_step) {
    uint32_t p, a, d;
    const uint32_t light = lidLight(sx, sy, sy * g_eye->screen_w + lidX, uT, lT);
    if (light == 0) {
      out[sx] = 0;
      continue;
    } else if (!irisYok || (irisX < 0) || (irisX >= g_eye->iris_width)) {
      p = g_eye->sclera ? pgm_read_word(sclera_row + scleraX) : 0;
    } else {
      p = pgm_read_word(polar_row + irisX);
      d = (iScale * (p & 0x7F)) / 128;
      if (d < g_eye->iris_map_height) {
        if (burst) {
          p = burstTexel(d, p >> 7);
        } else {
          a = (g_eye->iris_map_width * (p >> 7)) / 512;
          p = pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + a);
        }
      } else {
        p = g_eye->sclera ? pgm_read_word(sclera_row + scleraX) : 0;
      }
    }
    if (light < 32) p = dim(p, light);
    out[sx] = (uint16_t)p;
  }
}
#endif

static const uint8_t ease[] = {
  0,  0,  0,  0,  0,  0,  0,  1,  1,  1,  1,  1,  2,  2,  2,  3,
  3,  3,  4,  4,  4,  5,  5,  6,  6,  7,  7,  8,  9,  9, 10, 10,
  11, 12, 12, 13, 14, 15, 15, 16, 17, 18, 18, 19, 20, 21, 22, 23,
  24, 25, 26, 27, 27, 28, 29, 30, 31, 33, 34, 35, 36, 37, 38, 39,
  40, 41, 42, 44, 45, 46, 47, 48, 50, 51, 52, 53, 54, 56, 57, 58,
  60, 61, 62, 63, 65, 66, 67, 69, 70, 72, 73, 74, 76, 77, 78, 80,
  81, 83, 84, 85, 87, 88, 90, 91, 93, 94, 96, 97, 98, 100, 101, 103,
  104, 106, 107, 109, 110, 112, 113, 115, 116, 118, 119, 121, 122, 124, 125, 127,
  128, 130, 131, 133, 134, 136, 137, 139, 140, 142, 143, 145, 146, 148, 149, 151,
  152, 154, 155, 157, 158, 159, 161, 162, 164, 165, 167, 168, 170, 171, 172, 174,
  175, 177, 178, 179, 181, 182, 183, 185, 186, 188, 189, 190, 192, 193, 194, 195,
  197, 198, 199, 201, 202, 203, 204, 205, 207, 208, 209, 210, 211, 213, 214, 215,
  216, 217, 218, 219, 220, 221, 222, 224, 225, 226, 227, 228, 228, 229, 230, 231,
  232, 233, 234, 235, 236, 237, 237, 238, 239, 240, 240, 241, 242, 243, 243, 244,
  245, 245, 246, 246, 247, 248, 248, 249, 249, 250, 250, 251, 251, 251, 252, 252,
  252, 253, 253, 253, 254, 254, 254, 254, 254, 255, 255, 255, 255, 255, 255, 255
};

#ifdef AUTOBLINK
uint32_t timeOfLastBlink = 0L, timeToNextBlink = 0L;
#endif

// Pupil size of full-disc eyes: the same on both boards while they are in sync,
// otherwise the local one. Smoothed, so that switching between them never jumps.
static uint16_t syncedPupil(uint16_t local, bool synced, uint32_t t) {
  static int32_t smoothed = 0;  // iScale * 256
  int32_t target = (int32_t)local * 256;
  if (synced) {
    target = g_eye->iris_min * 256 +
             (g_eye->iris_max - g_eye->iris_min) * eye_anim_frame_pupil(t) / 4;
  }
  smoothed += (target - smoothed) / 4;
  return constrain((smoothed + 128) / 256, g_eye->iris_min, g_eye->iris_max);
}

// How far the lids are open while blinking: 256 = open, 1 = closed.
static int32_t blinkOpen(uint32_t t) {
  if (!eye.blink.state || !stage_pose().may_blink) return 256;
  uint32_t s = t - eye.blink.startTime;
  s = s >= eye.blink.duration ? 255 : 255 * s / eye.blink.duration;
  return eye.blink.state == DEBLINK ? 1 + s : 256 - s;
}

static void frame(uint16_t iScale) {
  // `split()` can call `frame()` many times before `loop()` returns — touch
  // and sync must be polled here, not only from `loop()`, or events are
  // missed and RX latency balloons (split runs for up to ~10 s per call).
#if RENDER_PROFILE
  eye_gallery_poll();  // serial 'n' takes effect at once instead of after ~10 s
#else
  eye_gallery_poll_touch_during_render();
#endif
  eye_gallery_auto_change();
  eye_sync_tick();
  wifi_ota_poll();
  music_tick();
  stage_tick(g_eye);

  if (menu_visible()) {
    render_perf_frame(RENDER_PERF_MENU);
    drawMenu();
    return;
  }
  render_perf_frame(g_eye->name);
  beat_overlay_begin_frame(g_eye->fx);

  int16_t  eyeX, eyeY;
  uint32_t t = micros();

  static bool     eyeInMotion      = false;
  static int16_t  eyeOldX = 512, eyeOldY = 512, eyeNewX = 512, eyeNewY = 512;
  static uint32_t eyeMoveStartTime = 0L;
  static int32_t  eyeMoveDuration  = 0L;

#if EYE_SYNC_ENABLE && EYE_SYNC_ANIM_ENABLE
  const bool use_sync_motion = eye_anim_use_sync_motion();
#else
  const bool use_sync_motion = false;
#endif

  if (g_eye->full_disc) iScale = syncedPupil(iScale, use_sync_motion, t);

  // Music: gaze, pupil and lids go over to the choreography.
  const DancePose& dance = stage_pose();
  const auto danced = [&](float own, float to) { return own + (to - own) * dance.follow; };
  if (dance.follow > 0) {
    iScale = (uint16_t)lroundf(danced(iScale, g_eye->iris_min + (g_eye->iris_max - g_eye->iris_min) * dance.pupil));
  }

  int32_t dt = t - eyeMoveStartTime;
  if (use_sync_motion) {
    eye_anim_frame_gaze(t, &eyeX, &eyeY);
  } else if (eyeInMotion) {
    if (dt >= eyeMoveDuration) {
      eyeInMotion      = false;
      eyeMoveDuration  = random(3000000);
      eyeMoveStartTime = t;
      eyeX = eyeOldX = eyeNewX;
      eyeY = eyeOldY = eyeNewY;
    } else {
      int16_t eased = ease[255 * dt / eyeMoveDuration] + 1;
      eyeX = eyeOldX + (((eyeNewX - eyeOldX) * eased) / 256);
      eyeY = eyeOldY + (((eyeNewY - eyeOldY) * eased) / 256);
    }
  } else {
    eyeX = eyeOldX;
    eyeY = eyeOldY;
    if (dt > eyeMoveDuration) {
      int16_t  dx, dy;
      uint32_t d2;
      do {
        eyeNewX = random(1024);
        eyeNewY = random(1024);
        dx      = (eyeNewX * 2) - 1023;
        dy      = (eyeNewY * 2) - 1023;
      } while ((d2 = (dx * dx + dy * dy)) > (1023 * 1023));
      eyeMoveDuration  = random(72000, 144000);
      eyeMoveStartTime = t;
      eyeInMotion      = true;
    }
  }

#ifdef AUTOBLINK
  if (!use_sync_motion) {
    if ((t - timeOfLastBlink) >= timeToNextBlink) {
      timeOfLastBlink = t;
      uint32_t blinkDuration = random(36000, 72000);
      if (eye.blink.state == NOBLINK) {
        eye.blink.state     = ENBLINK;
        eye.blink.startTime = t;
        eye.blink.duration  = blinkDuration;
      }
      timeToNextBlink = blinkDuration * 3 + random(4000000);
    }
  }
#endif

  if (eye.blink.state) {
    if ((t - eye.blink.startTime) >= eye.blink.duration) {
      if (++eye.blink.state > DEBLINK) {
        eye.blink.state = NOBLINK;
      } else {
        eye.blink.duration *= 2;
        eye.blink.startTime = t;
      }
    }
  }

  if (dance.follow > 0) {
    eyeX = (int16_t)constrain(danced(eyeX, 512 - 511 * dance.x), 0.0f, 1023.0f);
    eyeY = (int16_t)constrain(danced(eyeY, 512 + 511 * (dance.y - (stage_real_eye(g_eye->fx) ? dance.droop : 0))), 0.0f, 1023.0f);
  }

  if (g_eye->fx) {
    FxFrame f;
    f.t     = stage_clock_ms();
    f.gazeX = eyeX;
    f.gazeY = eyeY;
    f.pupil = use_sync_motion ? eye_anim_frame_pupil(t) : 512;
    f.open  = blinkOpen(t);
    if (dance.follow > 0) {
      f.pupil = (int32_t)danced(f.pupil, 1024 * dance.pupil);
      f.open  = (int32_t)(f.open * dance.blink);
    }
    f.real   = eye_sync_clock_ms();
    f.calm   = dance.calm;
    f.hit    = dance.flash;
    f.drop_s = dance.drop_s;
    f.song   = stage_song_ms();
    f.force  = dance.force;
    f.count  = dance.count;
    f.groove = dance.groove;
    memcpy(f.level, stage_levels(), sizeof f.level);
    f.eye   = g_eye;
    f.column = DISPLAY_ROTATE_CCW90;
    fx_begin_frame(g_eye->fx, f);
    drawEye(0, 0, 0, 0, 0);
    return;
  }

  eyeX = map(eyeX, 0, 1023, 0, g_eye->sclera_width - g_eye->screen_w);
  eyeY = map(eyeY, 0, 1023, 0, g_eye->sclera_height - g_eye->screen_h);

  eyeX += (g_eye_side == EYE_SIDE_LEFT) ? -4 : 4;
  if (eyeX > (g_eye->sclera_width - g_eye->screen_w)) {
    eyeX = g_eye->sclera_width - g_eye->screen_w;
  }
  if (eyeX < 0) eyeX = 0;

  const FxGaze gaze = fx_gaze(stage_clock_ms(), eye_sync_clock_ms());
  s_spread = nullptr;
  if (gaze.active) {
    const int32_t midX = (g_eye->sclera_width - g_eye->screen_w) / 2;
    const int32_t midY = (g_eye->sclera_height - g_eye->screen_h) / 2;
    if (g_eye->full_disc && Spread::nodes(g_eye->screen_w) * Spread::nodes(g_eye->screen_w) <= kGazeNodes) {
      // The iris follows the finger much further than its picture reaches.
      Spread::Node* const nodes = fx_gaze_nodes();
      Spread::make(nodes, g_eye->screen_w, g_eye->sclera_width / 2 - eyeX, g_eye->sclera_height / 2 - eyeY,
                   gaze.x, gaze.y, g_eye->iris_width * 0.47f, 0, gaze.weight);
      s_spread = nodes;
    }
    // Without that, only this. With it, still for the lids.
    eyeX = eyeX + (int16_t)((midX - gaze.x * midX - eyeX) * gaze.weight);
    eyeY = eyeY + (int16_t)((midY - gaze.y * midY - eyeY) * gaze.weight);
    const int32_t narrow = g_eye->iris_min - 3, wide = g_eye->iris_max + 14;
    iScale = iScale + (int32_t)(((gaze.pupil < 0 ? narrow : wide) - (int32_t)iScale) * min(1.0f, fabsf(gaze.pupil)));
  }

  iScale = (uint16_t)lroundf(startBurst(dance.drop_s, dance.force, iScale));

  static uint8_t uThreshold = 128;
  uint8_t        lThreshold, n;
#ifdef TRACKING
  int16_t sampleX = g_eye->sclera_width / 2 - (eyeX / 2);
  int16_t sampleY =
      g_eye->sclera_height / 2 - (eyeY + g_eye->iris_height / 4);
  if (sampleY < 0 || g_eye->full_disc) {
    n = 0;
  } else {
    n = (pgm_read_byte(g_eye->upper + sampleY * g_eye->screen_w + sampleX) +
         pgm_read_byte(g_eye->upper + sampleY * g_eye->screen_w +
                       (g_eye->screen_w - 1 - sampleX))) /
        2;
  }
  uThreshold = (uThreshold * 3 + n) / 4;
  lThreshold = 254 - uThreshold;
#else
  uThreshold = lThreshold = 0;
#endif
  if (g_eye->full_disc) uThreshold = lThreshold = 0;

  int32_t lidOpen = 256;
  if (eye.blink.state || gaze.open < 256 || dance.blink * dance.lids < 0.995f) {
    const int32_t  danceOpen = (int32_t)(blinkOpen(t) * dance.blink * dance.lids);
    const uint32_t s         = max((int32_t)1, min(danceOpen, (int32_t)gaze.open));
    lidOpen    = s;
    n          = (uThreshold * s + 254 * (257 - s)) / 256;
    lThreshold = (lThreshold * s + 254 * (257 - s)) / 256;
  } else {
    n = uThreshold;
  }

  if (g_eye->lid_curves) {
    // The upper lid keeps the painted outline and sinks when the eye looks down.
    static int32_t drop = 0;  // 1/16 pixels
    const int32_t  range  = g_eye->sclera_height - g_eye->screen_h;
    const int32_t  target = 16 * (g_eye->lid_drop_max -
                                 (g_eye->lid_drop_max - g_eye->lid_drop_min) * eyeY / range);
    drop = (drop * 3 + target) / 4;
    placeLids(drop, lidOpen);
  }

  drawEye(iScale, eyeX, eyeY, n, lThreshold);
}

static void split(int16_t startValue, int16_t endValue, uint32_t startTime_local,
                  int32_t duration, int16_t range) {
  if (range >= 8) {
    range    /= 2;
    duration /= 2;
    int16_t  midValue = (startValue + endValue - range) / 2 + random(range);
    uint32_t midTime  = startTime_local + duration;
    split(startValue, midValue, startTime_local, duration, range);
    split(midValue, endValue, midTime, duration, range);
  } else {
    int32_t dt;
    int16_t v;
    while ((dt = (micros() - startTime_local)) < duration) {
      v = startValue + (((endValue - startValue) * dt) / duration);
      if (v < g_eye->iris_min) v = g_eye->iris_min;
      else if (v > g_eye->iris_max) v = g_eye->iris_max;
      frame(v);
    }
  }
}
