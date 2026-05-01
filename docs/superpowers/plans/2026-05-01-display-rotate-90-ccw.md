# Display + Touch Rotate 90° CCW — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rotate the rendered eye 90° CCW from panel native, and rotate touch input the same amount, gated by a single compile-time flag (see [`../specs/2026-05-01-display-rotate-90-ccw-design.md`](../specs/2026-05-01-display-rotate-90-ccw-design.md)).

**Architecture:** Hardware MADCTL rotation via `Arduino_CO5300`'s `rotation` constructor argument (zero render-time cost) plus a small inline software coord transform in [`eye_gallery.cpp`](../../eye_gallery.cpp) that runs after `tp.getPoint(0)`. A single flag `DISPLAY_ROTATE_CCW90` in [`config.h`](../../config.h) gates both transforms so they cannot drift out of lockstep. The flag at `0` reproduces today's behavior pixel-for-pixel and gesture-for-gesture.

**Tech Stack:** Arduino-ESP32, `arduino-cli compile`, Arduino_GFX (`Arduino_CO5300`), SensorLib (`TouchDrvCST92xx`).

---

## File map

| File | Role |
|------|------|
| [`config.h`](../../config.h) | New `DISPLAY_ROTATE_CCW90` flag (0 or 1). |
| [`display.ino`](../../display.ino) | Pass rotation arg into `Arduino_CO5300` constructor based on the flag. |
| [`eye_gallery.cpp`](../../eye_gallery.cpp) | Inline `rotate_touch_ccw90()` helper; call it on `(p.x, p.y)` once after `tp.getPoint(0)`. |
| [`README.md`](../../README.md) | One bullet under hardware/touch notes: rotation knob exists, default 1. |
| [`docs/superpowers/specs/2026-05-01-display-rotate-90-ccw-design.md`](../specs/2026-05-01-display-rotate-90-ccw-design.md) | After implementation: set status to **implemented** (separate doc commit). |

**Out of scope for this plan:** `display_async.cpp` (rotation passes through `setAddrWindow`, no change needed); the renderer in `eye_functions.cpp`; eye-sync wire protocol (orientation-agnostic).

---

## Branching

Per [`AGENTS.md`](../../AGENTS.md):

```bash
git checkout main
git pull --ff-only
git checkout -b feat/display-rotate-90-ccw
```

Implementation commits live on `feat/display-rotate-90-ccw`. Merge to `main` with `--no-ff` when hardware verification (Task 5) passes.

---

## Verification environment

Each task that compiles must build cleanly with `arduino-cli`. The repo already has `flash_board1.sh` / `flash_board2.sh` for hardware flashing; compile-only verification is:

```bash
arduino-cli compile --fqbn esp32:esp32:esp32s3 \
  /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull
```

Hardware verification (Task 5) requires physical access to at least one board (ideally both) and the ability to look at the panel.

---

### Task 1: Add rotation flag to config.h

**Files:**
- Modify: [`config.h`](../../config.h)

- [ ] **Step 1: Add the flag near the touch defines**

Insert after the `EYE_GALLERY_TOUCH_LOG` define (around line 45), before `#define TRACKING`:

```c
// --- Display rotation -----------------------------------------------------
// Compile-time display rotation. 1 = rotate output 90° CCW relative to
// panel native orientation; 0 = panel native. Drives both the rendered
// image (via CO5300 MADCTL) and the touch coord transform — never set
// these independently.
#define DISPLAY_ROTATE_CCW90 1
```

- [ ] **Step 2: Compile-check (flag default = 1)**

Run:
```bash
arduino-cli compile --fqbn esp32:esp32:esp32s3 \
  /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull
```
Expected: PASS. The flag is defined but not yet read by anything, so compile must still succeed.

- [ ] **Step 3: Commit**

```bash
git add config.h
git commit -m "feat(rotation): add DISPLAY_ROTATE_CCW90 flag"
```

---

### Task 2: Wire rotation into Arduino_CO5300

**Files:**
- Modify: [`display.ino`](../../display.ino) (constructor at lines ~41–45)

- [ ] **Step 1: Replace the literal `0` rotation arg**

In [`display.ino`](../../display.ino), find the existing constructor call:

```c
  s_gfx = new Arduino_CO5300(
      s_bus, PIN_LCD_RESET, 0 /* rotation */,
      PANEL_WIDTH, PANEL_HEIGHT,
      CO5300_COL_OFFSET1, CO5300_ROW_OFFSET1,
      CO5300_COL_OFFSET2, CO5300_ROW_OFFSET2);
```

Replace with:

