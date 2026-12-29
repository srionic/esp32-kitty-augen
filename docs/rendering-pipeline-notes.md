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
4. **Only one core renders.** The other mostly runs WiFi and is the largest reserve for
   higher resolutions. ESP-NOW sync must keep working.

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
