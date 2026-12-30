# Microphone test: can the displays follow techno?

Status 2026-12-30: works on a board lying next to the speaker at moderate volume, see
[Measured on a board](#measured-on-a-board). **Not tried yet:** inside the cat head, at real volume.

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

**2. Known beats from the speaker**, loud, board next to it. Plays 100, 110, 120, 130 and 140 BPM,
records with the board and prints a verdict for each:

```bash
uv run tools/mic_test/mic_test.py play --label table
```

**3. Real tracks.** The tempo comes from the file's BPM tag:

```bash
uv run tools/mic_test/mic_test.py play ~/Downloads/*.flac --label table
```

**4. The same inside the cat head** (`--label head`). The `path` line shows per frequency what
the head swallows compared with step 3. `o` on the serial port turns the picture.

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
| hardly any bass in `heard` | compare gain 12 and 15 dB, see below; compare `table` and `head` |
| tempo right, on time bad | half a beat off: off-beat bass as loud as the kick. Keep the recording, tune with it |
| blocks lost on the board | processing too slow, look at "slowest hop" |

**To find out about the gain:** from 15 dB on, the converter's input resistance is lower, which
together with the board's capacitors should cut the bass below about 50 Hz. That is calculated
from schematic and datasheet, not measured, so automatic gain stops at 12 dB. To check: play the
same track with 12 and with 15 dB (`+` on the serial port) and compare the 31-63 Hz column.

## Measured on a board

2026-12-30, one board next to a speaker, steps 2 and 3, 45 s each, gain 12 dB:

- **All 11 good:** five synthetic beats (100-140 BPM) and the six real tracks. 100 % of the beats on
  time, at most 0.24 BPM off, offset -2 to +25 ms, locked after 5 to 6 s. `Mother` followed a
  track of the same tempo and kept its lock; started fresh on the recording it needs 9 s.
- **`Say Yaah`**, weak on the desktop, was right too, in this one 45 s passage.
- **Microphones:** both work and are equal within 0.2 dB with music. Loudest peak -22 dBFS, so
  22 dB left before clipping, and 12 dB more when the gain goes down to 0.
- **Bass:** arrives well. 31-63 Hz is only 0 to 3 dB below 500 Hz, speaker and room included.
  12 against 15 dB gain was not compared.
- **Kicks heard one by one** are less reliable than the grid: up to 24 % false, in `Roman d'Amour`
  73 %. Designs should follow the grid.
- **Processing:** no block lost, but the tempo update takes 15 ms in one piece four times per
  second, two blocks long. The columns above count samples and do not show that delay. Spread
  it over several blocks before it goes into the eyes.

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
packet.h             frames on the USB port
mic_test.py          play, record, evaluate, desktop tests (needs uv and ffmpeg; play needs a Mac)
host/                desktop build of the detector, synthetic techno
```
