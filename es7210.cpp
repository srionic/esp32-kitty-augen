// es7210.cpp -- see es7210.h.
//
// The register sequence is the one of Espressif's esp_codec_dev (es7210.c, Apache 2.0),
// which Waveshare's spectrum analyzer example for this board uses, reduced to
// microphones 1 and 2, slave mode, 16 bit I2S and MCLK = 256 x 16 kHz.

#include "es7210.h"

#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s_std.h>

#include "beat_detector.h"

#define PIN_I2S_MCLK GPIO_NUM_42
#define PIN_I2S_BCLK GPIO_NUM_9
#define PIN_I2S_WS   GPIO_NUM_45
#define PIN_I2S_DIN  GPIO_NUM_10

static i2s_chan_handle_t s_rx;
static volatile uint32_t s_overruns;

bool es7210_write_reg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(ES7210_ADDRESS);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

int es7210_read_reg(uint8_t reg) {
  Wire.beginTransmission(ES7210_ADDRESS);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return -1;
  if (Wire.requestFrom((uint8_t)ES7210_ADDRESS, (size_t)1) != 1) return -1;
  return Wire.read();
}

static uint8_t gain_code(float db) {
  if (db >= 37.5f) return 14;
  if (db >= 36.0f) return 13;
  if (db >= 34.5f) return 12;
  if (db >= 33.0f) return 11;
  return db <= 0 ? 0 : (uint8_t)(db / 3 + 0.5f);
}

float es7210_set_gain(float db) {
  const uint8_t code = gain_code(db);
  es7210_write_reg(0x43, 0x10 | code);
  es7210_write_reg(0x44, 0x10 | code);
  return code <= 11 ? code * 3.0f : 34.5f + (code - 12) * 1.5f;
}

uint32_t es7210_overruns() { return s_overruns; }

static bool IRAM_ATTR on_overrun(i2s_chan_handle_t, i2s_event_data_t *, void *) {
  s_overruns = s_overruns + 1;
  return false;
}

static const char *begin_i2s() {
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.dma_desc_num = 8;                  // 64 ms in reserve, 4 KB of internal RAM
  chan.dma_frame_num = BEAT_HOP;          // one hop per block keeps the delay at 8 ms
  if (i2s_new_channel(&chan, nullptr, &s_rx) != ESP_OK) {
    s_rx = nullptr;
    return "i2s_new_channel failed";
  }

  i2s_std_config_t cfg = {};
  cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BEAT_SAMPLE_RATE);     // MCLK = 256 x
  cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  cfg.gpio_cfg.mclk = PIN_I2S_MCLK;
  cfg.gpio_cfg.bclk = PIN_I2S_BCLK;
  cfg.gpio_cfg.ws = PIN_I2S_WS;
  cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
  cfg.gpio_cfg.din = PIN_I2S_DIN;
  if (i2s_channel_init_std_mode(s_rx, &cfg) != ESP_OK) return "i2s_channel_init_std_mode failed";

  i2s_event_callbacks_t callbacks = {};
  callbacks.on_recv_q_ovf = on_overrun;
  i2s_channel_register_event_callback(s_rx, &callbacks, nullptr);
  if (i2s_channel_enable(s_rx) != ESP_OK) return "i2s_channel_enable failed";
  return nullptr;
}

const char *es7210_begin(float gain_db) {
  const int id1 = es7210_read_reg(0x3D), id0 = es7210_read_reg(0x3E);
  if (id1 < 0) return "ES7210 does not answer on I2C 0x40";
  if (id1 != 0x72 || id0 != 0x10) return "wrong chip on I2C 0x40";

  const char *error = begin_i2s();        // the converter needs its clock first
  if (error) return error;

  static const uint8_t SETUP[][2] = {
      {0x00, 0xFF}, {0x00, 0x41},         // reset
      {0x01, 0x34},                       // clocks on for converters 1 and 2 only
      {0x09, 0x30}, {0x0A, 0x30},         // start-up times
      {0x23, 0x2A}, {0x22, 0x0A},         // digital high-pass against DC
      {0x20, 0x0A}, {0x21, 0x2A},
      {0x08, 0x10},                       // slave, single speed
      {0x40, 0x43},                       // analog part on, 3.3 V
      {0x41, 0x70}, {0x42, 0x70},         // microphone supply 2.87 V
      {0x07, 0x20}, {0x02, 0xC1},         // oversampling and clock for MCLK = 256 fs
      {0x11, 0x60}, {0x12, 0x00},         // 16 bit I2S, microphones 1 and 2 on SDOUT1
      {0x06, 0x00},
      {0x47, 0x08}, {0x48, 0x08}, {0x49, 0x08}, {0x4A, 0x08},
      {0x45, 0x00}, {0x46, 0x00},         // inputs 3 and 4 off
      {0x4C, 0xFF}, {0x4B, 0x00},
  };
  for (const auto &r : SETUP) {
    if (!es7210_write_reg(r[0], r[1])) return "ES7210 stopped answering";
  }
  es7210_set_gain(gain_db);
  if (!es7210_write_reg(0x00, 0x71) || !es7210_write_reg(0x00, 0x41)) return "ES7210 did not start";
  return nullptr;
}

void es7210_end() {
  if (!s_rx) return;
  i2s_channel_disable(s_rx);
  i2s_del_channel(s_rx);
  s_rx = nullptr;
}

bool es7210_read(int16_t (*frames)[2], size_t count) {
  size_t got = 0;
  const size_t want = count * sizeof(frames[0]);
  return i2s_channel_read(s_rx, frames, want, &got, 200) == ESP_OK && got == want;
}
