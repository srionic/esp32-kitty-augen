// perf_remote.cpp -- see perf_remote.h.
//
// One UDP packet per command, answered with "ok ..." or "unknown ...":
//   eye NAME     show this eye, on both displays
//   demo on|off  beat, break and drop without music
#include "perf_remote.h"

#if WIFI_OTA_ENABLE && defined(ARDUINO_ARCH_ESP32)

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <string.h>

#include "eye_gallery.h"
#include "eye_sync.h"
#include "settings.h"

static constexpr uint16_t kPort     = 4210;
static constexpr uint32_t kListenMs = 120000;  // after the latest command

// A plain socket: WiFiUDP takes 1.5 KB for every look whether something came, and internal RAM is short.
static int         s_socket = -1;
static sockaddr_in s_client;
static uint32_t    s_asked_ms;
static bool        s_asked = false;

void perf_remote_send(const char* line) {
  if (!s_asked || WiFi.status() != WL_CONNECTED) return;
  if (millis() - s_asked_ms > kListenMs) {
    s_asked = false;
    return;
  }
  // Signals in dBm: of the router, and of the other board on the direct radio link (0 = not heard).
  int        peer  = 0;
  const bool heard = eye_sync_peer(&peer);
  char       text[256];
  const int  n = snprintf(text, sizeof(text), "%s wifi=%d peer=%d ram=%u ram_low=%u", line, (int)WiFi.RSSI(),
                         heard ? peer : 0,
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
  sendto(s_socket, text, min(n, (int)sizeof(text) - 1), MSG_DONTWAIT, (const sockaddr*)&s_client, sizeof(s_client));
}

static bool run(const char* command) {
  if (!strncmp(command, "eye ", 4)) {
    for (unsigned i = 0; i < EYE_GALLERY_NUM; i++) {
      if (strcmp(command + 4, eye_gallery[i].name)) continue;
      eye_gallery_apply_remote_index((uint8_t)i);
      eye_sync_broadcast_index((uint8_t)i);
      return true;
    }
    return false;
  }
  const bool on = !strcmp(command, "demo on");
  if (!on && strcmp(command, "demo off")) return false;
  if ((settings().dance == DANCE_DEMO) != on) settings_toggle_demo();
  return true;
}

static void open_socket(void) {
  s_socket = socket(AF_INET, SOCK_DGRAM, 0);
  if (s_socket < 0) return;
  sockaddr_in here     = {};
  here.sin_family      = AF_INET;
  here.sin_port        = htons(kPort);
  here.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s_socket, (const sockaddr*)&here, sizeof(here)) < 0) {
    close(s_socket);
    s_socket = -1;
  }
}

void perf_remote_poll(void) {
  if (s_socket < 0) open_socket();
  if (s_socket < 0) return;
  char        command[48];
  sockaddr_in from;
  socklen_t   size = sizeof(from);
  const int   n    = recvfrom(s_socket, command, sizeof(command) - 1, MSG_DONTWAIT, (sockaddr*)&from, &size);
  if (n <= 0) return;
  command[n] = 0;
  s_client   = from;
  s_asked    = true;
  s_asked_ms = millis();
  char answer[64];
  snprintf(answer, sizeof(answer), "%s %s", run(command) ? "ok" : "unknown", command);
  perf_remote_send(answer);
}

#endif
