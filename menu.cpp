#include "menu.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "eye_sync.h"
#include "font5x7.h"
#include "render_perf.h"
#include "settings.h"
#include "wifi_ota.h"

#define RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))
static const uint16_t kWhite  = RGB(255, 255, 255);
static const uint16_t kGray   = RGB(150, 150, 160);
static const uint16_t kButton = RGB(56, 56, 66);
static const uint16_t kGreen  = RGB(90, 220, 110);
static const uint16_t kYellow = RGB(250, 200, 70);
static const uint16_t kRed    = RGB(255, 95, 85);

// The panel is round: everything has to stay inside the circle.
static const int kMid       = PANEL_WIDTH / 2;
static const int kButtonDx  = 130;  // - and + left and right of the middle
static const int kButtonR   = 33;
static const int kTapHeight = 42;   // half the height of a row
static const int kStatusY   = 306;
static const int kStatusGap = 28;
static const int kDoneY     = 416;  // middle of the button
static const int kDoneTapY  = 388;  // from here down
static const int kDoneW     = 140;
static const int kDoneH     = 42;

struct Row {
  int         y;  // middle
  const char* label;
  void (*step)(int dir);
};
static const Row k_rows[] = {
    {88, "HELLIGKEIT", settings_step_brightness},
    {173, "WLAN-KANAL", settings_step_channel},
    {258, "WECHSEL", settings_step_auto_change},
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
    if (abs(y - row.y) <= kTapHeight && abs(x - kMid) >= kButtonDx - kButtonR - 20) {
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

  wifi_text();
  int rssi;
  if (eye_sync_peer(&rssi)) {
    set_status(1, signal_color(rssi), "2. AUGE OK %d dBm", rssi);
  } else {
    set_status(1, kRed, "2. AUGE FEHLT");
  }
  set_status(2, kGray, "%d BILDER/S", (int)(render_perf_eye_fps() + 0.5f));
}

// --- Drawing: every shape fills its part of the current line ------------------

static bool      s_column;
static int       s_index;
static uint16_t* s_out;

static void rect(int x, int y, int w, int h, uint16_t color) {
  const int across = s_column ? x : y, thick = s_column ? w : h;
  if (s_index < across || s_index >= across + thick) return;
  const int from = s_column ? y : x, to = from + (s_column ? h : w);
  for (int i = max(from, 0); i < min(to, PANEL_WIDTH); i++) s_out[i] = color;
}

static void disk(int cx, int cy, int r, uint16_t color) {
  const int d = s_index - (s_column ? cx : cy);
  if (abs(d) > r) return;
  const int half = (int)sqrtf((float)(r * r - d * d));
  if (s_column) rect(s_index, cy - half, 1, 2 * half + 1, color);
  else rect(cx - half, s_index, 2 * half + 1, 1, color);
}

// Centered at x; y is the upper edge. A font pixel is scale panel pixels wide.
static void text(int x, int y, int scale, uint16_t color, const char* s) {
  int left = x - ((int)strlen(s) * 6 - 1) * scale / 2;
  for (; *s; s++, left += 6 * scale) {
    if (*s < ' ' || *s > '~') continue;
    if (s_column ? (s_index < left || s_index >= left + 5 * scale)
                 : (s_index < y || s_index >= y + 7 * scale)) {
      continue;
    }
    const uint8_t* glyph = kFont5x7[*s - ' '];
    for (int c = 0; c < 5; c++) {
      for (int r = 0; r < 7; r++) {
        if (glyph[c] >> r & 1) rect(left + c * scale, y + r * scale, scale, scale, color);
      }
    }
  }
}

void menu_render_line(bool column, uint16_t index, uint16_t* out) {
  s_column = column;
  s_index  = index;
  s_out    = out;
  memset(out, 0, PANEL_WIDTH * sizeof(uint16_t));

  for (int i = 0; i < kRows; i++) {
    const int y = k_rows[i].y;
    for (int side = -1; side <= 1; side += 2) {
      const int x = kMid + side * kButtonDx;
      disk(x, y, kButtonR, kButton);
      rect(x - 13, y - 2, 27, 5, kWhite);
      if (side > 0) rect(x - 2, y - 13, 5, 27, kWhite);
    }
    text(kMid, y - 30, 3, kGray, k_rows[i].label);
    text(kMid, y + 1, 4, kWhite, s_value[i]);
  }

  for (int i = 0; i < 3; i++) {
    text(kMid, kStatusY + i * kStatusGap, 3, s_status[i].color, s_status[i].text);
  }

  const int r = kDoneH / 2;
  disk(kMid - kDoneW / 2 + r, kDoneY, r, kButton);
  disk(kMid + kDoneW / 2 - r, kDoneY, r, kButton);
  rect(kMid - kDoneW / 2 + r, kDoneY - r, kDoneW - 2 * r, 2 * r + 1, kButton);
  text(kMid, kDoneY - 10, 3, kWhite, "FERTIG");
}