```c
  // Arduino_GFX rotation: 0=native, 1=90°CW, 2=180°, 3=90°CCW (per library
  // convention; verify on first flash that the chosen value visually matches
  // 90° CCW on this panel — see plan Task 5).
  const uint8_t rotation = DISPLAY_ROTATE_CCW90 ? 3 : 0;
  s_gfx = new Arduino_CO5300(
      s_bus, PIN_LCD_RESET, rotation,
      PANEL_WIDTH, PANEL_HEIGHT,
      CO5300_COL_OFFSET1, CO5300_ROW_OFFSET1,
      CO5300_COL_OFFSET2, CO5300_ROW_OFFSET2);
```

- [ ] **Step 2: Compile-check both flag values**

Run with flag = 1 (current `config.h` default):
```bash
arduino-cli compile --fqbn esp32:esp32:esp32s3 \
  /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull
```
Expected: PASS.

Then temporarily set `DISPLAY_ROTATE_CCW90 0` in `config.h`, recompile:
```bash
arduino-cli compile --fqbn esp32:esp32:esp32s3 \
  /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull
```
Expected: PASS.

Restore `DISPLAY_ROTATE_CCW90 1` before committing.

- [ ] **Step 3: Commit**

```bash
git add display.ino
git commit -m "feat(rotation): pass rotation arg to Arduino_CO5300"
```

---

### Task 3: Touch coord transform in eye_gallery.cpp

**Files:**
- Modify: [`eye_gallery.cpp`](../../eye_gallery.cpp) (file-static helper near top of `#if EYE_GALLERY_HAS_TOUCH` block; call site inside `touch_poll_once()` after `tp.getPoint(0)`).

- [ ] **Step 1: Add the inline rotate helper**

In [`eye_gallery.cpp`](../../eye_gallery.cpp), inside the existing `#if EYE_GALLERY_HAS_TOUCH` block (after the `s_pending_brightness` static and before `static void touch_poll_once(void)`), add:

```c
// Rotate raw panel-native touch coords into image-space coords, so the
// gesture state machine sees coordinates that match the user's view of
// the rotated image. No-op when DISPLAY_ROTATE_CCW90 is 0. Square panel
// (W == H == PANEL_WIDTH).
static inline void rotate_touch_ccw90(int16_t& x, int16_t& y) {
#if DISPLAY_ROTATE_CCW90
  const int16_t rx = x, ry = y;
  x = (PANEL_WIDTH - 1) - ry;
  y = rx;
#else
  (void)x; (void)y;
#endif
}
```

- [ ] **Step 2: Apply the transform after getPoint**

In `touch_poll_once()`, locate:

```c
  const TouchPoint& p = tp.getPoint(0);

  if (s_gesture_state == GestureState::IDLE) {
```

Replace with:

```c
  const TouchPoint& raw = tp.getPoint(0);
  int16_t px = raw.x;
  int16_t py = raw.y;
  rotate_touch_ccw90(px, py);

  if (s_gesture_state == GestureState::IDLE) {
```

Then within `touch_poll_once()`, replace every subsequent `p.x` with `px` and every `p.y` with `py`. Specifically:

- `s_touch_x0 = p.x;` → `s_touch_x0 = px;`
- `s_touch_y0 = p.y;` → `s_touch_y0 = py;`
- `const int16_t dx = p.x - s_touch_x0;` → `const int16_t dx = px - s_touch_x0;`
- `const int16_t dy = p.y - s_touch_y0;` → `const int16_t dy = py - s_touch_y0;`

After this step there must be no remaining `p.x` / `p.y` references inside `touch_poll_once()`.

- [ ] **Step 3: Verify with grep**

Run:
```bash
grep -n "p\.x\|p\.y" /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull/eye_gallery.cpp
```
Expected: no matches inside `touch_poll_once()`. (Other functions are unaffected — but `touch_poll_once` is currently the only consumer, so the expected output is empty.)

- [ ] **Step 4: Compile-check both flag values**

With `DISPLAY_ROTATE_CCW90 1`:
```bash
arduino-cli compile --fqbn esp32:esp32:esp32s3 \
  /Users/fabi/dev/ESP32-uncanny-eyes-halloween-skull
```
Expected: PASS.

Toggle to `0`, recompile, expected PASS, then restore to `1`.

- [ ] **Step 5: Commit**

```bash
git add eye_gallery.cpp
git commit -m "feat(rotation): rotate touch coords 90° CCW into image-space"
```

---

### Task 4: README note

**Files:**
- Modify: [`README.md`](../../README.md)

- [ ] **Step 1: Add a short note**

Add a one-liner under whatever section currently mentions touch / display orientation. If no obvious section exists, add a "Display orientation" subsection near the top of the configuration notes:

