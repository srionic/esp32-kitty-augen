// Shows on top of any eye what the choreography (dance.h) knows about the music: the count 1 .. 32,
// a missing kick and the drop. For checking the beat detection; one display shows it, chosen in the
// menu. `bpm` shows more, but instead of an eye.
#pragma once

#include <stdint.h>

/** Prepare one frame. fx: the design it is for. */
void beat_overlay_begin_frame(uint8_t fx);

/** True if the current frame has the overlay. */
bool beat_overlay_on(void);

/** Draws its part of one finished panel line, in the byte order of the panel. As menu_render_line(),
 *  but keeps what is outside of the box. */
void beat_overlay_line(bool column, uint16_t index, uint16_t* out);
