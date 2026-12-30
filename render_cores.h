// Renders the lines of a frame on both cores. The core that sends the picture takes the
// lines in order; whatever is not ready yet, it renders itself. So nothing depends on the
// helper on the other core, which has to share it with WiFi.
#pragma once

#include <stdint.h>

/** Renders line i (in sending order) into out. Runs on both cores at the same time: it may
 *  write to nothing but out and its own stack. */
typedef void (*RenderLineFn)(uint32_t i, uint16_t* out);

/** Starts a frame. shared: false for functions that depend on the order of the lines or
 *  keep something between them; then only the calling core renders. Everything the function reads must stay unchanged until the last line
 *  has been released. */
void render_lines_begin(RenderLineFn fn, uint32_t lines, bool shared);

/** Line i, for i = 0 .. lines - 1 in this order. Valid until it is released. */
const uint16_t* render_lines_take(uint32_t i);
void render_lines_release(uint32_t i);
