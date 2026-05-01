# Display + Touch — Rotate 90° CCW (Compile-Time)

**Status:** designed (not yet implemented)
**Date:** 2026-05-01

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

Use the CO5300's hardware rotation (MADCTL) for the display side, and a small
software coordinate transform for the touch side.

The CO5300 panel can be configured at boot to rewrite incoming pixel writes
into a rotated framebuffer. Arduino_GFX exposes this via the `rotation`
constructor argument on `Arduino_CO5300` (range `0..3`). The renderer keeps
streaming `setAddrWindow(0,0,466,466)` and pixel chunks via
[`display_async`](../../../display_async.cpp) — the chip handles the row/col
rewrite for free.

The exact rotation value that produces 90° CCW on this panel must be
verified on hardware. Standard Arduino_GFX convention is `1 = 90° CW`,
`3 = 90° CCW`, but per-panel MADCTL conventions sometimes invert that.
The first flash test below picks between `3` and `1` empirically.

The CST9217 touch driver returns coordinates in the panel's native orientation.
We apply a single 90° CCW transform after `getTouchPoints()` so the gesture
state machine in [`eye_gallery.cpp`](../../../eye_gallery.cpp) sees coordinates
that match the rotated image. The existing `s_touch.setMirrorXY(true, true)`
call stays untouched — that aligns the sensor to the panel's *native*
orientation; the rotation transform sits on top.

## Architecture

### Single source of truth

All rotation behavior derives from one flag in
[`config.h`](../../../config.h):

```c
// Compile-time display rotation. 1 = rotate output 90° CCW relative to
// panel native; 0 = panel native. Drives both the rendered image (via
// CO5300 MADCTL) and the touch coord transform — never set independently.
#define DISPLAY_ROTATE_CCW90 1
```

Two consumers read it:

1. [`display.ino`](../../../display.ino) — passes the corresponding rotation
   value into the `Arduino_CO5300` constructor.
2. [`eye_gallery.cpp`](../../../eye_gallery.cpp) — applies the touch coord
   transform inside `touch_poll_once()`.

### Display side (MADCTL via Arduino_GFX)

In [`display.ino`](../../../display.ino), the existing constructor call is:

```c
s_gfx = new Arduino_CO5300(
    s_bus, PIN_LCD_RESET, 0 /* rotation */,
    PANEL_WIDTH, PANEL_HEIGHT,
    CO5300_COL_OFFSET1, CO5300_ROW_OFFSET1,
    CO5300_COL_OFFSET2, CO5300_ROW_OFFSET2);
```

Replace the literal `0` with a value derived from the flag:

```c
// Arduino_GFX rotation: 0=native, 1=90°CW, 2=180°, 3=90°CCW (per library
// convention; verify on first flash that the chosen value visually matches
// 90° CCW on this panel — see Testing Plan).
const uint8_t rotation = DISPLAY_ROTATE_CCW90 ? 3 : 0;
s_gfx = new Arduino_CO5300(
    s_bus, PIN_LCD_RESET, rotation,
    ...);
```

The renderer in [`eye_functions.cpp`](../../../eye_functions.cpp) is unchanged:
`setAddrWindow(0, 0, RENDER_WIDTH, RENDER_HEIGHT)` and the row-by-row chunked
QSPI writes both flow through the library's MADCTL-aware addressing. The
asynchronous QSPI pusher in
[`display_async.cpp`](../../../display_async.cpp) writes raw `cmd=0x32
addr=0x003C00` (CO5300 RAMWR) — this is the same RAMWR command Arduino_GFX
itself uses, so it inherits whatever orientation MADCTL was configured with at
`begin()` time. No changes needed in `display_async`.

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
Display path:
  drawEyeRow → expandRow → emitRow → display_pixelsQueueChunk
    → setAddrWindow(0,0,466,466) → CO5300 RAMWR
      → MADCTL-rotated framebuffer → physical pixel

Touch path:
  CST9217 hardware → setMirrorXY(true,true) → tp.getPoint(0) →
  rotate_touch_ccw90 → gesture state machine → eye_gallery_next/prev /
  display_setBrightness
```

## Risks and Edge Cases

### 6px column-offset stripe (the one real risk)

[`display.ino`](../../../display.ino) sets `CO5300_COL_OFFSET1 = 6`. The
comment there explains: "col_offset1=6 is required on this panel; omitting
it leaves a 6px horizontal garbage strip on the left edge."

That garbage strip lives on a specific physical edge of the silicon; after a
90° CCW MADCTL rotation it now lives on a different edge of the *image*.
Arduino_CO5300 uses `OFFSET2` for rotated cases (currently both `0`), so we
may need to set `CO5300_COL_OFFSET2` and/or `CO5300_ROW_OFFSET2` to mask
the same physical strip post-rotation.

**Mitigation:** flash and look. If a 6px stripe of garbage shows up on any
edge of the rotated image, derive the correct `OFFSET2` empirically (most
likely `CO5300_ROW_OFFSET2 = 6`, `CO5300_COL_OFFSET2 = 0` for 90° CCW).
This is a one-flash diagnosis — we do **not** speculatively change the
offsets up front.

### `DISPLAY_ROTATE_CCW90 = 0` regression baseline

When the flag is `0`:

- The constructor receives `rotation = 0` (today's literal value).
- The `#if DISPLAY_ROTATE_CCW90` guard around the rotation transform body
  excludes the body, so `rotate_touch_ccw90()` is a no-op.

Both rotated and unrotated builds compile from the same source. The unrotated
build must remain pixel-identical and gesture-identical to the current
behavior — this is the regression-safety guarantee for not-yet-rotated boards
or rollback.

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
     If "up" instead points to the **right** edge, Arduino_GFX's rotation
     convention on this panel is inverted: change the constructor expression
     from `... ? 3 : 0` to `... ? 1 : 0` and re-flash.
   - **No** 6px garbage stripe on any edge. If a stripe appears, set
     `CO5300_ROW_OFFSET2 = 6` (or whichever offset the visible edge requires)
     and re-flash.
   - User-perceived horizontal swipe (along what was the panel's vertical
     axis) cycles styles next/prev.
   - User-perceived vertical swipe (along what was the panel's horizontal
     axis) brightens / dims.
   - FPS log line in the same ballpark as the regression-baseline build —
     MADCTL rotation should add no measurable cost.

3. **Both boards rotated.** Flash second board. Confirm:
   - Both eyes rotate consistently (skull mounting matches what we see).
   - Style sync (`eye_sync_broadcast_index`) and brightness sync still work
     across the pair.

If steps 2 or 3 show issues that aren't the offset stripe, escalate before
shipping — the rotation flag exists partly so we can fall back by setting it
to `0`.
