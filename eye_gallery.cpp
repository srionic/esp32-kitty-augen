#include <Arduino.h>
#include <Wire.h>
#include <esp_random.h>

#include "config.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "fx_eyes.h"
#include "menu.h"
#include "settings.h"
#include "stage.h"

// Lewis He SensorLib — CST9217 touch driver.
// https://github.com/lewisxhe/SensorLib  (`arduino-cli lib install SensorLib`)
// EYE_GALLERY_HAS_TOUCH is set in config.h (default 1). arduino-cli resolves
// library paths from plain #include lines; __has_include() is invisible to its
// scanner and was causing SensorLib/src to never be added to the build path.
#if EYE_GALLERY_HAS_TOUCH
#include <TouchDrv.hpp>
#include "touch/TouchDrvCST92xx.h"
#endif

// Waveshare ESP32-S3-Touch-AMOLED-1.75 — docs/hardware-notes.md
#define EYE_GALLERY_TP_RESET 40
#define EYE_GALLERY_TP_INT   11
#define EYE_GALLERY_I2C_SDA  15
#define EYE_GALLERY_I2C_SCL  14
#define EYE_GALLERY_TOUCH_ADDR 0x5A

#ifndef EYE_GALLERY_TOUCH_LOG
#define EYE_GALLERY_TOUCH_LOG 0
#endif

static size_t   s_gallery_idx = 0;
// Latest change or touch, on either display; the automatic change waits from here.
static uint32_t s_active_ms   = 0;
static uint32_t s_touched_ms  = 0;  // latest touch, on either display

#if EYE_GALLERY_HAS_TOUCH
enum class GestureState {
  IDLE,
  PENDING,  // finger down, may become a swipe
  DRAG,     // interacting with the design until release
  DONE
};

static TouchDrvCST92xx s_touch;
static bool            s_touch_ok = false;
static GestureState    s_gesture_state = GestureState::IDLE;
static int16_t         s_touch_x0, s_touch_y0;
static int16_t         s_touch_x, s_touch_y;  // latest point
static int             s_touch_side = 1;      // half of the picture it is on: -1 left, 1 right
static uint32_t        s_drag_end_ms = 0;
static uint32_t        s_drag_tx_ms = 0;
static uint32_t        s_touch_start_ms = 0;
static int             s_far_dx = 0;          // furthest sideways since s_touch_x0
static bool            s_follow = false;      // the picture follows the finger already
static uint32_t        s_down_ms = 0;         // finger down
static bool            s_still = false;       // it has not moved since
static uint32_t        s_last_touch_ms = 0;   // latest point
static uint32_t        s_last_report_ms = 0;  // latest sign of the chip, also without a point

static FxContacts s_fingers;
static bool s_pending_next = false;
static bool s_pending_prev = false;
static bool s_pending_drag_end = false;
static bool s_pending_menu = false;
static bool s_pending_tap = false;  // on the menu, at s_touch_x0, s_touch_y0

// Rotate raw panel-native touch coords into image-space coords, so the
// gesture state machine sees coordinates that match the user's view of
// the rotated image. No-op when DISPLAY_ROTATE_CCW90 is 0. Square panel
// (W == H == PANEL_WIDTH).
static inline void rotate_touch_ccw90(int16_t& x, int16_t& y) {
#if DISPLAY_ROTATE_CCW90
  const int16_t rx = x, ry = y;
  x = (PANEL_WIDTH - 1) - ry;
  y = rx;
#else
  (void)x; (void)y;
#endif
}

// How far the picture turns when the finger moves from the latest point to x, y: it
// follows the finger around the middle. Close to the middle that would be very fast, so
// there the finger acts as if it was kLever away on the side where it came from.
static float spin_turns(int16_t x, int16_t y) {
  static constexpr float kLever = 90;  // pixels
  const float dx = x - s_touch_x, dy = y - s_touch_y;
  float       rx = (x + s_touch_x - PANEL_WIDTH) / 2.0f;
  const float ry = (y + s_touch_y - PANEL_WIDTH) / 2.0f;
  const float r  = sqrtf(rx * rx + ry * ry);
  if (r > kLever) {
    s_touch_side = rx < 0 ? -1 : 1;
  } else {
    rx += s_touch_side * (kLever - r);
  }
  const float d = rx * rx + ry * ry;
  return (rx * dy - ry * dx) / (d > kLever * kLever ? d : kLever * kLever) / 6.2831853f;
}

