// Scanline-streaming renderer for the Uncanny Eyes.
// Reads baked eye graphics (sclera / iris / upper / lower) from PROGMEM,
// computes per-pixel values, and pushes them through display_async in
// QSPI_ASYNC_CHUNK_PX-sized chunks. Single-eye, single-display variant.
//
// Originally written by Phil Burgess / Paint Your Dragon for Adafruit
// Industries (MIT license). Adapted to this project's single-eye Waveshare
// ESP32-S3 AMOLED target.
//
// Built as .cpp (not .ino) so Arduino does not inject prototypes before
// EyeRuntime is visible.

#include <Arduino.h>
#include "config.h"
#include "eyes.h"
#include "eye_runtime.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "eye_anim.h"
#include "fx_eyes.h"

// Active asset (runtime gallery index); set before first render.
static const EyeRuntime* g_eye = nullptr;

void eye_renderer_set_active(const EyeRuntime* e) {
  g_eye = e;
}

// Autonomous iris motion uses a fractal behavior to simulate both the
// major reaction of the eye plus the continuous smaller adjustments.
uint16_t oldIris = 110, newIris = 110;

// Row-expand line buffers (defined in esp32-kitty-augen.ino).
extern uint16_t line_src[];
extern uint16_t line_dst[];

#include "display_async.h"
#include "display_sketch.h"

static uint16_t s_chunk_buf[QSPI_ASYNC_CHUNK_PX];
static uint32_t s_chunk_fill = 0;

#if DISPLAY_ROTATE_CCW90
// Software 90° CCW rotation: the CO5300 panel cannot rotate in hardware
// (Arduino_CO5300.cpp:43, no MV bit in MADCTL), so we render the eye in
// column-major source order and stream the result into the chip's normal
// row-major framebuffer. Each rendered+expanded source column becomes one
// or more panel rows. line_src is reused to hold a source column instead
// of a source row; that requires it to be at least as long along the H
// axis as it is along W.
static_assert(EYE_GALLERY_MAX_SCREEN_H <= EYE_GALLERY_MAX_SCREEN_W,
              "DISPLAY_ROTATE_CCW90 reuses line_src (sized to "
              "EYE_GALLERY_MAX_SCREEN_W) to hold one source column; "
              "MAX_SCREEN_H must not exceed MAX_SCREEN_W");
static void drawEyeColumn(uint32_t sx, uint32_t scleraYsave, uint32_t scleraX,
                          int32_t irisX, uint32_t iScale,
                          uint32_t uT, uint32_t lT);
static void expandColumn(const uint16_t* src, uint16_t* dst, uint16_t screen_h);
#else
static void drawEyeRow(uint32_t sy, uint32_t scleraXsave, uint32_t scleraY,
                       int32_t irisY, uint32_t iScale,
                       uint32_t uT, uint32_t lT);
static void expandRow(const uint16_t* src, uint16_t* dst, uint16_t screen_w);
#endif
static void emitRow(const uint16_t* dst);
static void emitRowFlushTail();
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

