#include "menu.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "line_canvas.h"
#include "music.h"
#include "render_perf.h"
#include "settings.h"
#include "wifi_ota.h"

static const uint16_t kWhite  = LINE_RGB(255, 255, 255);
static const uint16_t kGray   = LINE_RGB(150, 150, 160);
static const uint16_t kButton = LINE_RGB(56, 56, 66);
static const uint16_t kGreen  = LINE_RGB(90, 220, 110);
static const uint16_t kYellow = LINE_RGB(250, 200, 70);
static const uint16_t kRed    = LINE_RGB(255, 95, 85);

// The panel is round: everything has to stay inside the circle.
static const int kMid       = PANEL_WIDTH / 2;
static const int kTitleY    = 42;   // middle
static const int kTitleTapY = 70;   // down to here, if there is no other eye
static const int kButtonDx  = 130;  // - and + left and right of the middle
static const int kButtonR   = 25;
static const int kTapHeight = 30;   // half the height of a row
static const int kStatusY   = 290;
static const int kStatusGap = 26;
static const int kMusicY    = 222;  // the box with tempo and level
static const int kMusicW    = 310;
static const int kMusicH    = 138;
static const int kBarW      = 250;
static const int kSaveY     = 410;  // middle of the button
static const int kSaveTapY  = 380;  // from here down
static const int kSaveW     = 210;
static const int kSaveH     = 46;

enum Page : uint8_t { PAGE_GENERAL, PAGE_MUSIC, PAGE_NUM };
static const char* const k_title[PAGE_NUM] = {"ALLGEMEIN", "AUDIO"};

static void brightness_text(char* out, size_t size) { snprintf(out, size, "%u %%", (unsigned)settings().brightness); }
static void channel_text(char* out, size_t size) { snprintf(out, size, "%u", (unsigned)settings().channel); }
static void change_text(char* out, size_t size) {
  const unsigned seconds = settings_auto_change_s();
  if (seconds == 0) snprintf(out, size, "AUS");
  else if (seconds < 60) snprintf(out, size, "%u S", seconds);
  else snprintf(out, size, "%u MIN", seconds / 60);
}
static void dance_text(char* out, size_t size) {
  snprintf(out, size, settings().dance == DANCE_DEMO ? "DEMO" : settings().dance ? "AN" : "AUS");
}
static void overlay_text(char* out, size_t size) {
  snprintf(out, size, settings().beat_overlay == BEAT_OVERLAY_LEFT ? "LINKS" : settings().beat_overlay ? "RECHTS" : "AUS");
}

struct Row {
  Page        page;
  int         y;  // middle
  const char* label;
  void (*step)(int dir);
  void (*value)(char* out, size_t size);
};
static const Row k_rows[] = {
    {PAGE_GENERAL, 110, "HELLIGKEIT", settings_step_brightness, brightness_text},
    {PAGE_GENERAL, 174, "AUTOM. WECHSEL", settings_step_auto_change, change_text},
    {PAGE_GENERAL, 238, "WLAN-KANAL", settings_step_channel, channel_text},
    {PAGE_MUSIC, 110, "BEAT-MODUS", settings_step_dance, dance_text},
    {PAGE_MUSIC, 174, "BEAT-ANZEIGE", settings_step_beat_overlay, overlay_text},
};
static const int kRows = sizeof(k_rows) / sizeof(k_rows[0]);

struct Text {
  char     text[26];
  uint16_t color;
};

// The current frame. The lines only read it.
static Page     s_page;
static bool     s_alone;  // no other eye that could show the other page
static char     s_value[kRows][12];
static Text     s_status[3];
static Text     s_tempo;
static int      s_level;  // pixels of the bar
static uint16_t s_level_color;

bool menu_visible(void) { return settings().menu == MENU_OPEN; }

bool menu_shows_wifi(void) { return menu_visible() && s_page == PAGE_GENERAL; }

void menu_open(void) {
  if (!menu_visible()) settings_set_menu(MENU_OPEN);
}

void menu_tap(int16_t x, int16_t y) {
  if (y >= kSaveTapY) {
    settings_set_menu(MENU_SAVED);
    return;
  }
  if (s_alone && y < kTitleTapY) {
    s_page = s_page == PAGE_GENERAL ? PAGE_MUSIC : PAGE_GENERAL;
    return;
  }
  if (s_page == PAGE_MUSIC && y >= kMusicY && y < kMusicY + kMusicH && abs(x - kMid) <= kMusicW / 2) {
    settings_set_menu(MENU_CLOSED);
    eye_gallery_show_music();
    return;
  }
  for (const Row& row : k_rows) {
    if (row.page == s_page && abs(y - row.y) <= kTapHeight && abs(x - kMid) >= kButtonDx - 50) {
      row.step(x < kMid ? -1 : 1);
    }
  }
}

// --- Texts -------------------------------------------------------------------

static uint16_t signal_color(int rssi) {
  return rssi >= -67 ? kGreen : (rssi >= -80 ? kYellow : kRed);
}

static void set_status(int i, uint16_t color, const char* format, int a = 0) {
  s_status[i].color = color;
  snprintf(s_status[i].text, sizeof(s_status[i].text), format, a);
}