// A swipe is a short, straight stroke to the side with one finger. Only its whole way counts,
// not single points: the chip reports few of them, and thumbs move in a slight arc.
static constexpr int      kSwipeMin      = 45;   // pixels, about 4.5 mm; the first ones are often missed
static constexpr int      kSwipeBand     = 130;  // pixels from the middle to that of the stroke
static constexpr int      kSwipeBandSpin = 80;   // the same where a stroke along the edge turns the picture
static constexpr int      kSwipeStart    = 10;   // pixels until the direction shows
static constexpr int      kSwipeBack     = 25;   // pixels; going back further is scratching
static constexpr uint32_t kSwipeMaxMs    = 600;

static int swipe_band(void) {
  return fx_can_spin(eye_gallery[s_gallery_idx].fx) ? kSwipeBandSpin : kSwipeBand;
}

// Whether the way of the finger to x, y has the direction and the place of a swipe.
static bool swipe_shaped(int x, int y) {
  return abs(x - s_touch_x0) * 2 > abs(y - s_touch_y0) * 3 &&  // up to 34 degrees
         abs((s_touch_y0 + y) / 2 - PANEL_WIDTH / 2) <= swipe_band();
}

// Whether the finger, still on the glass, does something that no swipe does.
static bool swipe_ruled_out(int dx, uint32_t now) {
  if (now - s_touch_start_ms > kSwipeMaxMs) {
    return true;
  }
  if (abs(s_far_dx) > kSwipeBack && (s_far_dx > 0 ? s_far_dx - dx : dx - s_far_dx) > kSwipeBack) {
    return true;
  }
  if (abs(dx) > abs(s_far_dx)) {
    s_far_dx = dx;
  }
  return false;
}

// Whether the whole way of the finger, now lifted, was a swipe.
static bool was_swipe(void) {
  // Reports go on for about 60 ms after lifting.
  return s_last_report_ms - s_touch_start_ms <= kSwipeMaxMs + 60 &&
         abs(s_touch_x - s_touch_x0) >= kSwipeMin && swipe_shaped(s_touch_x, s_touch_y);
}

static bool can_drag(uint8_t fx) {
  return fx_can_spin(fx) || fx_tracks_fingers(fx);
}

static bool drag_active(void) {
  return s_gesture_state == GestureState::DRAG ||
         (s_gesture_state == GestureState::PENDING &&
          can_drag(eye_gallery[s_gallery_idx].fx));
}

static void drag_end(bool stop) {
  if (s_fingers.count) {
    s_fingers = {};
    s_fingers.changed = stage_clock_ms();
  } else fx_spin_release(stage_clock_ms(), stop);
  s_pending_drag_end = true;
}

