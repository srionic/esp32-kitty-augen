#include "render_perf.h"

#include <Arduino.h>
#include <string.h>

#include "perf_remote.h"

static const char* s_eye = nullptr;
static uint32_t    s_start_us;
static uint32_t    s_frames;
static uint32_t    s_last_us, s_slowest_us;
static float       s_eye_fps = 0;

float render_perf_eye_fps(void) { return s_eye_fps; }

#if RENDER_PROFILE
static const char* const k_names[PERF_PHASES] = {
    "other", "touch", "render", "scale", "wait", "queue"};
static uint32_t s_phase_us[PERF_PHASES];
static uint32_t s_lap_us;

void render_perf_lap(RenderPhase phase) {
  const uint32_t now = micros();  // esp_timer_get_time() on the ESP32
  s_phase_us[phase] += now - s_lap_us;
  s_lap_us = now;
}
#endif

void render_perf_frame(const char* eye_name) {
  PERF_LAP(PERF_OTHER);
  const uint32_t now     = micros();
  const uint32_t elapsed = now - s_start_us;

  // At the end of an interval or when the eye changes; not from a few frames only.
  if (s_frames && elapsed >= 1000000u && s_eye && strcmp(s_eye, RENDER_PERF_MENU) != 0 &&
      (s_eye != eye_name || elapsed >= RENDER_PERF_INTERVAL_MS * 1000u)) {
    s_eye_fps = s_frames * 1e6f / elapsed;
  }

  if (s_eye == eye_name) {
    s_frames++;
    if (now - s_last_us > s_slowest_us) s_slowest_us = now - s_last_us;
    s_last_us = now;
    if (elapsed < RENDER_PERF_INTERVAL_MS * 1000u) return;
    char line[200];
    int  n = snprintf(line, sizeof(line), "FPS=%.1f eye=%s slowest=%.1fms", s_frames * 1e6f / elapsed, eye_name,
                      s_slowest_us / 1000.0f);
#if RENDER_PROFILE
    n += snprintf(line + n, sizeof(line) - n, " frame=%.2fms", elapsed / 1000.0f / s_frames);
    for (int i = 0; i < PERF_PHASES; i++) {
      n += snprintf(line + n, sizeof(line) - n, " %s=%.2f", k_names[i], s_phase_us[i] / 1000.0f / s_frames);
    }
#endif
    (void)n;
    Serial.println(line);
    perf_remote_send(line);
  }

  s_eye      = eye_name;
  s_frames   = 0;
  s_start_us = s_last_us = micros();
  s_slowest_us = 0;
#if RENDER_PROFILE
  for (uint32_t& us : s_phase_us) us = 0;
  s_lap_us = s_start_us;
#endif
}
