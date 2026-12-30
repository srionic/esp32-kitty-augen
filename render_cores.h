// Renders the lines of a frame on both cores. The core that sends the picture takes the
// lines in order; whatever is not ready yet, it renders itself. So nothing depends on the
// helper on the other core, which has to share it with WiFi.
#pragma once

#include <stdint.h>

/** Renders line i (in sending order) into out. Runs on both cores at the same time: it may
 *  write to nothing but out, its own stack and memory that belongs to this core (0 or 1). */
typedef void (*RenderLineFn)(uint32_t i, uint16_t* out, int core);

/** Lines per strip, for designs that draw several lines ahead (one strip per core). */
static constexpr int RENDER_STRIP_LINES = 12;

/** First line of the block that line i belongs to; may be negative. The blocks lie
 *  symmetrically in the picture, so they are the same when the lines are counted from the
 *  other end. */
constexpr int render_block_first(int i, int lines, int block) {
  const int pad = (block - lines % block) % block / 2;
  return (i + pad) / block * block - pad;
}

/** Starts a frame. block: so many neighbouring lines go to the same core, see
 *  render_block_first(); 1 or RENDER_STRIP_LINES. Everything the function reads must stay
 *  unchanged until the last line has been released. */
void render_lines_begin(RenderLineFn fn, uint32_t lines, uint32_t block);

/** Line i, for i = 0 .. lines - 1 in this order. Valid until it is released. */
const uint16_t* render_lines_take(uint32_t i);
void render_lines_release(uint32_t i);