static void touch_poll_once(void) {
  if (!s_touch_ok) {
    return;
  }

  const uint8_t fx = eye_gallery[s_gallery_idx].fx;
  const bool track = fx_tracks_fingers(fx) && !menu_visible();
  const bool     pressed = s_touch.isPressed();
  const uint32_t now     = millis();
  uint8_t        n       = 0;
  int16_t        px = 0, py = 0;
  if (pressed) {
    const TouchPoints& tp = s_touch.getTouchPoints();
    n = tp.getPointCount();
    if (n) {
      const TouchPoint& raw = tp.getPoint(0);
      px = raw.x;
      py = raw.y;
      rotate_touch_ccw90(px, py);
      if (track && s_gesture_state != GestureState::DONE) {
        auto scale = [](int v) -> uint8_t {
          return constrain(v, 0, PANEL_WIDTH - 1) * 255 / (PANEL_WIDTH - 1);
        };
        if (!s_fingers.count) s_fingers.changed = stage_clock_ms();
        s_fingers.count = min(2, (int)n);
        for (int i = 0; i < s_fingers.count; i++) {
          const auto& point = tp.getPoint(i);
          int16_t x = point.x, y = point.y;
          rotate_touch_ccw90(x, y);
          if (g_eye_side == EYE_SIDE_LEFT) x = PANEL_WIDTH - 1 - x;
          s_fingers.point[i] = {scale(x), scale(y)};
        }
      }
    }
    s_last_report_ms = now;
    s_active_ms      = now;
    s_touched_ms     = now;
#if EYE_GALLERY_TOUCH_LOG
    Serial.printf("T %u %u %d %d\n", (unsigned)now, (unsigned)n, (int)px, (int)py);
#endif
  }

  // Also while the finger holds an interactive picture.
  // A stationary DMT flight reaches full speed at three seconds. Leave
  // the top of the glass available for the usual long press.
  const bool menuZone = fx != FX_DMT || s_touch_y0 < PANEL_HEIGHT / 6;
  if (pressed && menuZone && (!track || n < 2) && s_still && now - s_down_ms >= MENU_HOLD_MS &&
      (s_gesture_state == GestureState::PENDING || s_gesture_state == GestureState::DRAG)) {
    if (drag_active()) {
      drag_end(true);
    }
    s_pending_menu  = true;
    s_gesture_state = GestureState::DONE;
    return;
  }

  if (n == 0) {
    // The CST9217 reports about every 10 ms while it is touched, but most reports have no
    // point, sometimes for more than half a second. So only silence means that the finger
    // is gone. It comes about 60 ms late; meanwhile the picture moves on.
    const uint32_t silent = now - s_last_report_ms;
    if (drag_active()) {
      if (silent > 45 && s_gesture_state == GestureState::PENDING && was_swipe()) {
        drag_end(true);
        (s_touch_x > s_touch_x0 ? s_pending_next : s_pending_prev) = true;
        s_gesture_state = GestureState::DONE;
      } else if (silent > 45) {
        // Hardly any point for so long: the finger was resting before it was lifted.
        drag_end(s_last_report_ms - s_last_touch_ms > 170);
        s_drag_end_ms   = now;
        s_gesture_state = GestureState::IDLE;
      }
    } else if (silent > 100) {
      s_gesture_state = GestureState::IDLE;
    }
    return;
  }

  s_last_touch_ms = now;
  const bool interactive = can_drag(fx);

  if (s_gesture_state == GestureState::IDLE) {
    // Lost contact while turning: this is not a new swipe, nor a new hold.
    const bool again = interactive && now - s_drag_end_ms < 250;
    if (!again || !s_still || abs(px - s_touch_x0) > 40 || abs(py - s_touch_y0) > 40) {
      s_touch_x0 = px;
      s_touch_y0 = py;
      s_down_ms  = now;
      s_still    = !again;
    }
    s_touch_x        = px;
    s_touch_y        = py;
    s_touch_side     = px < PANEL_WIDTH / 2 ? -1 : 1;
    s_touch_start_ms = now;
    s_far_dx         = 0;
    s_follow         = again;
    if (menu_visible()) {
      s_pending_tap   = true;
      s_gesture_state = GestureState::DONE;
      return;
    }
    s_gesture_state = again ? GestureState::DRAG : GestureState::PENDING;
    if (track && n > 1) {
      s_gesture_state = GestureState::DRAG;
      s_still = false;
    } else if (fx_can_spin(fx)) {
      fx_spin_grab(stage_clock_ms());
    }
    return;
  }

  if (s_gesture_state == GestureState::DONE) {
    // Wait for release before next gesture.
    return;
  }

  const int dx = px - s_touch_x0, dy = py - s_touch_y0;
  // Whoever holds on for the menu may tremble a little.
  const int slack = now - s_down_ms > 1000 ? 40 : (interactive ? 30 : 20);
  if (abs(dx) > slack || abs(dy) > slack) {
    s_still = false;
  }

  if (track) {
    // The picture follows the finger from the start, also while this may become a swipe.
    if (n > 1) {
      s_still         = false;
      s_gesture_state = GestureState::DRAG;
    }
    s_touch_x = px;
    s_touch_y = py;
  } else if (drag_active()) {
    // The picture rests as long as this may become a swipe, or it would turn before the
    // style changes.
    if (s_gesture_state == GestureState::DRAG ||
        ((abs(dx) > kSwipeStart || abs(dy) > kSwipeStart) && !swipe_shaped(px, py))) {
      s_follow = true;
    }
    const float turns = spin_turns(px, py);
    fx_spin_move(stage_clock_ms(), s_follow ? turns : 0);
    s_touch_x = px;
    s_touch_y = py;
  }

  if (s_gesture_state == GestureState::PENDING) {
    if (interactive) {
      // Whether it was a swipe is decided when the finger lifts.
      if (swipe_ruled_out(dx, now)) {
        s_gesture_state = GestureState::DRAG;
      }
    } else if (!s_still) {
      // Discrete style switching: one change per swipe.
      if (abs(dx) > abs(dy)) {
        (dx > 0 ? s_pending_next : s_pending_prev) = true;
      }
      s_gesture_state = GestureState::DONE;
    }
  }
}
#endif