```markdown
### Display orientation

`config.h:DISPLAY_ROTATE_CCW90` (default `1`) rotates the rendered eye and
touch input 90° CCW from the panel's native orientation, for skull
mounting where the panel sits sideways. Set to `0` for native orientation.
Both boards must use the same value.
```

- [ ] **Step 2: Commit**

```bash
git add README.md
git commit -m "docs(rotation): note DISPLAY_ROTATE_CCW90 in README"
```

---

### Task 5: Hardware verification

This task is **not executable by an automated agent** — it requires physical access to the boards and a human to look at the panel. An agent must stop here and surface results to the user before continuing.

**Files:** none (verification only; possible follow-up edit to [`display.ino`](../../display.ino) if offset stripe appears).

- [ ] **Step 1: Regression baseline**

Set `DISPLAY_ROTATE_CCW90 0` in [`config.h`](../../config.h), flash one board:
```bash
./flash_board1.sh
```
Confirm:
- Eye renders in today's pre-change orientation.
- Horizontal swipe → next / prev style.
- Vertical swipe → brightness up / down.
- FPS log line in the same ballpark as pre-change builds (compare against `git stash` of the change, or against the prior `main` commit, if you want a precise number).

If anything diverges from the regression baseline, **stop** and investigate before proceeding — this means the flag's "off" path is doing something it shouldn't.

- [ ] **Step 2: Rotated build, single board**

Restore `DISPLAY_ROTATE_CCW90 1`, flash:
```bash
./flash_board1.sh
```
Confirm:
- Eye renders with eyelid "up" pointing to the **left** physical edge of the panel.
  - If "up" instead points to the **right** edge, the Arduino_GFX rotation
    convention is inverted on this panel: edit [`display.ino`](../../display.ino)
    and change the rotation expression from `... ? 3 : 0` to `... ? 1 : 0`,
    re-flash, and re-verify.
- **No** 6px garbage stripe on any edge of the rotated image.
  - If a stripe appears, edit [`display.ino`](../../display.ino) and set
    `CO5300_ROW_OFFSET2 = 6` (most likely candidate for 90° CCW; if the
    stripe is on a perpendicular edge, try `CO5300_COL_OFFSET2 = 6` instead).
    Re-flash and re-verify until the stripe is masked.
- User-perceived horizontal swipe (along what was the panel's vertical axis) cycles styles next/prev.
- User-perceived vertical swipe (along what was the panel's horizontal axis) brightens / dims.
- FPS log line in the same ballpark as the regression-baseline build.

- [ ] **Step 3: Both boards rotated**

Flash second board:
```bash
./flash_board2.sh
```
Confirm:
- Both eyes rotate consistently (skull mounting matches what you see).
- Style sync (`eye_sync_broadcast_index`) and brightness sync still work across the pair.

- [ ] **Step 4: Commit any offset adjustments**

If Step 2 required edits to [`display.ino`](../../display.ino) (rotation arg flipped to `1`, or `OFFSET2` set):

```bash
git add display.ino
git commit -m "fix(rotation): adjust panel offset/MADCTL value for 90° CCW"
```

If no edits were needed, no commit here.

---

### Task 6: Mark spec implemented

**Files:**
- Modify: [`docs/superpowers/specs/2026-05-01-display-rotate-90-ccw-design.md`](../specs/2026-05-01-display-rotate-90-ccw-design.md) (header line)

- [ ] **Step 1: Update spec status**

Change:
```markdown
**Status:** designed (not yet implemented)
```
to:
```markdown
**Status:** implemented (`feat/display-rotate-90-ccw`, 2026-05-01)
```

- [ ] **Step 2: Commit**

```bash
git add docs/superpowers/specs/2026-05-01-display-rotate-90-ccw-design.md
git commit -m "docs(rotation): mark spec implemented"
```

---

### Task 7: Merge to main

**Files:** none.

- [ ] **Step 1: Container merge per AGENTS.md**

```bash
git checkout main
git merge --no-ff feat/display-rotate-90-ccw
git branch -d feat/display-rotate-90-ccw
```

- [ ] **Step 2: Confirm**

```bash
git log --oneline -10
```
Expected: a single merge commit on `main` containing all the rotation work.

---

## Self-review checklist (the engineer should run before finishing)

- All `arduino-cli compile` invocations passed for both `DISPLAY_ROTATE_CCW90 = 0` and `= 1`.
- `grep -n "p\.x\|p\.y" eye_gallery.cpp` shows no remaining stale references inside `touch_poll_once()`.
- Hardware Task 5 was executed by a human; results recorded in commit messages or PR description.
- Spec status header was bumped to "implemented" with date and branch name.
