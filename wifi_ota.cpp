#include "wifi_ota.h"

#include <Arduino.h>

#include "config.h"

#if WIFI_OTA_ENABLE && __has_include("wifi_secrets.h")

#include <ArduinoOTA.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_wifi.h>
#include <string.h>

#include "display_sketch.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "menu.h"
#include "music.h"
#include "perf_remote.h"
#include "wifi_secrets.h"

// Listening time of one search. The router announces itself about every 102 ms.
#define SCAN_MS             250
#define SCAN_INTERVAL_MS    60000
// While the menu is open: all channels, asking for the network instead of listening.
#define MENU_SCAN_MS          120
#define MENU_SCAN_INTERVAL_MS 5000
#define CONNECT_TIMEOUT_MS  20000
#define POLL_INTERVAL_MS    50
// New firmware that is not reachable over WiFi after this time is replaced by the old.
#define CONFIRM_TIMEOUT_MS  120000

enum class State { OFF, WAITING, SCANNING, CONNECTING, READY };

static State    s_state = State::OFF;
static uint32_t s_state_ms;             // start of the state
static bool     s_scanned     = false;  // the first search starts at once
static bool     s_unconfirmed = false;  // first start of firmware that came over WiFi
static int      s_shown_percent;
static WifiStatus s_status = {WifiNet::SEARCHING, 0, 0};  // result of the last search

// Keeps the Arduino core from confirming new firmware before setup() has even run.
// If it crashes or is switched off before confirm(), the bootloader starts the old one.
extern "C" bool verifyRollbackLater(void) { return true; }

static void enter(State state) {
  s_state    = state;
  s_state_ms = millis();
}

static void confirm(void) {
  if (s_unconfirmed) {
    s_unconfirmed = false;
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("wifi_ota: new firmware confirmed");
  }
}

static void leave_network(void) {
  WiFi.disconnect();
  esp_wifi_set_channel(eye_sync_channel(), WIFI_SECOND_CHAN_NONE);
  enter(State::WAITING);
}

static void connect_if_found(int16_t count) {
  // The strongest one, but one on our channel before all others.
  const auto usable = [](int16_t i) { return WiFi.channel(i) == eye_sync_channel(); };
  int16_t    best   = -1;
  for (int16_t i = 0; i < count; i++) {
    if (best < 0 || (usable(i) == usable(best) ? WiFi.RSSI(i) > WiFi.RSSI(best) : usable(i))) {
      best = i;
    }
  }
  if (best < 0) {
    s_status = {WifiNet::NOT_FOUND, 0, 0};
  } else {
    s_status = {usable(best) ? WifiNet::CONNECTING : WifiNet::ELSEWHERE, (int)WiFi.RSSI(best),
                (uint8_t)WiFi.channel(best)};
  }
  if (s_status.net != WifiNet::CONNECTING) {
    WiFi.scanDelete();
    enter(State::WAITING);
    return;
  }
  uint8_t bssid[6];
  memcpy(bssid, WiFi.BSSID(best), sizeof(bssid));
  WiFi.scanDelete();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD, eye_sync_channel(), bssid);
  enter(State::CONNECTING);
}

void wifi_ota_init(void) {
  esp_ota_img_states_t image;
  s_unconfirmed = esp_ota_get_state_partition(esp_ota_get_running_partition(), &image) == ESP_OK &&
                  image == ESP_OTA_IMG_PENDING_VERIFY;

  if (strcmp(WIFI_PASSWORD, "YOUR_WIFI_PASSWORD") == 0) {
    Serial.println("wifi_ota: off, no password in wifi_secrets.h");
    confirm();
    return;
  }

  // The core would search for a lost network on all channels.
  WiFi.setAutoReconnect(false);

  ArduinoOTA.setHostname(g_eye_side == EYE_SIDE_LEFT ? "kitty-left" : "kitty-right");
  ArduinoOTA.setPassword(WIFI_OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    Serial.println("wifi_ota: update started");
    music_pause(true);  // before the connection: internal RAM is short
    s_shown_percent = 0;
    display_fillScreen(0x0000);
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    const int percent = (int)(done / (total / 100 + 1));
    if (percent >= s_shown_percent + 2) {
      s_shown_percent = percent;
      display_progress(percent);
    }
  });
  ArduinoOTA.onEnd([]() { Serial.println("wifi_ota: update complete, restarting"); });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("wifi_ota: update failed, error %d\n", (int)error);
    music_pause(false);
  });
  enter(State::WAITING);
}

void wifi_ota_poll(void) {
  static uint32_t last_ms = 0;
  const uint32_t  now     = millis();
  if (s_state == State::OFF || now - last_ms < POLL_INTERVAL_MS) {
    return;
  }
  last_ms = now;

  if (s_unconfirmed && now > CONFIRM_TIMEOUT_MS) {
    Serial.println("wifi_ota: new firmware has no WiFi, back to the old one");
    s_unconfirmed = false;
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }

  switch (s_state) {
    case State::OFF:
      break;

    case State::WAITING: {
      const bool menu = menu_shows_wifi();
      if (eye_sync_settings_pending() ||
          (s_scanned && now - s_state_ms < (menu ? MENU_SCAN_INTERVAL_MS : SCAN_INTERVAL_MS))) {
        break;
      }
      s_scanned = true;
      WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/false, /*passive=*/!menu,
                        menu ? MENU_SCAN_MS : SCAN_MS, menu ? 0 : eye_sync_channel(), WIFI_SSID);
      enter(State::SCANNING);
      break;
    }

    case State::SCANNING: {
      const int16_t count = WiFi.scanComplete();
      if (count != WIFI_SCAN_RUNNING) {
        connect_if_found(count);
      }
      break;
    }

    case State::CONNECTING:
      if (WiFi.status() == WL_CONNECTED) {
        ArduinoOTA.begin();
        Serial.printf("wifi_ota: ready, %s.local %s\n", ArduinoOTA.getHostname().c_str(),
                      WiFi.localIP().toString().c_str());
        confirm();
        enter(State::READY);
      } else if (now - s_state_ms >= CONNECT_TIMEOUT_MS) {
        Serial.println("wifi_ota: network found but no connection, wrong password?");
        s_status.net = WifiNet::FAILED;
        leave_network();
      }
      break;

    case State::READY:
      if (WiFi.status() != WL_CONNECTED) {
        Serial.println("wifi_ota: network lost");
        s_status.net = WifiNet::SEARCHING;
        ArduinoOTA.end();
        leave_network();
      } else {
        ArduinoOTA.handle();
        perf_remote_poll();
      }
      break;
  }
}

bool wifi_ota_scanning(void) { return s_state == State::SCANNING; }

void wifi_ota_leave(void) {
  if (s_state == State::READY) {
    ArduinoOTA.end();
  }
  if (s_state == State::READY || s_state == State::CONNECTING) {
    leave_network();
  }
  s_status  = {WifiNet::SEARCHING, 0, 0};
  s_scanned = false;
}

WifiStatus wifi_ota_status(void) {
  if (s_state == State::OFF) {
    return {WifiNet::OFF, 0, 0};
  }
  if (s_state == State::READY) {
    return {WifiNet::CONNECTED, (int)WiFi.RSSI(), (uint8_t)WiFi.channel()};
  }
  return s_status;
}

#else  // No WiFi updates.

void wifi_ota_init(void) {}
void wifi_ota_poll(void) {}
bool wifi_ota_scanning(void) { return false; }
void wifi_ota_leave(void) {}
WifiStatus wifi_ota_status(void) { return {WifiNet::OFF, 0, 0}; }

#endif
