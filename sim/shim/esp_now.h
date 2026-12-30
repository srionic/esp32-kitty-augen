// ESP-NOW over a local datagram socket between the two board processes.
#pragma once
#include <Arduino.h>
#define ESP_NOW_MAX_DATA_LEN 250
typedef struct {
  signed rssi : 8;
} wifi_pkt_rx_ctrl_t;
typedef struct {
  uint8_t*            src_addr;
  uint8_t*            des_addr;
  wifi_pkt_rx_ctrl_t* rx_ctrl;
} esp_now_recv_info_t;
typedef struct {
  uint8_t peer_addr[6];
  uint8_t channel;
  bool    encrypt;
} esp_now_peer_info_t;
typedef void (*esp_now_recv_cb_t)(const esp_now_recv_info_t* info,
                                  const uint8_t* data, int len);
esp_err_t esp_now_init(void);
esp_err_t esp_now_add_peer(const esp_now_peer_info_t* peer);
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb);
esp_err_t esp_now_send(const uint8_t* addr, const uint8_t* data, size_t len);
