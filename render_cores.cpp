#include "render_cores.h"

#include <Arduino.h>
#include <atomic>

#include "config.h"

#if RENDER_DUAL_CORE && defined(ESP_PLATFORM)
#define HELPER_TASK 1
#elif defined(RENDER_TEST_THREAD)  // sim/compare_pixels.sh
#define HELPER_THREAD 1
#include <thread>
#endif

#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

// Finished lines wait here until they are sent. Enough for the time in which the sending
// core waits for the display or WiFi keeps the other one busy.
static constexpr uint32_t kSlots = 16;
static_assert((kSlots & (kSlots - 1)) == 0, "the line numbers may wrap");
static uint16_t s_line[kSlots][EYE_GALLERY_MAX_SCREEN_W];

// Lines are numbered on from frame to frame. That way a core that was interrupted for long
// cannot mistake a line of this frame for one of an earlier frame.
static std::atomic<uint32_t> s_done[kSlots];  // number + 1 of the line in this slot
static std::atomic<uint32_t> s_next{0};       // the first one that nobody renders yet
static std::atomic<uint32_t> s_limit{0};      // lines before this one have a free slot
static uint32_t     s_first = 0, s_end = 0;   // of this frame
static RenderLineFn s_fn    = nullptr;
static bool         s_shared = false;         // only for the sending core

static bool render_one(void) {
  uint32_t n = s_next.load();
  do {
    if ((int32_t)(s_limit.load() - n) <= 0) return false;
  } while (!s_next.compare_exchange_weak(n, n + 1));
  s_fn(n - s_first, s_line[n % kSlots]);
  s_done[n % kSlots].store(n + 1, std::memory_order_release);
  return true;
}

// --- The helper --------------------------------------------------------------

#if HELPER_TASK
static TaskHandle_t      s_task = nullptr;
static std::atomic<bool> s_asleep{false};

static void helper(void*) {
  for (;;) {
    while (render_one()) {}
    s_asleep.store(true);
    // Look again: a line may have come in before s_asleep could be seen.
    if (!render_one()) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    s_asleep.store(false);
  }
}

static void helper_start(void) {
  static bool tried = false;
  if (tried) return;
  tried = true;
  // Below WiFi and everything that belongs to it. Without the task one core does it all.
  if (xTaskCreatePinnedToCore(helper, "render", 4096, nullptr, 2, &s_task, 1 - xPortGetCoreID()) != pdPASS) {
    s_task = nullptr;
    Serial.println("render: no second core");
  }
}

static void helper_wake(void) {
  if (s_task && s_asleep.exchange(false)) xTaskNotifyGive(s_task);
}
#else
#if HELPER_THREAD
static void helper_start(void) {
  static bool started = false;
  if (started) return;
  started = true;
  std::thread([] {
    for (;;) {
      if (!render_one()) std::this_thread::yield();
    }
  }).detach();
}
#else
static void helper_start(void) {}
#endif
static void helper_wake(void) {}
#endif

// --- The sending core --------------------------------------------------------

void render_lines_begin(RenderLineFn fn, uint32_t lines, bool shared) {
  helper_start();
  s_shared = shared;
  s_fn     = fn;
  if (!shared) return;  // the helper sees no new lines
  s_first = s_end;
  s_end   = s_first + lines;
  s_limit.store(s_first + (lines < kSlots ? lines : kSlots));
  helper_wake();
}

const uint16_t* render_lines_take(uint32_t i) {
  if (!s_shared) {
    s_fn(i, s_line[0]);
    return s_line[0];
  }
  const uint32_t n = s_first + i;
  while (s_done[n % kSlots].load(std::memory_order_acquire) != n + 1) render_one();
  return s_line[n % kSlots];
}

void render_lines_release(uint32_t i) {
  if (!s_shared) return;
  const uint32_t n = s_first + i + 1 + kSlots;
  if ((int32_t)(s_end - n) < 0) return;
  s_limit.store(n);
  // Waking up takes time, so not for a single line.
  if ((int32_t)(n - s_next.load()) >= (int32_t)kSlots / 2) helper_wake();
}
