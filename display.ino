// display.ino -- Arduino_GFX wrapper for the Waveshare ESP32-S3-Touch-AMOLED-1.75
// (CO5300, QSPI, 466x466). All Arduino_GFX knowledge lives in this file.
//
// Pin values and constructor args come straight from Waveshare's official
// pin_config.h / 01_Hello_world.ino. See docs/hardware-notes.md for sources.

#include <Arduino_GFX_Library.h>
#include <Wire.h>

#include "display_async.h"

// Pin map -- authoritative copy of Waveshare's pin_config.h.
#define PIN_QSPI_CS    12
#define PIN_QSPI_SCLK  38
#define PIN_QSPI_D0    4
#define PIN_QSPI_D1    5
#define PIN_QSPI_D2    6
#define PIN_QSPI_D3    7
#define PIN_LCD_RESET  39
#define PIN_I2C_SDA    15
#define PIN_I2C_SCL    14

// col_offset1=6 is required on this panel; omitting it leaves a 6px
// horizontal garbage strip on the left edge.
#define CO5300_COL_OFFSET1 6
#define CO5300_ROW_OFFSET1 0
#define CO5300_COL_OFFSET2 0
#define CO5300_ROW_OFFSET2 0

static Arduino_DataBus *s_bus = nullptr;
static Arduino_CO5300  *s_gfx = nullptr;

void display_begin() {
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  s_bus = new Arduino_ESP32QSPI(
      PIN_QSPI_CS, PIN_QSPI_SCLK,
      PIN_QSPI_D0, PIN_QSPI_D1, PIN_QSPI_D2, PIN_QSPI_D3,
      /*is_shared_interface=*/true);

  // CO5300 cannot rotate (Arduino_CO5300.cpp:43 "CO5300 does not support
  // rotation"; only X/Y axis flips are wired in MADCTL — no row/column swap
  // bit). 90° rotation is done in software in eye_functions.cpp under
  // #if DISPLAY_ROTATE_CCW90. We always pass rotation=0 here.
  s_gfx = new Arduino_CO5300(
      s_bus, PIN_LCD_RESET, 0 /* rotation */,
      PANEL_WIDTH, PANEL_HEIGHT,
      CO5300_COL_OFFSET1, CO5300_ROW_OFFSET1,
      CO5300_COL_OFFSET2, CO5300_ROW_OFFSET2);

  if (!s_gfx->begin()) {
    Serial.println("display_begin: gfx->begin() FAILED");
    while (true) { delay(1000); }
  }

  display_async_init();
}

void display_setBrightness(uint8_t value) {
  if (s_gfx) s_gfx->setBrightness(value);
}

void display_fillScreen(uint16_t color) {
  if (s_gfx) s_gfx->fillScreen(color);
}

void display_setAddrWindow(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (s_gfx) s_gfx->setAddrWindow(x, y, w, h);
}

void display_progress(int percent) {
  if (!s_gfx) return;
  // The panel needs even coordinates and sizes.
  const int16_t length = constrain(percent, 0, 100) * 3 / 2 * 2;
  const int16_t start  = (PANEL_WIDTH - 300) / 2 & ~1;
  const int16_t across = PANEL_WIDTH / 2 - 9;
#if DISPLAY_ROTATE_CCW90
  s_gfx->fillRect(across, PANEL_HEIGHT - start - length, 20, length, 0xFFFF);
#else
  s_gfx->fillRect(start, across, length, 20, 0xFFFF);
#endif
}
