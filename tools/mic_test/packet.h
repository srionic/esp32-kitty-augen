// packet.h -- frames for the USB serial port, so that sound and text share one line.
//
//   A5 5A  type  length (LE16)  payload  sum of the payload bytes (LE16)
//
//   'A'  sound: number of the first frame (LE32), then BEAT_HOP stereo frames, 16 bit
//   'T'  one line of text without a line end
//
// Read by Link in mic_test.py. Also compiled into host/beat_host.cpp to test that.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PACKET_OVERHEAD 7

/** Writes the frame to out (length + PACKET_OVERHEAD bytes) and returns its size. */
static inline size_t packet_build(uint8_t *out, char type, const void *payload, uint16_t length) {
  out[0] = 0xA5;
  out[1] = 0x5A;
  out[2] = (uint8_t)type;
  out[3] = length & 0xFF;
  out[4] = length >> 8;
  memcpy(out + 5, payload, length);
  uint16_t sum = 0;
  for (uint16_t i = 0; i < length; i++) sum += out[5 + i];
  out[5 + length] = sum & 0xFF;
  out[6 + length] = sum >> 8;
  return (size_t)length + PACKET_OVERHEAD;
}
