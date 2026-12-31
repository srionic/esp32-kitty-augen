// beat_host.cpp -- runs the board's beat detector on the desktop. Built and called by
// mic_test.py.
//
//   beat_host [gain_db] < mono_16khz_s16le.raw
//   beat_host packets   < mono_16khz_s16le.raw     the board's USB stream, to test Link
//
// Prints the same event lines as the board. The number after the letter is the sample
// at which the detector knew, that is the end of the hop:
//   B sample bpm                          beat of the grid
//   K sample strength                     kick
//   C sample count known                  beat of the phrase, 1 to 32
//   X sample beats                        the kick is missing, for so many beats
//   D sample beats                        it is back, after so many; a drop if they are many
//   S sample locked bpm confidence low lowmid mid high      four times per second

#include "../../../beat_detector.h"
#include "../../../song_structure.h"
#include "../packet.h"

#include <stdio.h>
#include <stdlib.h>

static bool s_packets = false;

static void send(char type, const void *payload, size_t length) {
  static uint8_t frame[1024];
  fwrite(frame, 1, packet_build(frame, type, payload, (uint16_t)length), stdout);
}

static void line(const char *text) {
  if (s_packets) send('T', text, strlen(text));
  else puts(text);
}

int main(int argc, char **argv) {
  static BeatDetector detector;
  static SongStructure song;
  s_packets = argc > 1 && !strcmp(argv[1], "packets");
  const float gain = argc > 1 && !s_packets ? (float)atof(argv[1]) : 0;
  int16_t raw[BEAT_HOP];
  float   samples[BEAT_HOP];
  char    text[160];
  long    hop = 0;
  while (fread(raw, sizeof(int16_t), BEAT_HOP, stdin) == BEAT_HOP) {
    for (int i = 0; i < BEAT_HOP; i++) samples[i] = raw[i] / 32768.0f;
    if (s_packets) {
      struct { uint32_t first; int16_t frames[BEAT_HOP][2]; } sound;
      sound.first = (uint32_t)(hop * BEAT_HOP);
      for (int i = 0; i < BEAT_HOP; i++) sound.frames[i][0] = sound.frames[i][1] = raw[i];
      send('A', &sound, sizeof(sound));
    }
    const BeatOutput &o = detector.process(samples, gain);
    const SongOutput &s = song.process(o);
    if (s.stopped) detector.forget_tempo();
    const long t = ++hop * BEAT_HOP;
    if (o.beat) {
      snprintf(text, sizeof(text), "B %ld %.2f", t, o.bpm);
      line(text);
    }
    if (o.kick) {
      snprintf(text, sizeof(text), "K %ld %.1f", t, o.kick_strength);
      line(text);
    }
    if (s.beat) {
      snprintf(text, sizeof(text), "C %ld %d %d", t, s.count, s.count_known);
      line(text);
    }
    if (s.gone_start) {
      snprintf(text, sizeof(text), "X %ld %d", t, s.gone_beats);
      line(text);
    }
    if (s.back) {
      snprintf(text, sizeof(text), "D %ld %d", t, s.gone_beats);
      line(text);
    }
    if (hop % 31 == 0) {
      snprintf(text, sizeof(text), "S %ld %d %.2f %.3f %.1f %.1f %.1f %.1f", t, o.locked, o.bpm,
               o.confidence, o.level_db[0], o.level_db[1], o.level_db[2], o.level_db[3]);
      line(text);
    }
  }
  return 0;
}
