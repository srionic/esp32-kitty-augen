# Microphone test: can the displays follow techno?

Status 2026-12-30: works with the displays mounted in the cat, at moderate volume, see
[Measured on a board](#measured-on-a-board). **Not tried yet:** real volume at the DJ booth.

**Where it has to work:** both displays are permanently mounted in the cat, and the cat sits at the
DJ booth directly above the subwoofer. The test setup imitates that: the cat leans directly against
the speaker, the display in front of the woofer. So expect strong bass and vibration.

## On the board

One board on USB is enough. This replaces the eyes on it; `./flash_board1.sh` brings them back.
That needs USB too: the test firmware has no WiFi, so `./flash_ota.sh` does not reach the board
until the eyes are on it again. The partitions stay the same, updates over WiFi work afterwards.

**1. Flash.** The display then shows two level numbers, `mic1` and `mic2`.

```bash
tools/mic_test/flash.sh
```

- Clap or talk: both levels have to move. `NO MICROPHONE` on the display names the error.
- One level stays put while the other moves: that microphone or its input is dead.

**2. Known beats from the speaker**, loud, cat leaning against it, display in front of the
woofer. Plays 100, 110, 120, 130 and 140 BPM,
records with the board and prints a verdict for each:

```bash
uv run tools/mic_test/mic_test.py play --label head
```

**3. Real tracks.** The tempo comes from the file's BPM tag:

```bash
uv run tools/mic_test/mic_test.py play ~/Downloads/*.flac --label head
```

**4. Look at the `path` line:** it shows per frequency what speaker, head and microphone do to the
sound. `o` on the serial port turns the picture.

**5. At real volume.** Set the speaker as loud as it will be, or go to the booth:

```bash
uv run tools/mic_test/mic_test.py record --seconds 60 --bpm 130 --label booth
```

Without a laptop, watch the display: does `CLIP` show, does it stay `locked`, does the green dot
hit the kick?

Recordings stay in `recordings/` (not in git). After a change to `beat_detector.cpp`, run it on
all of them again, no board needed:

```bash
uv run tools/mic_test/mic_test.py check tools/mic_test/recordings/*.wav
```

**6. Breaks, drops and the count 1-32.** Plays four labelled tracks from the start and compares.
Needs `recordings/raveform_labels.json`, see below:

```bash
uv run tools/mic_test/mic_test.py play --labelled 4 --start 0 --seconds 300 --label head
```

On the display: the big number is the count (gray while the 1 is a guess), the ring shows the same
as 32 dots, `BREAK` counts its beats, `DROP` stays for four seconds.

## Reading the result

| Column | Meaning | Good |
|--------|---------|------|
| lock | time until the tempo is known | under 8 s |
| BPM err | error in 95 % of the time | under 0.6 |
| on time | beats of the grid within 35 ms of the real kick | 95 % or more |
| offset | grid early (-) or late (+) | within ±20 ms |
| kicks / false | kicks heard / reported without one | only for information |

| Problem | Try |
|---------|-----|
| `CLIPPED` | `-` key; automatic gain should do it by itself |
| "waves cut off below full scale" | the microphone itself is overloaded, less gain does not help: more distance, or foam in front of the hole |
| hardly any bass in `heard` | compare gain 12 and 15 dB, see below; move the cat closer to the woofer |
| tempo right, on time bad | half a beat off: off-beat bass as loud as the kick. Keep the recording, tune with it |
| blocks lost on the board | processing too slow, look at "slowest hop" |

**To find out about the gain:** from 15 dB on, the converter's input resistance is lower, which
together with the board's capacitors should cut the bass below about 50 Hz. That is calculated
from schematic and datasheet, not measured, so automatic gain stops at 12 dB. To check: play the
same track with 12 and with 15 dB (`+` on the serial port) and compare the 31-63 Hz column.

## Measured on a board

2026-12-30, one display mounted in the cat, steps 2 and 3, 45 s each, gain 12 dB. The recordings
are called `table` by mistake. How the cat stood to the speaker was not written down:

- **All 11 good:** five synthetic beats (100-140 BPM) and the six real tracks. 100 % of the beats on
  time, at most 0.24 BPM off, offset -2 to +25 ms, locked after 5 to 6 s. `Mother` followed a
  track of the same tempo and kept its lock; started fresh on the recording it needs 9 s.
- **`Say Yaah`**, weak on the desktop, was right too, in this one 45 s passage.
- **Microphones:** both work and are equal within 0.2 dB with music. Loudest peak -22 dBFS, so
  22 dB left before clipping, and 12 dB more when the gain goes down to 0.
- **Bass:** arrives well. 31-63 Hz is only 0 to 3 dB below 500 Hz, speaker, room and head included.
  12 against 15 dB gain was not compared.
- **Kicks heard one by one** are less reliable than the grid: up to 24 % false, in `Roman d'Amour`
  73 %. Designs should follow the grid.
- **Processing:** no block lost, but the tempo update takes 15 ms in one piece four times per
  second, two blocks long. The columns above count samples and do not show that delay. Spread
  it over several blocks before it goes into the eyes.

## Breaks, drops and the count 1-32

`song_structure.cpp` sits on top of the beat detector and hears only the past. Tuned and measured
on the desktop, tried with [the microphones in the cat](#with-the-microphones-in-the-cat).

- **Break:** the kick (bass hits times bass energy) falls under 62 % of its usual strength and stays
  away. Kicks that stop in the second half of a phrase are mostly fills, so it waits for the next 1.
- **Drop:** the kick is back after at least 20 beats. Mostly reported 0.3 to 0.4 beats (0.2 s) after
  the first kick, one beat later if that kick is weak and off the 8-beat grid.
- **Count:** changes in level over 1, 2, 4 and 8 beats vote for a place in the phrase of 32. In a
  break an own clock goes on, because the beat grid gets pulled away by basses and chords. The 1
  only moves when another place is clearly better; otherwise every new sound restarts the count.

Measured with 50 tracks (120-130 BPM), 24 of them by other artists and never used for tuning:

| | drops | false | breaks | false | 1 known | right when known | jumps |
|-|-------|-------|--------|-------|---------|------------------|-------|
| 26 tracks for tuning (181 min) | 62 of 63 | 2 | 61 of 72 | 41 | 84 % | 91 % | 53 |
| **24 held back** (170 min) | **43 of 48** | **5** | **50 of 59** | **30** | **76 %** | **93 %** | **81** |
| held back, club noise | 48 of 48 | 2 | 53 of 59 | 32 | 75 % | 88 % | 69 |
| held back, 96-102 BPM | 37 of 48 | 5 | 44 of 59 | 39 | 72 % | 89 % | 91 |
| held back, 132-141 BPM | 46 of 48 | 2 | 50 of 59 | 34 | 74 % | 92 % | 76 |

`jumps`: how often the count did not just go on. The price for few of them: a wrong guess is
corrected later, over all beats of the held back tracks 75 % are right instead of 78 %.

An event counts from one beat before to eight beats after the label.

- **Not heard:** drops without a break before them, where only more sounds come in (0 of 11).
- **False breaks:** the kick got weaker or stopped, but the labels do not call it a breakdown. Many
  sit at the end of a section. Nobody has listened to them yet.
- **Finding the 1** takes about a minute on an unknown track (half of the held back ones). In a mix it
  should go on across the tracks; not tested.
- **Without bass** (small speaker, `nosub`) only about half of the drops are found.

```bash
uv run tools/mic_test/mic_test.py labels --conditions clean,club     # --tracks for each one
```

### With the microphones in the cat

2026-12-30, cat leaning against the speaker, display in front of the woofer, gain 12 dB, first five
minutes of four held back tracks:

| | drops | false | latest drop | breaks | false | 1 known | right when known | jumps |
|-|-------|-------|-------------|--------|-------|---------|------------------|-------|
| first version, on the display | 6 of 7 | 0 | 2.3 beats | 5 of 8 | 8 | 47 % | 88 % | 93 |
| present version, on the same recordings | 6 of 7 | 1 | 0.3 beats | 5 of 8 | 9 | 44 % | 86 % | 18 |

- Present version live on the display, only `Crossfade` from 1:00 to 3:50: both drops after 0.3 beats,
  both breaks, nothing false, 2 jumps.
- The beat grid was right in all four: 99 to 100 % on time. Peaks at least 23 dB below full scale.
- **Weak:** `Rave` (1 known only 1 to 10 % of the time, from the file as well) and `Dusty` (right only
  70 %, one drop missed that is found in the file).
- Recordings made before 23:30 that day can begin with seconds of silence too much (fixed).

**The labels** are from [Raveform](https://mir-aidj.github.io/raveform/) (CC BY 4.0): drops and
breakdowns set by hand for 1,423 tracks, without sound. `recordings/raveform_labels.json` holds the
50 that are also on the local disk and whose sound agrees with them. It is not in git.

## What the desktop tests say

Six real house and techno tracks (124-130 BPM), whole length, plus synthetic techno:

- **Tempo:** right in every case, after 4 to 6 s, at most 0.2 BPM off (0.5 when resampled).
- **Beats on time** (95 % or more): 17 of 24 combinations of track and simulated microphone
  problem, all 25 synthetic ones. Played slower and faster (99-146 BPM): 24 of 30.
- **No false lock** on noise, talking or thumps.
- **Weak:** tracks whose off-beat bass is as strong as the kick (`Say Yaah`): the grid can then
  sit half a beat off for a while. Strong clipping and much reverb make that more likely.
- After a hard cut to a track with the same tempo but another beat position, the grid needs up to
  a minute to move (`PLACE_MEMORY_S`). With a real mix the beats are aligned and it does not matter.

The microphone problems are made up (`host/techno.py`). Whether they resemble the real ones is
what the test on the board has to show.

```bash
uv run tools/mic_test/mic_test.py selftest
uv run tools/mic_test/mic_test.py file TRACK.flac --speeds 0.8,1,1.1 --conditions clean,overload,nosub,club
```

## Files

```
mic_test.ino         test firmware: display, serial keys (? lists them), USB stream
es7210.cpp/.h        microphone converter
beat_detector.cpp/.h tempo, beat grid, kick, band levels; no Arduino, meant for the eyes later
song_structure.cpp/.h breaks, drops, count 1-32; the same
packet.h             frames on the USB port
mic_test.py          play, record, evaluate, desktop tests (needs uv and ffmpeg; play needs a Mac)
host/                desktop build of the detectors, synthetic techno, comparison with labels
```
