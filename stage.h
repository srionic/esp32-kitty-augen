// stage.h -- puts the choreography (dance.h) on the display, for every eye except FX_MUSIC.
//
// The left eye leads: it hears the music and sends what it heard (DanceCue), both eyes make
// the same movements from it. A right eye without the left one listens for itself.
#pragma once

#include <stdint.h>

#include "dance.h"

struct EyeRuntime;

/** Once per frame, before anything is drawn. */
void stage_tick(const EyeRuntime* eye);

/** The movement for this frame. Neutral if there is no music. */
const DancePose& stage_pose(void);

/** What the movement is made from: on the right eye what the left one heard. Also while
 *  the dancing is switched off. */
const DanceCue& stage_heard(void);

/** How loud the four bands are, bass to highs (BeatBand), 0 .. 1. Every eye hears them for itself:
 *  they only size things, so it does not matter that the two differ a little. */
const float* stage_levels(void);

/** The clock of the computed designs, ms: eye_sync_clock_ms(), but it goes slower while the eyes
 *  are calm and faster after a drop. The same on both boards, and never backwards. */
uint32_t stage_clock_ms(void);

/** Musical time, for what the designs do now and then: DancePose::song. */
uint32_t stage_song_ms(void);

/** True for the styles that show an eye: only they look sleepy. */
bool stage_real_eye(uint8_t fx);

/** Lids, brightness and strobe, on a finished line of n pixels. Both cores at
 *  the same time, like fx_render_line(). */
void stage_line(bool column, uint32_t index, uint16_t* line, uint32_t n);

// --- For eye_sync.cpp --------------------------------------------------------
/** What this board hears. ahead: stage_clock_ms() minus the shared clock. */
DanceCue stage_cue(uint32_t* ahead);
/** The same from the left eye. */
void stage_receive(const DanceCue& cue, uint32_t ahead);
