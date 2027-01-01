#include "settings.h"

#include <Arduino.h>
#include <Preferences.h>

#include "config.h"
#include "display_sketch.h"
#include "eye_side.h"

static const uint8_t  k_brightness[]    = {2, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
static constexpr uint16_t k_auto_change_s[] = {0, 15, 30, 60, 120, 300, 600, 1800};
static constexpr int      k_auto_change_num = sizeof(k_auto_change_s) / sizeof(k_auto_change_s[0]);

static constexpr int auto_change_index(int seconds, int i = 0) {
  return i == k_auto_change_num || k_auto_change_s[i] == seconds ? i : auto_change_index(seconds, i + 1);
}
static_assert(auto_change_index(EYE_AUTO_CHANGE_S) < k_auto_change_num, "not in k_auto_change_s");

static Settings s_settings   = {DISPLAY_BRIGHTNESS, EYE_SYNC_CHANNEL, auto_change_index(EYE_AUTO_CHANGE_S),
                                EYE_MUSIC_DANCE, EYE_BEAT_OVERLAY, MENU_CLOSED, 0};
static uint32_t s_changed_ms = 0;

static bool valid(const Settings& s) {
  return s.brightness >= 1 && s.brightness <= 100 && s.channel >= 1 &&
         s.channel <= SETTINGS_CHANNEL_MAX && s.auto_change < k_auto_change_num && s.dance < DANCE_NUM &&
         s.beat_overlay < BEAT_OVERLAY_NUM && s.menu < MENU_NUM;
}

void settings_init(void) {
  Preferences nvs;
  if (!nvs.begin("kitty", /*readOnly=*/true)) {
    return;  // nothing saved yet
  }
  Settings s = s_settings;
  s.channel  = nvs.getUChar("channel", s.channel);
  if (valid(s)) {
    s_settings = s;
  }
  // Apart from the channel: without that one the eyes would not find each other.
  s              = s_settings;
  s.brightness   = nvs.getUChar("brightness", s.brightness);
  s.auto_change  = (uint8_t)auto_change_index((int)nvs.getUInt("change_s", settings_auto_change_s()));
  s.dance        = nvs.getUChar("dance", s.dance);
  s.beat_overlay = nvs.getUChar("overlay", s.beat_overlay);
  nvs.end();
  if (valid(s)) {
    s_settings = s;
  }
  Serial.printf("settings: start with channel %u, brightness %u%%\n", s_settings.channel, s_settings.brightness);
}

// All but the channel. Between two frames.
static void save(void) {
  Preferences nvs;
  const bool  ok = nvs.begin("kitty", /*readOnly=*/false) && nvs.putUChar("brightness", s_settings.brightness) &&
                  nvs.putUInt("change_s", settings_auto_change_s()) && nvs.putUChar("dance", s_settings.dance) &&
                  nvs.putUChar("overlay", s_settings.beat_overlay);
  nvs.end();
  Serial.println(ok ? "settings: saved" : "settings: saving FAILED");
}

void settings_save_channel(void) {
  Preferences nvs;
  if (!nvs.begin("kitty", /*readOnly=*/false) || !nvs.putUChar("channel", s_settings.channel)) {
    Serial.println("settings: saving the channel FAILED");
  }
  nvs.end();
}

const Settings& settings(void) { return s_settings; }

uint32_t settings_changed_ms(void) { return s_changed_ms; }

uint16_t settings_auto_change_s(void) { return k_auto_change_s[s_settings.auto_change]; }

static void take_over(const Settings& s) {
  const bool dimmed = s.brightness != s_settings.brightness;
  const bool saved  = s.menu == MENU_SAVED && s_settings.menu == MENU_OPEN;
  if (s.menu != s_settings.menu) Serial.printf("menu: %s\n", s.menu == MENU_OPEN ? "open" : "closed");
  s_settings        = s;
  s_changed_ms      = millis();
  Serial.printf("settings: brightness %u%%, channel %u, eye change %u s, beat %s, beat overlay %s\n", s.brightness,
                s.channel, settings_auto_change_s(), s.dance == DANCE_DEMO ? "demo" : s.dance ? "on" : "off",
                s.beat_overlay == BEAT_OVERLAY_LEFT ? "left" : s.beat_overlay ? "right" : "off");
  if (dimmed) {
    display_setBrightness((uint8_t)(s.brightness * 255 / 100));
  }
  if (saved) save();
}

static void change(Settings s) {
  s.revision++;
  take_over(s);
}

void settings_step_brightness(int dir) {
  Settings s = s_settings;
  // The next value of the list, also if the current one is not in it.
  if (dir > 0) {
    for (uint8_t b : k_brightness) {
      if (b > s_settings.brightness) {
        s.brightness = b;
        break;
      }
    }
  } else {
    for (uint8_t b : k_brightness) {
      if (b < s_settings.brightness) {
        s.brightness = b;
      }
    }
  }
  if (s.brightness != s_settings.brightness) {
    change(s);
  }
}

void settings_step_channel(int dir) {
  Settings s = s_settings;
  s.channel  = (uint8_t)((s.channel - 1 + dir + SETTINGS_CHANNEL_MAX) % SETTINGS_CHANNEL_MAX + 1);
  change(s);
}

void settings_step_auto_change(int dir) {
  Settings  s    = s_settings;
  const int next = s.auto_change + dir;
  if (next >= 0 && next < k_auto_change_num) {
    s.auto_change = (uint8_t)next;
    change(s);
  }
}

void settings_step_dance(int dir) {
  Settings  s    = s_settings;
  const int next = s.dance + dir;
  if (next >= 0 && next < DANCE_NUM) {
    s.dance = (uint8_t)next;
    change(s);
  }
}

void settings_step_beat_overlay(int dir) {
  Settings  s    = s_settings;
  const int next = s.beat_overlay + dir;
  if (next >= 0 && next < BEAT_OVERLAY_NUM) {
    s.beat_overlay = (uint8_t)next;
    change(s);
  }
}

void settings_set_menu(uint8_t menu) {
  Settings s = s_settings;
  s.menu     = menu;
  change(s);
}

void settings_next_beat_overlay(void) {
  Settings s     = s_settings;
  s.beat_overlay = (uint8_t)((s.beat_overlay + 1) % BEAT_OVERLAY_NUM);
  change(s);
}

void settings_toggle_demo(void) {
  Settings s = s_settings;
  s.dance    = s.dance == DANCE_DEMO ? DANCE_ON : DANCE_DEMO;
  change(s);
}

void settings_receive(const Settings& other) {
  if (!valid(other)) {
    return;
  }
  const int32_t newer = (int32_t)(other.revision - s_settings.revision);
  const bool    same  = other.brightness == s_settings.brightness &&
                    other.channel == s_settings.channel &&
                    other.auto_change == s_settings.auto_change &&
                    other.dance == s_settings.dance &&
                    other.beat_overlay == s_settings.beat_overlay &&
                    other.menu == s_settings.menu;
  // Changed on both while they could not hear each other: the left eye decides.
  if (newer > 0 || (newer == 0 && !same && g_eye_side == EYE_SIDE_RIGHT)) {
    take_over(other);
  }
}
