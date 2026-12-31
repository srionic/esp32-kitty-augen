// es7210.h -- the microphone converter of the Waveshare ESP32-S3-Touch-AMOLED-1.75.
// Two analog microphones on its inputs 1 and 2, control over I2C, sound over I2S.
// Pins and address: docs/hardware-notes.md.

#pragma once

#include <stddef.h>
#include <stdint.h>

#define ES7210_ADDRESS   0x40
#define ES7210_GAIN_MAX  37.5f

// From 15 dB on, the input resistance drops from 24 to 6 kOhm (datasheet). With the
// board's coupling capacitors (two times 1 uF in series) that should cut the bass
// below about 50 Hz, right where the kick is, instead of 13 Hz. So automatic gain
// stops at 12 dB. Calculated from the schematic, not measured.
#define ES7210_GAIN_FULL_BASS 12.0f

/** Starts I2S and the converter: 16 kHz, 16 bit, stereo. Wire has to be running.
 *  Returns nullptr or what went wrong. */
const char *es7210_begin(float gain_db);

/** Stops I2S and frees its memory. Not while es7210_read() is waiting. */
void es7210_end();

/** Waits for the next frames (left = microphone 1). False on a timeout. */
bool es7210_read(int16_t (*frames)[2], size_t count);

/** Sets both microphones to the closest gain the chip has and returns it. */
float es7210_set_gain(float db);

/** Blocks of sound the program was too slow to fetch. */
uint32_t es7210_overruns();

bool es7210_write_reg(uint8_t reg, uint8_t value);
int  es7210_read_reg(uint8_t reg);      // -1 = no answer
