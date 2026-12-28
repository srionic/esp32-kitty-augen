#pragma once
#include <esp_wifi.h>
typedef enum { WIFI_OFF, WIFI_STA } wifi_mode_t;
struct SimWiFi {
  bool mode(wifi_mode_t) { return true; }
};
extern SimWiFi WiFi;
