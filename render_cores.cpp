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
// core waits for the display or WiFi keeps the other one busy. Three blocks: each core
// renders one while the third is sent. With less the helper has to wait.
static constexpr uint32_t kSlots = 3 * RENDER_STRIP_LINES;
static constexpr uint32_t kWake  = 8;  // free lines that are worth waking the helper for
static uint16_t s_line[kSlots][EYE_GALLERY_MAX_SCREEN_W];

// Lines are numbered on from frame to frame. That way a core that was interrupted for long
// cannot mistake a line of this frame for one of an earlier frame.
static std::atomic<uint32_t> s_done[kSlots];  // number + 1 of the line in this slot
static std::atomic<uint32_t> s_next{0};       // the first one that nobody renders yet
static std::atomic<uint32_t> s_limit{0};      // lines before this one have a free slot
// This frame. Atomic because the helper may look at them while the next frame starts; what
// it reads then is of no use, but s_next has moved on and it claims nothing.
static std::atomic<uint32_t>     s_first{0}, s_lines{0}, s_block{1};
static std::atomic<RenderLineFn> s_fn{nullptr};

static uint16_t* slot_line(uint32_t i) { return s_line[i % kSlots]; }

// Claims the next block, if there is room for all of it, and renders it.
static bool render_block(int core) {
  uint32_t n = s_next.load(), first, end;
  do {
    const uint32_t limit = s_limit.load();
    if ((int32_t)(limit - n) <= 0) return false;
    first = s_first.load();
    const int lines = s_lines.load(), block = s_block.load();
    end = first + min(lines, render_block_first(n - first, lines, block) + block);
    if ((int32_t)(limit - end) < 0) return false;
  } while (!s_next.compare_exchange_weak(n, end));
  const RenderLineFn fn = s_fn.load();
  for (; n != end; n++) {
    const uint32_t i = n - first;
    fn(i, slot_line(i), core);
    s_done[i % kSlots].store(n + 1, std::memory_order_release);
  }
  return true;
}

// --- The helper --------------------------------------------------------------

#if HELPER_TASK
static TaskHandle_t      s_task = nullptr;
static std::atomic<bool> s_asleep{false};

static void helper(void*) {
  for (;;) {
    while (render_block(1)) {}
    s_asleep.store(true);
    // Look again: a line may have come in before s_asleep could be seen.
    if (!render_block(1)) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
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
      if (!render_block(1)) std::this_thread::yield();
    }
  }).detach();
}
#else
static void helper_start(void) {}
#endif
static void helper_wake(void) {}
#endif

// --- The sending core --------------------------------------------------------

void render_lines_begin(RenderLineFn fn, uint32_t lines, uint32_t block) {
  helper_start();
  const uint32_t first = s_first + s_lines;
  s_fn    = fn;
  s_first = first;
  s_lines = lines;
  s_block = block;
  s_limit.store(first + (lines < kSlots ? lines : kSlots));
  helper_wake();
}

const uint16_t* render_lines_take(uint32_t i) {
  const uint32_t n = s_first + i;
  while (s_done[i % kSlots].load(std::memory_order_acquire) != n + 1) render_block(0);
  return slot_line(i);
}

void render_lines_release(uint32_t i) {
  if (i + 1 + kSlots > s_lines) return;
  const uint32_t n = s_first + i + 1 + kSlots;
  s_limit.store(n);
  // Waking up takes time, so not for a single line or a part of a block.
  if ((int32_t)(n - s_next.load()) >= (int32_t)max(kWake, s_block.load())) helper_wake();
}