#if DISPLAY_ROTATE_CCW90
// 90° CCW rotation: feed the chip's row-major framebuffer with image
// columns read right-to-left. Panel row 0 = image column W-1 (rightmost);
// panel row W-1 = image column 0 (leftmost). Within each panel row, panel
// pixel px = image row iy = px (top-to-bottom of the source column).
static void drawEye(uint32_t iScale, uint32_t scleraX, uint32_t scleraY,
                    uint32_t uT, uint32_t lT) {
  display_setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT);

  display_pixelsBegin();

  const uint32_t scleraYsave = scleraY;
  const int32_t  irisXsave   = (int32_t)scleraX -
                               (g_eye->sclera_width - g_eye->iris_width) / 2;

  // Source columns iterate right-to-left. Each rendered+expanded source
  // column produces one panel row; Bresenham horizontal replication fills
  // the remaining panel rows that this source column spans (mirrors the
  // vertical replication in the row-major path).
  int32_t hAccum = 0;
  for (int32_t sx = (int32_t)g_eye->screen_w - 1; sx >= 0; sx--) {
    eye_gallery_check_fast_touch();
    if (g_eye->fx) {
      fx_render_line(true, (uint16_t)sx, line_src);
    } else {
      drawEyeColumn((uint32_t)sx, scleraYsave, scleraX + (uint32_t)sx,
                    irisXsave + sx, iScale, uT, lT);
    }
    expandColumn(line_src, line_dst, g_eye->screen_h);
    emitRow(line_dst);
    hAccum += (int32_t)RENDER_WIDTH - (int32_t)g_eye->screen_w;
    while (hAccum >= (int32_t)g_eye->screen_w) {
      hAccum -= (int32_t)g_eye->screen_w;
      emitRow(line_dst);
    }
  }

  emitRowFlushTail();
  display_pixelsEnd();
}
#else
static void drawEye(uint32_t iScale, uint32_t scleraX, uint32_t scleraY,
                    uint32_t uT, uint32_t lT) {
  display_setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT);

  display_pixelsBegin();

  const uint32_t scleraXsave = scleraX;
  int32_t        irisY       = (int32_t)scleraY -
                         (g_eye->sclera_height - g_eye->iris_height) / 2;

  int32_t vAccum = 0;
  for (uint32_t sy = 0; sy < g_eye->screen_h; sy++) {
    eye_gallery_check_fast_touch();
    if (g_eye->fx) {
      fx_render_line(false, (uint16_t)sy, line_src);
    } else {
      drawEyeRow(sy, scleraXsave, scleraY + sy, irisY + (int32_t)sy,
                 iScale, uT, lT);
    }
    expandRow(line_src, line_dst, g_eye->screen_w);
    emitRow(line_dst);
    vAccum += (int32_t)RENDER_HEIGHT - (int32_t)g_eye->screen_h;
    while (vAccum >= (int32_t)g_eye->screen_h) {
      vAccum -= g_eye->screen_h;
      emitRow(line_dst);
    }
  }

  emitRowFlushTail();
  display_pixelsEnd();
}
#endif

#if DISPLAY_ROTATE_CCW90
// Per-column dual of drawEyeRow: scleraX, irisX, lidX are constant for the
// column; scleraY, irisY, lidY (= sy) vary. Identical pixel formula, just
// transposed iteration order. Strided PROGMEM access into row-major eye
// assets — measurably slower than the row-major path (cache misses), but
// the only way to rotate without a full framebuffer.
static void drawEyeColumn(uint32_t sx, uint32_t scleraYsave, uint32_t scleraX,
                          int32_t irisX, uint32_t iScale,
                          uint32_t uT, uint32_t lT) {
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
      line_src[sy] = 0;
      continue;
    } else if (!irisXok || (irisY < 0) || (irisY >= g_eye->iris_height)) {
      p = g_eye->sclera ? pgm_read_word(g_eye->sclera + scleraY * g_eye->sclera_width + scleraX) : 0;
    } else {
      p = pgm_read_word(g_eye->polar + irisY * g_eye->iris_width + irisX);
      d = (iScale * (p & 0x7F)) / 128;
      if (d < g_eye->iris_map_height) {
        a = (g_eye->iris_map_width * (p >> 7)) / 512;
        p = pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + a);
      } else {
        p = g_eye->sclera ? pgm_read_word(g_eye->sclera + scleraY * g_eye->sclera_width + scleraX) : 0;
      }
    }
    if (light < 32) p = dim(p, light);
    line_src[sy] = (uint16_t)p;
  }
}

