#include "menu.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "eye_sync.h"
#include "line_canvas.h"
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
static const int kButtonDx  = 130;  // - and + left and right of the middle
static const int kButtonR   = 25;
static const int kTapHeight = 28;   // half the height of a row
static const int kStatusY   = 330;
static const int kStatusGap = 24;
static const int kDoneY     = 425;  // middle of the button
static const int kDoneTapY  = 402;  // from here down
static const int kDoneW     = 140;
static const int kDoneH     = 42;

struct Row {
  int         y;  // middle
  const char* label;
  void (*step)(int dir);
};
static const Row k_rows[] = {
    {72, "HELLIGKEIT", settings_step_brightness},
    {128, "WLAN-KANAL", settings_step_channel},
    {184, "WECHSEL", settings_step_auto_change},
    {240, "BEAT-MODUS", settings_step_dance},
    {296, "BEAT-ANZEIGE", settings_step_beat_overlay},
};
static const int kRows = sizeof(k_rows) / sizeof(k_rows[0]);

struct Text {
  char     text[26];
  uint16_t color;
};
static bool     s_visible = false;
static uint32_t s_used_ms;  // last touch
static char     s_value[kRows][12];
static Text     s_status[3];

bool menu_visible(void) { return s_visible; }

void menu_open(void) {
  s_visible = true;
  s_used_ms = millis();
  Serial.println("menu: open");
}

static void menu_close(void) {
  s_visible = false;
  Serial.println("menu: closed");
}

void menu_tap(int16_t x, int16_t y) {
  s_used_ms = millis();
  if (y >= kDoneTapY) {
    menu_close();
    return;
  }
  for (const Row& row : k_rows) {
    if (abs(y - row.y) <= kTapHeight && abs(x - kMid) >= kButtonDx - 50) {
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

void menu_begin_frame(void) {
  if (millis() - s_used_ms > MENU_TIMEOUT_MS) {
    menu_close();
  }

  snprintf(s_value[0], sizeof(s_value[0]), "%u %%", (unsigned)settings().brightness);
  snprintf(s_value[1], sizeof(s_value[1]), "%u", (unsigned)settings().channel);
  const unsigned seconds = settings_auto_change_s();
  if (seconds == 0) {
    snprintf(s_value[2], sizeof(s_value[2]), "AUS");
  } else if (seconds < 60) {
    snprintf(s_value[2], sizeof(s_value[2]), "%u S", seconds);
  } else {
    snprintf(s_value[2], sizeof(s_value[2]), "%u MIN", seconds / 60);
  }

  snprintf(s_value[3], sizeof(s_value[3]), settings().dance == DANCE_DEMO ? "DEMO" : settings().dance ? "AN" : "AUS");
  snprintf(s_value[4], sizeof(s_value[4]), settings().beat_overlay == BEAT_OVERLAY_LEFT ? "LINKS" : settings().beat_overlay ? "RECHTS" : "AUS");

  wifi_text();
  int rssi;
  if (eye_sync_peer(&rssi)) {
    set_status(1, signal_color(rssi), "2. AUGE OK %d dBm", rssi);
  } else {
    set_status(1, kRed, "2. AUGE FEHLT");
  }
  set_status(2, kGray, "%d BILDER/S", (int)(render_perf_eye_fps() + 0.5f));
}

// --- Drawing ----------------------------------------------------------------

void menu_render_line(bool column, uint16_t index, uint16_t* out) {
  LineCanvas c = {column, index, out};
  c.clear();

  for (int i = 0; i < kRows; i++) {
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

  for (int i = 0; i < 3; i++) {
    c.text(kMid, kStatusY + i * kStatusGap, 3, s_status[i].color, s_status[i].text);
  }

  const int r = kDoneH / 2;
  c.disk(kMid - kDoneW / 2 + r, kDoneY, r, kButton);
  c.disk(kMid + kDoneW / 2 - r, kDoneY, r, kButton);
  c.rect(kMid - kDoneW / 2 + r, kDoneY - r, kDoneW - 2 * r, 2 * r + 1, kButton);
  c.text(kMid, kDoneY - 10, 3, kWhite, "FERTIG");
}