void eye_gallery_apply_pending(void) {
#if EYE_GALLERY_HAS_TOUCH
#if EYE_SYNC_ENABLE
  // The other display waits from this touch too, whatever it does.
  static uint32_t s_told_ms = 0, s_told_report_ms = 0;
  if (s_last_report_ms != s_told_report_ms && millis() - s_told_ms >= 500) {
    s_told_ms        = millis();
    s_told_report_ms = s_last_report_ms;
    eye_sync_broadcast_touch();
  }
#endif
  if (s_pending_menu) {
    s_pending_menu = false;
    menu_open();
  }
  if (s_pending_tap) {
    s_pending_tap = false;
    if (menu_visible()) {
      menu_tap(s_touch_x0, s_touch_y0);
    }
  }
  // First, because changing the style ends the turning.
  const uint32_t now = millis();
  const uint8_t fx = eye_gallery[s_gallery_idx].fx;
  if (fx_tracks_fingers(fx)) fx_set_contacts(fx, s_fingers, false, stage_clock_ms());
  if (s_pending_drag_end || (drag_active() && now - s_drag_tx_ms >= 30)) {
    s_pending_drag_end = false;
    s_drag_tx_ms       = now;
#if EYE_SYNC_ENABLE
    if (fx_tracks_fingers(fx)) eye_sync_broadcast_contacts(&s_fingers);
    else eye_sync_broadcast_spin();
#endif
  }
  if (s_pending_next) {
    s_pending_next = false;
    eye_gallery_next();
  }
  if (s_pending_prev) {
    s_pending_prev = false;
    eye_gallery_prev();
  }
#endif
}

void eye_gallery_init(void) {
  s_gallery_idx = 0;
  eye_renderer_set_active(&eye_gallery[s_gallery_idx]);
  Serial.print("eye_gallery: start ");
  Serial.println(eye_gallery[s_gallery_idx].name);
}

void eye_gallery_next(void) {
  s_gallery_idx = (s_gallery_idx + 1) % EYE_GALLERY_NUM;
  s_active_ms   = millis();
  eye_renderer_set_active(&eye_gallery[s_gallery_idx]);
  Serial.print("eye_gallery: -> ");
  Serial.println(eye_gallery[s_gallery_idx].name);
#if EYE_SYNC_ENABLE
  eye_sync_broadcast_index((uint8_t)s_gallery_idx);
#endif
}

void eye_gallery_prev(void) {
  s_gallery_idx = (s_gallery_idx + EYE_GALLERY_NUM - 1) % EYE_GALLERY_NUM;
  s_active_ms   = millis();
  eye_renderer_set_active(&eye_gallery[s_gallery_idx]);
  Serial.print("eye_gallery: <- ");
  Serial.println(eye_gallery[s_gallery_idx].name);
#if EYE_SYNC_ENABLE
  eye_sync_broadcast_index((uint8_t)s_gallery_idx);
#endif
}

void eye_gallery_show_music(void) {
  for (unsigned i = 0; i < EYE_GALLERY_NUM; i++) {
    if (eye_gallery[i].fx != FX_MUSIC) continue;
    eye_gallery_apply_remote_index((uint8_t)i);
#if EYE_SYNC_ENABLE
    eye_sync_broadcast_index((uint8_t)i);
#endif
    return;
  }
}

