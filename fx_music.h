// The style that shows what the microphones hear, instead of an eye (FX_MUSIC):
//   big number  1 to 32, the beat within the phrase; gray while the 1 is a guess
//   ring        the same as 32 dots
//   top         NO KICK with its beats and a bar that is full after 8 bars; when the kick
//               is back DROP, or KICK after a short gap
//   dots        left: beat of the grid (predicted), right: kick (heard)
//   bars        bass, low mids, mids, highs, relative to the last seconds
#pragma once

#include <stdint.h>

void fx_music_begin(void);
/** Both cores at the same time, like fx_render_line(). */
void fx_music_render(bool column, int index, uint16_t* out);
