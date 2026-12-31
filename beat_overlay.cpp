#include "beat_overlay.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "dance.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "fx_eyes.h"
#include "line_canvas.h"
#include "settings.h"
#include "stage.h"

// The finished lines are in the byte order of the panel.
static constexpr uint16_t color(int r, int g, int b) {
  return (uint16_t)(LINE_RGB(r, g, b) >> 8 | LINE_RGB(r, g, b) << 8);
}
static const uint16_t kBlack  = 0;
static const uint16_t kWhite  = color(255, 255, 255);
static const uint16_t kGray   = color(130, 130, 130);
static const uint16_t kDark   = color(60, 60, 60);
static const uint16_t kBlue   = color(90, 170, 250);  // as in `bpm`
static const uint16_t kOrange = color(250, 160, 40);
static const uint16_t kDrop   = color(250, 90, 60);

// At the bottom, below the pupil. The panel is round: the lower corners have to stay inside.
static const int kMid    = PANEL_WIDTH / 2;
static const int kBoxW   = 188, kBoxY = 330, kBoxH = 108;
static const int kStateY = 338;
static const int kBarW   = 160, kBarY = 364;  // full when the kick has been gone for 8 bars
static const int kCountY = 376;

static const int32_t kDropShownMs = 4000, kBackShownMs = 1500;

// The current frame. The lines only read it.
static struct {
  bool     on;
  char     count[4], state[16];
  uint16_t count_color, state_color;
  int      scale;  // of the state
  int      bar;    // pixels, -1 = none
} s_f;

bool beat_overlay_on(void) { return s_f.on; }

void beat_overlay_begin_frame(uint8_t fx) {
  if (!MUSIC_DANCE) return;  // nobody asks what the microphones hear
  const uint8_t where = settings().beat_overlay;
  s_f.on = fx != FX_MUSIC && where == (g_eye_side == EYE_SIDE_LEFT ? BEAT_OVERLAY_LEFT : BEAT_OVERLAY_RIGHT);
  if (!s_f.on) return;

  const DanceCue& cue = stage_heard();
  s_f.scale = 3;
  s_f.bar   = -1;
  if (!cue.playing) {
    strcpy(s_f.count, "--");
    strcpy(s_f.state, "KEINE MUSIK");
    s_f.scale = 2;
    s_f.count_color = s_f.state_color = kGray;
    return;
  }
  snprintf(s_f.count, sizeof(s_f.count), "%u", (unsigned)cue.count);
  s_f.count_color = cue.known ? kWhite : kGray;

  const int32_t since = (int32_t)(eye_sync_clock_ms() - cue.drop_ms);  // the kick came back
  if (cue.gone) {
    snprintf(s_f.state, sizeof(s_f.state), "PAUSE %u", (unsigned)cue.gone_beats);
    s_f.state_color = kBlue;
    s_f.bar         = min((int)cue.gone_beats, 32) * kBarW / 32;
  } else if (cue.drop >= Dance::DROP_BEATS && since < kDropShownMs) {
    snprintf(s_f.state, sizeof(s_f.state), "DROP %u", (unsigned)cue.drop);
    s_f.state_color = kDrop;
  } else if (cue.drop && since < kBackShownMs) {
    snprintf(s_f.state, sizeof(s_f.state), "KICK %u", (unsigned)cue.drop);
    s_f.state_color = kOrange;
  } else {
    snprintf(s_f.state, sizeof(s_f.state), "%.1f BPM", 60000 / cue.period_ms);
    s_f.state_color = kGray;
  }
}

void beat_overlay_line(bool column, uint16_t index, uint16_t* out) {
  LineCanvas c = {column, index, out};
  c.rect(kMid - kBoxW / 2, kBoxY, kBoxW, kBoxH, kBlack);
  c.text(kMid, kStateY, s_f.scale, s_f.state_color, s_f.state);
  if (s_f.bar >= 0) {
    c.rect(kMid - kBarW / 2, kBarY, kBarW, 5, kDark);
    c.rect(kMid - kBarW / 2, kBarY, s_f.bar, 5, kBlue);
  }
  c.text(kMid, kCountY, 8, s_f.count_color, s_f.count);
}
