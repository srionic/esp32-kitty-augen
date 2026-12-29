// Template. Copy to wifi_secrets.h (ignored by git) and fill in your values:
//   cp wifi_secrets.example.h wifi_secrets.h
// A " or \ inside a value needs a \ in front of it.

#pragma once

#define WIFI_SSID         "YOUR_WIFI_NAME"
#define WIFI_PASSWORD     "YOUR_WIFI_PASSWORD"

// Protects the boards: only someone who knows it can flash them over WiFi.
// Any text of your choice without " and \. flash_ota.sh reads it from here.
#define WIFI_OTA_PASSWORD "CHOOSE_ANY_PASSWORD"
