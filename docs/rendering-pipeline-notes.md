# Rendering pipeline: assessment and next steps

As of 2026-12-29, branch `feat/render-fps`. The renderer descends from code for small,
low-resolution displays. Question: does its design still suit the 466x466 AMOLED?

**Verdict:** yes, no rewrite needed. For the current look nothing has to change. For
sharper eyes, change the table format first (points 1 and 2 below).

## What fits

- **Line by line into the DMA buffers, no framebuffer.** A full frame is 434 KB, which
  practically does not fit into internal RAM next to WiFi. PSRAM would work but costs
  extra memory traffic.
- **Rendering and sending overlap.** The transfer takes about 22 ms (calculated, 40 MHz
  QSPI) and runs alongside.
- **Enlarging is a separate step.** `scaleLine()` can be replaced on its own; smoothing
  between rows also needs a change in `emitLine()`.

## What is left over from the small displays

1. **Tables are stored the wrong way round.** Since the 90° rotation the renderer reads
   column by column from tables stored row by row in flash. That suits the 32 KB data
   cache badly and probably causes much of the 20 ms render time (**not measured**).
   Fix: let the generator store the tables rotated.
2. **The polar format is too coarse.** 16 bits hold 9 bits of angle and 7 bits of depth.
   Fine for 128 pixels, acceptable for 240, too coarse from about 256.
3. **Lids are tested per pixel.** With `lid_curves` the visible range can be computed
   once per column. That is also the place to smooth the lid edge.
4. **Done (2026-12-30):** both cores render, see `render_cores.h`. The helper on the WiFi
   core has a low priority; the sending core renders every line that is not ready in time.
   Checked on the boards: `cat_tunnel` went from 20.7 to 29.2 FPS, the pair stays in sync,
   updates over WiFi work.

## Estimated cost of higher resolutions

Extrapolated from `cheshire_almond` with the current renderer on one core, assuming the
same time per pixel. Only the first row is measured.

| Source resolution | Time per frame | FPS |
|---|---:|---:|
| 240x240 (measured) | 29 ms | 34 |
| 320x320 | ~47 ms | ~21 |
| 466x466 | ~90 ms | ~11 |

Budget per frame: 45.5 ms at 22 FPS, 33.3 ms at 30 FPS. At 240x240 this leaves about
16 ms and 4 ms on average.

## Suggested order

1. Points 1 and 2 together: both change the table format, so the data is converted once.
2. Point 3.
3. Point 4, only if the frame rate is still too low.

320x320 with smooth enlarging is the more realistic target. 466x466 needs almost four
times the pixels of 240x240 and much more flash, of which about 800 KB are free.

Measurements and how to repeat them: see "Performance" in the [README](../README.md).

## Computed eyes (`fx_eyes.cpp`)

Everything above was written for the baked eyes. The computed designs (disco ball, laser,
grin, ...) read no eye images. They hand the renderer finished lines of 240 pixels, so they
share only enlarging and sending with the baked eyes. Frame rates per design: see
"Performance" in the README.

| Change | Benefit for computed eyes |
|---|---|
| 1. Tables stored rotated | none, they read no tables from flash |
| 2. Finer polar format | none, they have their own finer table in RAM |
| 3. Lids once per column | none, they do not use these lids |
| 4. Second core | **large**, see below |
| Smooth enlarging | softer steps on hard edges (grin, symbols, laser); costs time and blurs fine patterns a little |

- **Second core (done).** After `fx_begin_frame()` no line depends on another one, so two
  cores share the lines. Two things to watch in new designs: line and pixel functions must
  not write to anything `static` (designs that draw a strip ahead keep one per core, see
  `fx_block_lines()`), and `fx_begin_frame()` itself stays on one core unless it is split
  too. That limits designs with a long prepare step (`acid`, `kaleido`).
- **Higher resolution** needs no flash, but time and RAM. The polar table `s_polar` alone
  grows from 58 KB at 240x240 to 102 KB at 320x320. About 165 KB of RAM were free after
  static data when the designs were added, and WiFi needs part of that.

### 240 smoothed or 320?

Compared on a Mac (2026-12-30) for 11 pictures, as the difference (RMS) to the same picture
computed at 466x466. Nothing of this is in the firmware.

| | Difference compared with today |
|---|---|
| 240, bilinear enlarging | 19-47% smaller |
| 320, nearest neighbour | 6-19% smaller |
| 320, bilinear enlarging | 36-62% smaller |

So smooth enlarging comes first; 320 without it is hardly worth it. 320 helps thin lines most
(`vinyl`, `sticker`), the photorealistic eyes gain little.

### 233x233 instead of 240x240?

Considered and **postponed** (2026-12-29). 466 / 2 = 233, so every source pixel would become
an exact 2x2 block. At 240, 14 of the 240 rows and columns are shown once, the others twice.

- **For:** even pixels in fine patterns (vinyl grooves, scan lines, joints of the disco ball).
- **Against:** barely visible, as a panel pixel is about 0.1 mm wide. Only 6% fewer pixels,
  estimated 1-2 ms per frame. 233 is odd, which puts the center on a pixel: the mirrored
  tables, the half-resolution field of `acid` and several fixed sizes would have to change.
- **Do it if** fine patterns shimmer on the real panel. If edges look too coarse instead,
  smooth enlarging or a higher resolution helps more.

The photorealistic eyes would have to be rendered again, including their lid curves. The
128x128 eyes gain nothing.

### Order for the computed eyes

1. Speed up single slow designs first; that needs no change to the pipeline.
2. The second core (done).
3. Smooth enlarging or 233x233 only after looking at the real panel.
