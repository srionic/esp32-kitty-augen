#pragma once
#include <Arduino.h>
typedef enum { WIFI_IF_STA } wifi_interface_t;
typedef enum { WIFI_SECOND_CHAN_NONE } wifi_second_chan_t;
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second);
esp_err_t esp_wifi_set_country_code(const char* country, bool ieee80211d_enabled);
esp_err_t esp_wifi_get_mac(wifi_interface_t ifx, uint8_t mac[6]);