static void wifi_text(void) {
  const WifiStatus wifi = wifi_ota_status();
  switch (wifi.net) {
    case WifiNet::OFF:        set_status(0, kGray, "WLAN AUS"); break;
    case WifiNet::SEARCHING:  set_status(0, kGray, "WLAN SUCHT..."); break;
    case WifiNet::NOT_FOUND:  set_status(0, kRed, "WLAN NICHT GEFUNDEN"); break;
    case WifiNet::ELSEWHERE:  set_status(0, kYellow, "WLAN IST AUF KANAL %d", wifi.channel); break;
    case WifiNet::CONNECTING: set_status(0, kGray, "WLAN VERBINDET..."); break;
    case WifiNet::FAILED:     set_status(0, kRed, "WLAN LEHNT AB"); break;
    case WifiNet::CONNECTED:
      set_status(0, signal_color(wifi.rssi), "WLAN OK %d dBm", wifi.rssi);
      break;
  }
}

static void music_text(void) {
  static MusicState m;
  music_get(&m);
  s_level = 0;
  if (m.error) {
    s_tempo.color = kRed;
    snprintf(s_tempo.text, sizeof(s_tempo.text), "KEIN MIKROFON");
    return;
  }
  s_tempo.color = m.beat.locked ? kWhite : kGray;
  if (m.beat.locked) snprintf(s_tempo.text, sizeof(s_tempo.text), "%d BPM", (int)lroundf(m.beat.bpm));
  else snprintf(s_tempo.text, sizeof(s_tempo.text), m.song.silent ? "KEINE MUSIK" : "HOERT ZU...");
  // The louder one of both microphones, -60 to 0 dB.
  const float db = max(m.level_db[0], m.level_db[1]);
  s_level        = (int)(constrain((db + 60) / 60, 0.0f, 1.0f) * kBarW);
  s_level_color  = m.clip_ms && millis() - m.clip_ms < 1500 ? kRed : kGreen;
}

void menu_begin_frame(void) {
  const uint32_t now = millis();
  if (now - eye_gallery_touch_ms() > MENU_TIMEOUT_MS && now - settings_changed_ms() > MENU_TIMEOUT_MS) {
    settings_set_menu(MENU_CLOSED);
  }

  int        rssi;
  const bool peer = eye_sync_peer(&rssi);
  s_alone         = !peer;
  if (peer) s_page = g_eye_side == EYE_SIDE_LEFT ? PAGE_GENERAL : PAGE_MUSIC;

  for (int i = 0; i < kRows; i++) k_rows[i].value(s_value[i], sizeof(s_value[i]));
  if (s_page == PAGE_MUSIC) {
    music_text();
    return;
  }
  wifi_text();
  if (peer) {
    set_status(1, signal_color(rssi), "2. AUGE OK %d dBm", rssi);
  } else {
    set_status(1, kRed, "2. AUGE FEHLT");
  }
  set_status(2, kGray, "%d BILDER/S", (int)(render_perf_eye_fps() + 0.5f));
}

// --- Drawing ----------------------------------------------------------------

static void pill(LineCanvas& c, int y, int w, int h) {
  const int r = h / 2;
  c.disk(kMid - w / 2 + r, y, r, kButton);
  c.disk(kMid + w / 2 - r, y, r, kButton);
  c.rect(kMid - w / 2 + r, y - r, w - 2 * r, 2 * r + 1, kButton);
}

static void draw_music(LineCanvas& c) {
  c.rect(kMid - kMusicW / 2, kMusicY, kMusicW, kMusicH, kButton);
  c.text(kMid, kMusicY + 18, 4, s_tempo.color, s_tempo.text);
  c.rect(kMid - kBarW / 2, kMusicY + 64, kBarW, 16, 0);
  c.rect(kMid - kBarW / 2, kMusicY + 64, s_level, 16, s_level_color);
  c.text(kMid, kMusicY + 102, 2, kWhite, "BPM-ANSICHT >");
}

void menu_render_line(bool column, uint16_t index, uint16_t* out) {
  LineCanvas c = {column, index, out};
  c.clear();

  if (s_alone) {
    pill(c, kTitleY, 180, 32);
    c.text(kMid, kTitleY - 7, 2, kWhite, s_page == PAGE_GENERAL ? "ALLGEMEIN >" : "AUDIO >");
  } else {
    c.text(kMid, kTitleY - 7, 2, kYellow, k_title[s_page]);
  }

  for (int i = 0; i < kRows; i++) {
    if (k_rows[i].page != s_page) continue;
    const int y = k_rows[i].y;
    for (int side = -1; side <= 1; side += 2) {
      const int x = kMid + side * kButtonDx;
      c.disk(x, y, kButtonR, kButton);
      c.rect(x - 13, y - 2, 27, 5, kWhite);
      if (side > 0) c.rect(x - 2, y - 13, 5, 27, kWhite);
    }
    c.text(kMid, y - 24, 2, kGray, k_rows[i].label);
    c.text(kMid, y - 4, 4, kWhite, s_value[i]);
  }

  if (s_page == PAGE_MUSIC) {
    draw_music(c);
  } else {
    for (int i = 0; i < 3; i++) {
      c.text(kMid, kStatusY + i * kStatusGap, 3, s_status[i].color, s_status[i].text);
    }
  }

  pill(c, kSaveY, kSaveW, kSaveH);
  c.text(kMid, kSaveY - 10, 3, kWhite, "SPEICHERN");
}