void eye_gallery_apply_remote_index(uint8_t idx) {
  if (idx >= EYE_GALLERY_NUM) {
    return;  // ignore garbage from the wire
  }
  if ((size_t)idx == s_gallery_idx) {
    return;  // already in sync
  }
  s_gallery_idx = (size_t)idx;
  s_active_ms   = millis();
  eye_renderer_set_active(&eye_gallery[s_gallery_idx]);
  Serial.print("eye_gallery: <- ");  // arrow distinguishes remote from local "->"
  Serial.println(eye_gallery[s_gallery_idx].name);
}

void eye_gallery_touched(void) { s_active_ms = s_touched_ms = millis(); }

uint32_t eye_gallery_touch_ms(void) { return s_touched_ms; }

// Any eye but the current one, and no FX_MUSIC: that one only comes by hand. From the hardware generator: random() is seeded for the
// animation, which both boards have to run alike.
static void show_random(void) {
  if (EYE_GALLERY_NUM < 3) {
    return;
  }
  const size_t before = s_gallery_idx;
  do {
    s_gallery_idx = esp_random() % EYE_GALLERY_NUM;
  } while (s_gallery_idx == before || eye_gallery[s_gallery_idx].fx == FX_MUSIC);
  s_active_ms   = millis();
  eye_renderer_set_active(&eye_gallery[s_gallery_idx]);
  Serial.print("eye_gallery: ~> ");
  Serial.println(eye_gallery[s_gallery_idx].name);
#if EYE_SYNC_ENABLE
  eye_sync_broadcast_index((uint8_t)s_gallery_idx);
#endif
}

void eye_gallery_auto_change(void) {
  const uint32_t interval_ms = settings_auto_change_s() * 1000u;
  const uint32_t now         = millis();
  if (eye_gallery[s_gallery_idx].fx == FX_MUSIC) {
    return;  // whoever wants to watch the music decides when it is enough
  }
  if (interval_ms == 0 || now - s_active_ms < interval_ms ||
      now - settings_changed_ms() < interval_ms) {
    return;
  }
  // One board changes both. The right one only does it if it is alone.
  int rssi;
  if (g_eye_side == EYE_SIDE_LEFT || !eye_sync_peer(&rssi)) {
    show_random();
  }
}

void eye_gallery_touch_begin(void) {
#if !EYE_GALLERY_HAS_TOUCH
  Serial.println(
      "eye_gallery: touch disabled (install SensorLib: arduino-cli lib "
      "install SensorLib)");
#else
  pinMode(EYE_GALLERY_TP_RESET, OUTPUT);
  digitalWrite(EYE_GALLERY_TP_RESET, LOW);
  delay(30);
  digitalWrite(EYE_GALLERY_TP_RESET, HIGH);
  delay(50);

  s_touch.setPins(EYE_GALLERY_TP_RESET, EYE_GALLERY_TP_INT);
  s_touch_ok = s_touch.begin(Wire, EYE_GALLERY_TOUCH_ADDR, EYE_GALLERY_I2C_SDA,
                             EYE_GALLERY_I2C_SCL);
  if (!s_touch_ok) {
    Serial.println("eye_gallery: touch begin failed (serial n still works)");
    return;
  }
  // INT is active-low; weak pull-up helps a stable idle level when idle.
  pinMode(EYE_GALLERY_TP_INT, INPUT_PULLUP);

  s_touch.setMaxCoordinates(466, 466);
  s_touch.setMirrorXY(true, true);
  Serial.print("eye_gallery: touch ok ");
  Serial.println(s_touch.getModelName());
#endif
}

void eye_gallery_poll_touch_during_render(void) {
#if EYE_GALLERY_HAS_TOUCH
  touch_poll_once();
  eye_gallery_apply_pending();
#endif
}

void eye_gallery_check_fast_touch(void) {
#if EYE_GALLERY_HAS_TOUCH
  if (s_touch_ok && digitalRead(EYE_GALLERY_TP_INT) == LOW) {
    touch_poll_once();
  }
#endif
}

void eye_gallery_poll(void) {
  while (Serial.available()) {
    int c = Serial.read();
    if (c == 'n' || c == 'N') {
      eye_gallery_next();
    }
    if (c == 'd') {
      settings_toggle_demo();
    }
    if (c == 'c') {
      settings_next_beat_overlay();
    }
  }

#if EYE_GALLERY_HAS_TOUCH
  touch_poll_once();
  eye_gallery_apply_pending();
#endif
}
