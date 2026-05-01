# Display + Touch — Rotate 90° CCW (Compile-Time)

**Status:** in-progress (`feat/display-rotate-90-ccw`, pivoted to Approach B 2026-05-01)
**Date:** 2026-05-01

> **2026-05-01 update:** Approach A (hardware MADCTL rotation) was tried first
> and **failed**. The CO5300 panel does not implement the MADCTL row/column
> exchange (MV) bit; the Arduino_GFX `Arduino_CO5300` driver source explicitly
> states "CO5300 does not support rotation" (`Arduino_CO5300.cpp:43`) and only
> wires X-flip and Y-flip into its rotation table. Setting `rotation = 3`
> produced a Y-axis flip plus an offset switch (the 6px native-orientation
> garbage strip became visible on the panel's top edge), but no actual 90°
> rotation. We pivoted to **Approach B (software rotation in the renderer)**
> on the same branch. The config flag, touch transform, and `static_assert`s
> from Approach A all remain valid; only the display side changed.

## Summary

Rotate the rendered eye image **90° counter-clockwise** relative to the panel's
native orientation, and rotate touch input the same amount so that gestures on
the rotated image still behave intuitively. Both transforms are gated by a
single compile-time flag so they cannot drift apart.

The rotation is fixed at build time. Both boards run the same firmware image
and rotate the same way (driven by physical mounting in the skull).

## Goals and Non-Goals

**Goals**

- Rendered output rotated **90° CCW** from panel native (eyelid "up" appears
  on the **left** physical edge of the panel).
- Touch coordinates transform consistently so that gesture semantics (horizontal
  swipe → next/prev style; vertical swipe → brightness) match the user's view
  of the rotated image.
- Single source of truth for the rotation state (one `#define` in `config.h`).
- Setting the flag to `0` reproduces today's behavior pixel-for-pixel and gesture
  -for-gesture (no-rotation regression baseline).
- Zero render-time CPU/DMA overhead added by the rotation itself.

**Non-Goals**

- 180° / 270° / arbitrary rotation. Only `0` (native) and `1` (90° CCW) are
  supported. If we ever need more values, switch the boolean to an enum then.
- Runtime rotation switching (no swipe / serial command / NVS-stored rotation).
- Per-board rotation (left and right rotate identically — see "Goals" above).
- Rotating the serial-diagnostic touch logs. They print raw sensor coordinates;
  that's the right level for debugging the touch driver itself.
- Changing the eye-sync wire protocol. Gallery index and brightness are
  orientation-agnostic, so no protocol bump is needed.

## Approach

**Software rotation in the renderer** for the display side; small software
coordinate transform for the touch side. Originally we planned to use the
CO5300's MADCTL rotation, but that path is structurally impossible on this
panel — see the 2026-05-01 update at the top of this spec for the finding
and pivot.

The renderer in [`eye_functions.cpp`](../../../eye_functions.cpp) gains a
column-major code path under `#if DISPLAY_ROTATE_CCW90`. It reads the eye's
source asset one column at a time (right-to-left), expands each column
vertically with the existing Bresenham scaler, and emits each expanded
column as a panel row through the existing `emitRow` / `display_async`
streamer. The chip still receives a normal row-major pixel stream into a
`setAddrWindow(0, 0, 466, 466)` window — it has no idea the image is
rotated. Pixel formula is identical to the row-major path, just with the
inner/outer loops swapped.

Trade-off: PROGMEM access for the rotated path is *strided* into row-major
eye assets (sclera, lid, polar, iris) — the SPI-flash cache hit rate drops
versus the row-major path. The renderer is mostly compute-bound on this
target so the FPS impact is uncertain; **it has to be measured on
hardware.** If the impact is unacceptable we have a fallback (Approach C)
that uses a PSRAM framebuffer; this spec does not pursue it preemptively.

The CST9217 touch driver returns coordinates in the panel's native
orientation. We apply a single 90° CCW transform after `getTouchPoints()`
so the gesture state machine in [`eye_gallery.cpp`](../../../eye_gallery.cpp)
sees coordinates that match the rotated image. The existing
`s_touch.setMirrorXY(true, true)` call stays untouched — that aligns the
sensor to the panel's *native* orientation; the rotation transform sits on
top. (This part is unchanged from the original Approach A spec; the touch
side is independent of how the image gets rotated.)

## Architecture

### Single source of truth

All rotation behavior derives from one flag in
[`config.h`](../../../config.h):

```c
// Compile-time display rotation. 1 = rotate output 90° CCW relative to
// panel native; 0 = panel native. Drives the column-major renderer in
// eye_functions.cpp AND the touch coord transform in eye_gallery.cpp —
// never set independently. (CO5300 MADCTL has no row/col exchange bit,
// so rotation is software-only on this panel.)
#define DISPLAY_ROTATE_CCW90 1
```

Two consumers read it:

1. [`eye_functions.cpp`](../../../eye_functions.cpp) — selects the
   column-major `drawEye` / `drawEyeColumn` / `expandColumn` path.
2. [`eye_gallery.cpp`](../../../eye_gallery.cpp) — applies the touch coord
   transform inside `touch_poll_once()`.

### Display side (software column-major rendering)

[`display.ino`](../../../display.ino) keeps the existing
`Arduino_CO5300(... 0 /* rotation */ ...)` call unchanged — the chip stays
in its native orientation and the framebuffer is filled in normal panel-
row-major order through `setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT)`
and `display_async`.

[`eye_functions.cpp`](../../../eye_functions.cpp) gains a column-major
code path under `#if DISPLAY_ROTATE_CCW90`. Two new file-static helpers:

- `drawEyeColumn(sx, scleraYsave, scleraX, irisX, iScale, uT, lT)` — the
  per-column dual of the existing `drawEyeRow`. `scleraX`, `irisX`, and
  `lidX` are constant for the column; `scleraY`, `irisY`, and `lidY = sy`
  vary. Pixel formula identical to the row path, just with the inner/outer
  loops swapped. Fills `line_src[0..screen_h-1]`.
- `expandColumn(src, dst, screen_h)` — Bresenham 240→466 expansion along
  the H axis, dual to `expandRow` along W.

The rotated `drawEye()` iterates source columns from `sx = screen_w - 1`
down to `0`. For each source column it calls `drawEyeColumn`, expands
into `line_dst[0..RENDER_HEIGHT-1]`, and emits the result through
`emitRow()` (which streams `RENDER_WIDTH` pixels into the chunked QSPI
queue — `RENDER_WIDTH == RENDER_HEIGHT` on this panel, so the existing
emitter works as-is). Bresenham horizontal replication then fills the
remaining panel rows that this source column spans, exactly mirroring the
vertical replication in the row-major path.

The unrotated `drawEye()`, `drawEyeRow()`, and `expandRow()` are kept
verbatim under `#else` for the `DISPLAY_ROTATE_CCW90 = 0` regression
baseline. `emitRow()`, `emitRowFlushTail()`, and the chunk buffer are
shared between both paths.

Buffer sizing: the rotated path reuses `line_src` (sized to
`EYE_GALLERY_MAX_SCREEN_W` in
[the sketch](../../../ESP32-uncanny-eyes-halloween-skull.ino)) to hold one
source column. A `static_assert(EYE_GALLERY_MAX_SCREEN_H <= EYE_GALLERY_MAX_SCREEN_W)`
guards this assumption so a future asset with `H > W` fails to compile
loudly rather than overflowing the buffer.

### Touch side (software coord transform)

In [`eye_gallery.cpp`](../../../eye_gallery.cpp), inside `touch_poll_once()`,
right after `tp.getPoint(0)`, apply a rotation helper to the raw `(p.x, p.y)`
before they get assigned into `s_touch_x0 / s_touch_y0` and before any
`dx`/`dy` math.

For 90° CCW rotation of a square panel of side `PANEL_WIDTH` (= 466), the
mapping from raw sensor coords `(rx, ry)` (in panel-native orientation, post-
`setMirrorXY`) to image coords `(ix, iy)` (in the rotated user-facing
orientation) is:

```
ix = (PANEL_WIDTH - 1) - ry
iy = rx
```

Derivation: rotating image content 90° CCW maps image `(x, y)` → panel
`(y, W-1-x)`. Inverting: panel `(rx, ry)` → image `(W-1-ry, rx)`.

Helper:

```c
static inline void rotate_touch_ccw90(int16_t& x, int16_t& y) {
#if DISPLAY_ROTATE_CCW90
  const int16_t rx = x, ry = y;
  x = (PANEL_WIDTH - 1) - ry;
  y = rx;
#endif
}
```

The gesture state machine (`SWIPE_H` / `SWIPE_V`, `dx > 0` → next, `dy < 0`
→ brighter) operates on already-rotated coordinates, so its semantics line up
with the user's view of the rotated image — no changes to the state machine
itself.

Note: the existing `s_touch.setMirrorXY(true, true)` is **not** about
rotation — it aligns the touch sensor to the panel's native orientation
(which was determined empirically). It stays as-is regardless of rotation.

## Data Flow

```
Display path (DISPLAY_ROTATE_CCW90 = 1):
  drawEyeColumn → expandColumn → emitRow → display_pixelsQueueChunk
    → setAddrWindow(0,0,466,466) → CO5300 RAMWR (native orientation)
      → physical pixel (rotation handled by stream order)

Display path (DISPLAY_ROTATE_CCW90 = 0):
  drawEyeRow → expandRow → emitRow → display_pixelsQueueChunk
    → setAddrWindow(0,0,466,466) → CO5300 RAMWR
      → physical pixel

Touch path (both flag values; the helper is a no-op when flag = 0):
  CST9217 hardware → setMirrorXY(true,true) → tp.getPoint(0) →
  rotate_touch_ccw90 → gesture state machine → eye_gallery_next/prev /
  display_setBrightness
```

## Risks and Edge Cases

### 6px column-offset stripe — **not a concern under software rotation**

`CO5300_COL_OFFSET1 = 6` is preserved unchanged because the chip stays in
its native orientation. No edge of the framebuffer maps to a different
physical edge of the silicon, so the existing offset still hides the
factory garbage strip on its native edge. (This *was* a concern under
Approach A, where MADCTL would have moved the strip to a different image
edge — see the 2026-05-01 update at the top of the spec for that history.)

### Performance — the new real risk

PROGMEM access in `drawEyeColumn` is strided into row-major eye assets:
each source pixel touches a different cache line. The ESP32-S3's flash
cache will hit a lot less often than in `drawEyeRow`. Per-pixel work also
includes the iris polar-coordinate transform, the iris/sclera fallback,
and lid-mask sampling, which are compute-bound, so the slowdown might be
modest. **Required test:** read the FPS log line on hardware. The
acceptance bar is "still feels alive" — not a hard FPS number. If the
animation visibly stutters or drops below the row-major baseline by more
than ~30%, escalate to Approach C (PSRAM framebuffer).

### `DISPLAY_ROTATE_CCW90 = 0` regression baseline

When the flag is `0`:

- [`display.ino`](../../../display.ino) is unchanged from pre-feature
  state (`Arduino_CO5300(... 0 /* rotation */ ...)`).
- The `#if DISPLAY_ROTATE_CCW90` guard in
  [`eye_functions.cpp`](../../../eye_functions.cpp) selects the original
  `drawEye` / `drawEyeRow` / `expandRow` path verbatim under `#else`.
- The `#if DISPLAY_ROTATE_CCW90` guard around the touch transform body
  excludes the body, so `rotate_touch_ccw90()` is a no-op.

Both rotated and unrotated builds compile from the same source. The
unrotated build must remain pixel-identical and gesture-identical to the
pre-feature behavior — this is the regression-safety guarantee for
not-yet-rotated boards or rollback.

### Touch-disabled build

When `EYE_GALLERY_HAS_TOUCH = 0`, the rotate helper sits inside the
`#if EYE_GALLERY_HAS_TOUCH` block and isn't compiled. No effect.

### Eye-sync orientation-agnosticism

[`eye_sync`](../../../eye_sync.cpp) ships gallery index and brightness — both
orientation-free quantities. Neither side of the link cares which way the
display is rotated. No protocol change.

### Mid-render touch INT poll

`eye_gallery_check_fast_touch()` is called from inside `drawEye()` and only
reads the digital INT line — it doesn't touch coordinates. Unaffected.

### Diagnostic logs

`EYE_GALLERY_TOUCH_LOG` prints `dx`, `dy` and the resulting swipe direction.
After this change those values are in image-space (post-rotation), not raw
sensor space. That's the right level for debugging the gesture state machine —
which now operates in image-space — but it does mean log output won't be
directly comparable across rotated and unrotated builds.

## Testing Plan

Hardware-bound; there's no Arduino-target unit test harness in this repo.

1. **Regression baseline.** Build with `DISPLAY_ROTATE_CCW90 = 0`, flash one
   board. Confirm:
   - Eye renders in today's orientation.
   - Horizontal swipe → next / prev style.
   - Vertical swipe → brightness up / down.
   - FPS log line in the same ballpark as pre-change builds.

2. **Rotated build, single board.** Set `DISPLAY_ROTATE_CCW90 = 1`, flash.
   Confirm:
   - Eye renders with eyelid "up" pointing to the **left** physical edge.
     If "up" points the **wrong** way (right, top, or bottom), the
     column-iteration direction or axis math is wrong — escalate (this
     would mean the rotated `drawEye` math is off, not a hardware issue).
   - **No** 6px garbage stripe on any edge — the chip stays in native
     orientation, so the existing `CO5300_COL_OFFSET1 = 6` continues to
     mask the strip. If a stripe appears, something else changed.
   - User-perceived horizontal swipe (along what was the panel's vertical
     axis) cycles styles next/prev.
   - User-perceived vertical swipe (along what was the panel's horizontal
     axis) brightens / dims.
   - **FPS log line.** This is the *acceptance gate* for software rotation.
     The rotated path does strided PROGMEM access and is expected to be
     slower than baseline. Acceptance bar: "still feels alive" — not a
     specific number. If FPS is more than ~30% below baseline, the
     animation visibly stutters, or split() ramps feel sluggish, escalate
     to Approach C (PSRAM framebuffer).

3. **Both boards rotated.** Flash second board. Confirm:
   - Both eyes rotate consistently (skull mounting matches what we see).
   - Style sync (`eye_sync_broadcast_index`) and brightness sync still work
     across the pair.

If step 2 or 3 shows orientation/correctness issues, escalate — the
rotation flag also exists as the fallback (set to `0` to ship native).
