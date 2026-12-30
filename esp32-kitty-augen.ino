// Uncanny Eyes -- Waveshare ESP32-S3-Touch-AMOLED-1.75 port (v2b async QSPI).
//
// Renders one eye (runtime side from STA MAC; see config.h EYE_SIDE_MAC_*).
// AMOLED, NN-stretched from the 240-baked asset via a row expander. Pixel
// stream uses display_async (second SPI device + DMA). See
// docs/superpowers/specs/2026-04-19-v2b-async-qspi-design.md.

#include "config.h"
#include "eyes.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "eye_sync.h"
#include "settings.h"
#include "wifi_ota.h"

// One rendered source line, enlarged into the DMA buffers by the renderer.
uint16_t line_src[EYE_GALLERY_MAX_SCREEN_W];

EyeState eye;

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("uncanny-eyes: boot");

  eye_side_init();
  settings_init();
  initEyes();

  Serial.println("uncanny-eyes: display_begin()");
  display_begin();
  display_fillScreen(0x0000);
  display_setBrightness((uint8_t)(settings().brightness * 255 / 100));

  eye_gallery_touch_begin();

  eye_sync_init();
  wifi_ota_init();

  Serial.println("uncanny-eyes: running");
}

void loop() {
  eye_gallery_poll();
  eye_sync_tick();
  updateEye();
}
