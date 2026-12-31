# Microphone test: can the displays follow techno?

Status 2026-12-30: works with the displays mounted in the cat, at moderate volume, see
[Measured on a board](#measured-on-a-board). **Not tried yet:** real volume at the DJ booth.

**Where it has to work:** both displays are permanently mounted in the cat, and the cat sits at the
DJ booth directly above the subwoofer. The test setup imitates that: the cat leans directly against
the speaker, the display in front of the woofer. So expect strong bass and vibration.

The same detection is part of the eyes, as the style [`bpm`](../../README.md#music-view). This
test firmware is for recording and measuring.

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

**6. Missing kick, drops and the count 1-32.** Plays four labelled tracks from the start and compares.
Needs `recordings/raveform_labels.json`, see below:

```bash
uv run tools/mic_test/mic_test.py play --labelled 4 --start 0 --seconds 300 --label head
```

On the display: the big number is the count (gray while the 1 is a guess), the ring shows the same
as 32 dots. `NO KICK` counts the beats, the bar below it is full after 8 bars. When the kick is
back: `DROP` for four seconds after 20 beats or more, otherwise `KICK` for one.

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

## Missing kick, drops and the count 1-32

`song_structure.cpp` sits on top of the beat detector and hears only the past.

- **No kick:** reported after three beats without one, as `gone`. Fill, pause or break? At that
  moment nobody can know, and even by ear gaps of the same length were called one or the other. So
  there is only this one message, and `depth` grows from 0 to 1 over 8 bars.
- **Is there a kick?** In every beat, how strong the bass hit is and how much it has the usual shape
  (70 : 30). Strength alone took quiet kicks for missing ones, and off-beat basses for kicks.
  A kick that is always weaker at this place of the bar counts as there. The usual kick is the
  median of the last 16: single loud hits must not make all others look weak.
- **Turned down:** if all bands fall by the same amount and the bass still has the shape of the kick,
  it was the volume. Highs that vanish in the noise do not count. Compared with the 4 beats before and
  with those 8 beats earlier (turned down slowly), again and again in the first 16 beats of a gap.
- **Music off:** more than 30 dB below usual. No message, and after 8 beats it starts over, the tempo
  included.
- **Back:** with the length of the gap; from 20 beats on it is called a drop. Mostly 0.3 to 0.4
  beats (0.2 s) after the first kick, one beat later if that is weak and off the 8-beat grid.
- **Count:** changes in level over 1, 2, 4 and 8 beats vote for a place in the phrase of 32.
  Without a kick an own clock goes on, because the beat grid gets pulled away by basses and
  chords. The 1 only moves when another place is clearly better; otherwise every new sound
  restarts the count.

Measured with 50 tracks (120-130 BPM), 24 of them by other artists and held back from tuning:

| | gaps found | false | drops | false | 1 known | right when known | jumps |
|-|------------|-------|-------|-------|---------|------------------|-------|
| 26 tracks for tuning (180 min) | 135 of 142 | 3 | 61 of 63 | 0 | 84 % | 92 % | 53 |
| the same, as heard in the cat | 132 of 142 | 2 | 58 of 63 | 0 | 83 % | 89 % | 59 |
| **24 held back** (169 min) | **101 of 104** | **7** | **47 of 48** | **1** | **77 %** | **94 %** | **80** |
| **held back, as heard in the cat** | **92 of 104** | **3** | **38 of 48** | **0** | **71 %** | **89 %** | **78** |
| held back, club noise | 100 of 104 | 13 | 48 of 48 | 2 | 77 % | 89 % | 67 |
| held back, 96-102 BPM | 93 of 99 | 27 | 40 of 48 | 4 | 72 % | 90 % | 92 |
| held back, 132-141 BPM | 102 of 105 | 8 | 47 of 48 | 1 | 76 % | 92 % | 80 |

The two rows with other tempos are from before the change for quiet music (below).

- **gaps:** six or more beats without a kick. Whether there is one says the file itself, looked at as
  a whole (`kick_levels` in `host/labels.py`), so this is no independent label. **false:** reported
  as missing while the kick went on. **drops** are the labelled ones, from one beat before to
  eight beats after. **jumps:** how often the count did not just go on.
- **"As heard in the cat"** (`cat`) is simulated: the path of speaker, head and microphone from the
  measurements below, some reverb and noise. For the four recorded tracks the kick levels agree
  with the real recordings (correlation 0.88 to 0.99).
- One held back track, `Unknown Touch Two`, led to the rules about weaker kicks and about the median.
  So the held back numbers are not quite untouched.
- **Drops missed in the cat:** in the simulated sound some basses in a gap are as strong as a kick, so
  it counts as back too early. It is close: 35 to 41 of the 48 are found when only the simulated
  reverb and noise differ.
- **By ear:** 15 places that had been reported as breaks. In two of them the kick went on; both are
  no longer reported.
- **Quiet music** and turning the volume down: [below](#quiet-music).
- **Not heard:** drops without a gap before them, where only more sounds come in.
- **Finding the 1** takes about a minute on an unknown track. In a mix it should go on across the
  tracks; not tested.

```bash
uv run tools/mic_test/mic_test.py labels --conditions clean,cat,club     # --tracks for each one
```

### With the microphones in the cat

2026-12-30 and 31, cat leaning against the speaker, display in front of the woofer, gain 12 dB: the
first five minutes of five held back tracks and a part of one again. All six recordings replayed
with the present version on the desktop:

- **24 of 24 gaps, none false; 10 of 10 drops, none false**, all within 0.3 beats. The recordings also
  helped to choose the threshold, so this is no independent test.
- **Live, version before the median:** `Unknown Touch Two` had 24 false `NO KICK` in five minutes and
  missed its drop. On the same recording the present version has none and finds it.
- During `Rave` the volume was turned down by 6 dB. The first version then heard no kick for the
  last 40 s, the present one does.
- The beat grid was right in all: 99 to 100 % on time. Peaks at least 23 dB below full scale.
- **Weak:** the count. In `Rave` the 1 is known 1 to 10 % of the time, from the file as well; in `Dusty`
  it is right only 70 % when known.
- **Live with the present version:** `Ocean Drive`, five minutes, held back and not used for any
  threshold. All 4 gaps, all 3 drops (0.4 beats after the first kick), nothing false, the count
  known 69 % of the time and then always right, 1 jump. Only one track so far.
- Recordings made before 23:30 that day can begin with seconds of silence too much (fixed).

### Quiet music

Until 2026-12-31 the detector cut off everything below -85 dB (`SILENCE_DB`), but the microphones'
own noise is at -107 to -114 dB per band. Now it is -105 dB. Share of the beats with a kick for which a
missing kick was reported or no beat was known, six recordings from the cat and the 50 tracks as heard
there, made quieter on the desktop with real microphone noise added:

| Compared with the recordings | cat, before | cat, now | 50 tracks, before | 50 tracks, now |
|-|-|-|-|-|
| same volume | 4.6 % | 0.9 % | 0.4 % | 0.5 % |
| 10 dB quieter | 4.5 % | 0.9 % | 0.8 % | 2.5 % |
| 20 dB quieter | 8.8 % | 0.9 % | 72 % | 0.3 % |
| 30 dB quieter | 60 % | 0.9 % | 100 % | 0.4 % |
| turned down by 6 dB after a third | 54 % | 8 % | 38 % | 13 % |
| turned down by 10 dB | 62 % | 13 % | 48 % | 17 % |
| turned down by 15 dB | 74 % | 21 % | 55 % | 15 % |
| by 10 dB, slowly within 8 s | 72 % | 14 % | 47 % | 15 % |

- One gap of 27 in the recordings (`Rave`) is no longer found at the same volume.
- Microphone noise alone, up to 20 dB louder, gives no beat.
- **Not tried on a board yet**, and other sounds in the room (talking) are not in it.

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
packet.h             frames on the USB port
mic_test.py          play, record, evaluate, desktop tests (needs uv and ffmpeg; play needs a Mac)
host/                desktop build of the detectors, synthetic techno, comparison with labels

In the root of the repo, shared with the eyes; flash.sh copies them:
es7210.cpp/.h        microphone converter
beat_detector.cpp/.h tempo, beat grid, kick, band levels; no Arduino
song_structure.cpp/.h missing kick, drops, count 1-32; no Arduino
```