static void expandColumn(const uint16_t* src, uint16_t* dst, uint16_t screen_h) {
  uint16_t sy     = 0;
  int32_t  vAccum = 0;
  for (uint16_t ry = 0; ry < RENDER_HEIGHT; ry++) {
    dst[ry] = src[sy];
    vAccum += screen_h;
    while (vAccum >= (int32_t)RENDER_HEIGHT) {
      vAccum -= RENDER_HEIGHT;
      sy++;
    }
  }
}
#else
static void drawEyeRow(uint32_t sy, uint32_t scleraXsave, uint32_t scleraY,
                       int32_t irisY, uint32_t iScale,
                       uint32_t uT, uint32_t lT) {
  const uint16_t lidX_start =
      (g_eye_side == EYE_SIDE_LEFT) ? (g_eye->screen_w - 1) : 0;
  const int16_t lidX_step = (g_eye_side == EYE_SIDE_LEFT) ? -1 : 1;

  uint32_t scleraX = scleraXsave;
  int32_t  irisX =
      (int32_t)scleraXsave - (g_eye->sclera_width - g_eye->iris_width) / 2;
  uint16_t lidX = lidX_start;

  const uint16_t* const sclera_row =
      g_eye->sclera + scleraY * g_eye->sclera_width;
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
      line_src[sx] = 0;
      continue;
    } else if (!irisYok || (irisX < 0) || (irisX >= g_eye->iris_width)) {
      p = g_eye->sclera ? pgm_read_word(sclera_row + scleraX) : 0;
    } else {
      p = pgm_read_word(polar_row + irisX);
      d = (iScale * (p & 0x7F)) / 128;
      if (d < g_eye->iris_map_height) {
        a = (g_eye->iris_map_width * (p >> 7)) / 512;
        p = pgm_read_word(g_eye->iris + d * g_eye->iris_map_width + a);
      } else {
        p = g_eye->sclera ? pgm_read_word(sclera_row + scleraX) : 0;
      }
    }
    if (light < 32) p = dim(p, light);
    line_src[sx] = (uint16_t)p;
  }
}

static void expandRow(const uint16_t* src, uint16_t* dst, uint16_t screen_w) {
  uint16_t sx     = 0;
  int32_t  hAccum = 0;
  for (uint16_t rx = 0; rx < RENDER_WIDTH; rx++) {
    dst[rx] = src[sx];
    hAccum += screen_w;
    while (hAccum >= (int32_t)RENDER_WIDTH) {
      hAccum -= RENDER_WIDTH;
      sx++;
    }
  }
}
#endif

static void emitRow(const uint16_t* dst) {
  for (uint32_t i = 0; i < RENDER_WIDTH; i++) {
    s_chunk_buf[s_chunk_fill++] = dst[i];
    if (s_chunk_fill == QSPI_ASYNC_CHUNK_PX) {
      display_pixelsQueueChunk(s_chunk_buf, s_chunk_fill);
      s_chunk_fill = 0;
    }
  }
}

static void emitRowFlushTail() {
  if (s_chunk_fill) {
    display_pixelsQueueChunk(s_chunk_buf, s_chunk_fill);
    s_chunk_fill = 0;
  }
}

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
  if (!eye.blink.state) return 256;
  uint32_t s = t - eye.blink.startTime;
  s = s >= eye.blink.duration ? 255 : 255 * s / eye.blink.duration;
  return eye.blink.state == DEBLINK ? 1 + s : 256 - s;
}

static void frame(uint16_t iScale) {
  // `split()` can call `frame()` many times before `loop()` returns — touch
  // and sync must be polled here, not only from `loop()`, or events are
  // missed and RX latency balloons (split runs for up to ~10 s per call).
  eye_gallery_poll_touch_during_render();
  eye_sync_tick();

  static uint32_t frames = 0;
  int16_t         eyeX, eyeY;
  uint32_t        t = micros();

  if (!(++frames & 255)) {
    float elapsed = (millis() - startTime) / 1000.0f;
    if (elapsed > 0) {
      Serial.print("FPS=");
      Serial.println((uint16_t)(frames / elapsed));
    }
  }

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

  if (g_eye->fx) {
    FxFrame f;
    f.t     = eye_sync_clock_ms();
    f.gazeX = eyeX;
    f.gazeY = eyeY;
    f.pupil = use_sync_motion ? eye_anim_frame_pupil(t) : 512;
    f.open  = blinkOpen(t);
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
  if (eye.blink.state) {
    const uint32_t s = blinkOpen(t);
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
