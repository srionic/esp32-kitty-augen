# Uncanny Eyes on ESP32-S3 AMOLED

A port of the classic Adafruit "Uncanny Eyes" demo to the **Waveshare ESP32-S3-Touch-AMOLED-1.75** (1.75" round 466×466 CO5300 AMOLED, QSPI). Each board drives one eye. A pair shares the animation clock and touch gestures over ESP-NOW.

Inspired by [Adafruit's Uncanny Eyes](https://github.com/adafruit/Uncanny_Eyes/). The renderer is descended from the [TFT_eSPI example](https://github.com/Bodmer/TFT_eSPI/), but the TFT_eSPI dependency has been removed — this port uses [moononournation/Arduino_GFX](https://github.com/moononournation/Arduino_GFX) for the CO5300 QSPI panel.

This repository previously targeted two 1.28" GC9A01 TFTs driven by an ESP32-WROOM-32D plus a servo-driven skull jaw. That hardware path has been removed. See the git history up to commit [`4dedaa3`](https://github.com/) if you need the old code.

## Scope (v2a renderer + v2b async QSPI)

- Renders **one eye** per 466×466 AMOLED. The MAC address selects the side at boot. The renderer enlarges 240×240 and 320×320 designs by nearest neighbour. The `aurora` and `dragon_awakening` designs draw directly at 466×466.
- Autonomous eye motion, autoblink, eyelid tracking, autonomous iris scaling — all preserved from the original.
- **Runtime eye gallery:** six photorealistic 240² cat eyes baked in flash (`tools/gen_eye_gallery_bundles.py` → `eye_gallery_bundles.cpp`) and twenty-five computed designs. **Swipe** horizontally across the panel (CST9217) or send **`n`** on serial to cycle. Requires [SensorLib](https://github.com/lewisxhe/SensorLib) for touch (see prerequisites). No IMU, RTC, PMU, or audio.
- **v2b:** Pixels leave the MCU through a **second `spi_device_handle_t`** on `SPI2_HOST` (DMA queue + ping-pong buffers in `display_async.cpp`), while `Arduino_CO5300` / `Arduino_ESP32QSPI` keep the cold path (`setAddrWindow`, init, `fillScreen`, brightness). The library bus is opened for sharing (`is_shared_interface=true`). See `docs/superpowers/specs/2026-04-19-v2b-async-qspi-design.md`.
- **Frame rate** on the almond eyes is about 41 FPS. See [Performance](#performance) for the other measurements.

### v2b hardware verification (merge checklist)

| Item | Expected |
|------|-----------|
| `arduino-cli compile` (FQBN below) | clean |
| Serial after `display_begin()` | `qspi_async: init ok` |
| Panel | full-panel eye, motion/blink/iris as v2a |
| Serial `FPS=` | 41 with `cheshire_almond`, see [Performance](#performance) |

## Hardware

One per eye:

- [Waveshare ESP32-S3-Touch-AMOLED-1.75](https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm) — ESP32-S3R8 (8 MB PSRAM, 16 MB flash), CO5300 1.75" 466×466 AMOLED, USB-C.
- A USB-C cable for power and flashing.

No external wiring. Everything lives on the Waveshare board.

For a full pair of eyes you need two of these boards. Each board is flashed with the same firmware, compiled with either `EYE_SIDE_LEFT` or `EYE_SIDE_RIGHT` in `config.h`.

## Software prerequisites

- [`arduino-cli`](https://arduino.github.io/arduino-cli/) (works from VS Code / any terminal) — or the Arduino IDE 2.x GUI if you prefer.
- ESP32 core for Arduino, **≥ 3.3.5**. Install once:
  ```bash
  arduino-cli config add board_manager.additional_urls https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
  arduino-cli core update-index
  arduino-cli core install esp32:esp32
  ```
- [`GFX Library for Arduino`](https://github.com/moononournation/Arduino_GFX) by moononournation. Install once:
  ```bash
  arduino-cli lib install "GFX Library for Arduino"
  ```
- **SensorLib** (Lewis He) — CST9217 touch for on-panel style cycling. Install once:
  ```bash
  arduino-cli lib install "SensorLib"
  ```
  If SensorLib is missing, the sketch still compiles; touch is disabled and serial `n` remains.

## Build and flash

```bash
./flash_board1.sh      # first board on USB: compile, upload, serial monitor
./flash_board2.sh      # second board, in another terminal
./flash_ota.sh         # both boards over WiFi, see below
```

The scripts copy the sketch to `build/esp32-kitty-augen` before they compile, because `arduino-cli` wants the folder to be named like the main `.ino`; worktrees are not. The board options (FQBN) are in `flash_common.sh`. To compile only:

```bash
source ./flash_common.sh && stage_sketch && compile_sketch
```

> **Why an own partition table?** The binary (~2.8 MB) overflows the standard 1.31 MB app partition. `partitions.csv` has two app partitions of 6.25 MB: an update over WiFi is written into the unused one. `PartitionScheme=custom` takes the file from the sketch folder but knows no size limit, so `compile_sketch` passes it on. Until the end of December 2026 the project used `app3M_fat9M_16MB` (two of 3 MB), before that `huge_app` (only one). **The partitions only change when flashing over USB**, not with an update over WiFi. A board that still has the old ones takes at most 3 MB.

### Updates over WiFi

Set up once:

1. `cp wifi_secrets.example.h wifi_secrets.h` and fill in the network and a password for the updates. Git ignores the file. The flash scripts copy it from another worktree if the current one has none.
2. Set the router's 2.4 GHz band to a fixed channel and choose the same one in the [settings menu](#settings-menu) (default: `EYE_SYNC_CHANNEL` in `config.h`, 11). ESP-NOW and the network share one radio, so they need the same channel.
3. Flash both boards over USB once. This also changes the partitions.

After that `./flash_ota.sh` updates both boards while they are switched on at home (about a minute for both together, plus compiling); `./flash_ota.sh left` or `right` only one. No touch is needed. The boards show a bar during the transfer and then restart. They are `kitty-left.local` and `kitty-right.local`.

- **Away from home** nothing changes. The boards listen for the network for a quarter of a second once a minute, only on their own channel, so the pair sync goes on. Back at home they connect by themselves within about a minute.
- **An interrupted update** leaves the old firmware running.
- **Broken firmware** is undone: if the new one crashes, is switched off or does not reach the network within two minutes after its first start, the board returns to the previous one.
- **USB is still needed** for the full serial log (the frame rate also comes over WiFi, see [Performance](#performance)), and after flashing a branch without these updates. Flashing such a branch over USB also brings back the old partitions.

Expected serial output at 115200:

```
uncanny-eyes: boot
initEyes: runtime gallery v1
eye_gallery: start cheshire_almond
uncanny-eyes: display_begin()
qspi_async: init ok
eye_gallery: touch ok CST9217
uncanny-eyes: running
FPS=41.4 eye=cheshire_almond slowest=25.5ms
...
```

A line appears every 5 seconds with the frame rate and the slowest single frame of that interval. The interval starts over when the eye changes.

The eye fills the full 466×466 AMOLED (the panel's own round mask trims the corners).

> **Tip:** the Waveshare's USB serial port enumerates under different `/dev/cu.usbmodemXXXX` names across reboots; re-query `arduino-cli board list` if upload fails with "port busy or doesn't exist."

## Simulator (both eyes on the desktop, no flashing)

```bash
brew install sdl2      # once
make -C sim run
```

Shows both displays at true scale in the cat head they are built into. It compiles the **unmodified firmware sources** (renderer, animation, gallery, gestures, pair sync) against small Arduino/ESP-IDF stand-ins in `sim/shim/`, and runs each board as its own process with its own MAC, linked by a simulated ESP-NOW radio. After a code change, quit and run the command again; only changed files are rebuilt.

| Input | Effect |
|-------|--------|
| `←` / `→` | Previous / next eye |
| Mouse drag on a display | Swipe through the middle to change the eye. Anything else touches the picture, see [What touch does](#what-touch-does) |
| `alt` + mouse drag | A second finger opposite the first one, to pinch and twist |
| `↑` / `↓` | Flick the right edge of `plasma`, `dmt`, `aurora`, `laser`, `vinyl`, `sticker`, `trippy`, `disco_grin`, `cat_tunnel` or `kitties` under the mouse |
| `v` | View: head, eyes close-up, photo, both panels, raw panel orientation |
| `a` | Ambient light: room, dusk, night |
| `n` | Serial `n` to the board under the mouse |
| `1` / `2` | Reset left / right board |
| Mouse held still for 3 s | [Settings menu](#settings-menu) |
| `o` | Demo on / off, see `BEAT-MODUS` in the [settings menu](#settings-menu) |
| `c` | [Beat overlay](#beat-overlay) on the left eye, the right eye, off. Like `o` it can take some seconds |
| `b` | Made-up music: a full break at once, as after 32 beats without a kick. It lasts until `d` or `k` |
| `d` | Made-up music: a drop at once, as after 32 beats without a kick. It lights up only if the last one was 5 s ago, within 2 s nothing happens. The kick goes on after it |
| `k` | Made-up music: kick off / on, from the next beat. After 14 beats or more without it, switching it on is a drop. The pauses that come by themselves stop |
| `m` | Made-up music: to two beats before the next kick pause or drop that comes by itself |
| `l` | Radio link off/on (sync fallback, re-sync) |
| `w` | Home network on channel 11, on channel 6, none; only for the status in the menu |
| `f` | Board speed / uncapped |
| `s` | Save `sim/eyesim.bmp` |
| `h` | Show / hide the help overlay |
| `q` | Quit |

Serial output of both boards appears in the terminal, prefixed `[L]` / `[R]`. Options go through `ARGS`, for example `make -C sim run ARGS="--fps 17"`. Scripted runs without a window:

```bash
SDL_VIDEODRIVER=dummy make -C sim run ARGS='--exec "wait 1500; swipe L right; light night; shot /tmp/eyes.bmp; quit"'
```

`make -C sim run SAN=1` adds address/UB sanitizers, which catch out-of-bounds reads in eye assets.

**The head:** both head views use the same frontal geometry, traced from a photo and corrected for perspective.

- `head` / `eyes`: drawn at run time (`sim/head_art.cpp`), sharp at any size. The mirror mosaic reflects a made-up neutral room and follows the ambient light.
- `photo`: `sim/assets/head_photo.bmp`, the photo rectified, with lighting and most reflections removed.

`python3 sim/assets/make_head.py PHOTO.jpg` regenerates `sim/head_geometry.h` and the photo from the outlines and camera angles stored in that script. `kLitRatio` in `sim/main.cpp` (lit area / glass diameter) assumes a 47 mm glass and should be corrected once measured. Paint colors are averages from the photo and the ambient light levels are chosen by eye. Display light is added on top of the glass, and panel pixels are averaged in linear light as they blend at viewing distance.

**Colors:** the AMOLED looks brighter and more saturated than the same values on a monitor. All views except raw imitate this with `kPanelGlow`, `kPanelSaturation` and `kPanelToSrgb` in `sim/main.cpp`. These are estimates; correct them if the simulator and the real eyes differ.

**Still needs real hardware:** `display.ino`, `display_async.cpp` (QSPI/DMA) and `wifi_ota.cpp` are replaced, the real touch controller and radio are not modelled, and the frame rate is a fixed setting (default 22 FPS), so the simulator says nothing about performance, flash size or RAM. If the firmware starts using a new Arduino or ESP-IDF function, the simulator build fails until it is added to `sim/shim/`.

## Picking left vs. right eye

Edit `config.h`:

```c
#define EYE_SIDE       EYE_SIDE_LEFT   // or EYE_SIDE_RIGHT
```

This controls two things: the eyelid-map mirror direction (so the caruncle ends up on the nose side), and a small ±4 px X-offset so a pair of boards looks convergently fixated.

### Display orientation

`config.h:DISPLAY_ROTATE_CCW90` (default `1`) rotates the rendered eye and
touch input 90° CCW from the panel's native orientation, for skull
mounting where the panel sits sideways. Set to `0` for native orientation.
Both boards must use the same value.

## Settings menu

Hidden: keep a finger still on either eye for **3 seconds**. The menu then covers both eyes, the left one shows `ALLGEMEIN`, the right one `AUDIO`. **SPEICHERN** on either of them saves the values on both boards and closes the menu. After 30 seconds without a touch it closes without saving: the changes then stay until the next start.

| Left, `ALLGEMEIN` | Values |
|-------|--------|
| `HELLIGKEIT` | Brightness, 2 to 100 % (default 100 %) |
| `AUTOM. WECHSEL` | Shows another eye, picked at random, automatically: off, or after 15 s to 30 min (default 2 min). Every touch on either eye starts the time over, also turning a picture |
| `WLAN-KANAL` | 1 to 13, for the pair sync and the updates over WiFi. Both eyes change together about 1.5 seconds after the last tap |

Below that is the status: the home network (signal, or on which channel it is instead), the signal of the other eye, and the frame rate of the left eye before the menu was opened. While the menu is open, the left board searches for the network on all channels every few seconds.

| Right, `AUDIO` | Values |
|-------|--------|
| `BEAT-MODUS` | Whether the eyes [move to the music](#moving-to-the-music): `AN` (default), `AUS`, or `DEMO`: without any music, every style loops through beat (10 s), break (6 s) and drop. `bpm` works in any case |
| `BEAT-ANZEIGE` | Shows [count, pauses and drops](#beat-overlay) on top of the eye: `AUS` (default), `LINKS` or `RECHTS` for the display that shows it |
| Box | Tempo and microphone level (-60 to 0 dB, red = too loud) of this board. A tap closes the menu, without saving, and shows [`bpm`](#music-view) on both eyes; swipe to leave it |

If a board does not hear the other one, its title becomes a button that switches between the two pages.

Changes apply to both eyes. The channel is saved (NVS) as soon as it is used, the rest with `SPEICHERN`; both survive switching off and updates. Each change gets a higher revision number and the higher one wins, so an eye that restarts alone takes over the values of the other one. **If one eye missed a channel change** (`2. AUGE FEHLT`), open the menu there and set the same channel. A new channel also needs to match the router, otherwise updates over WiFi stop working. Do not change it in the first two minutes after an update, before the board has reached the network: it would go back to the old firmware.

The defaults are in `config.h` (`DISPLAY_BRIGHTNESS`, `EYE_AUTO_CHANGE_S`, `EYE_MUSIC_DANCE`, `EYE_BEAT_OVERLAY`, `EYE_SYNC_CHANNEL`) and only count until something is saved. The values to choose from are in `settings.cpp`, the layout in `menu.cpp`. Ideas for more entries: [docs/menu-ideas.md](docs/menu-ideas.md).

## Eye gallery (runtime, default firmware)

**[All eyes with picture, frame rate and flash use](docs/eye-styles.md)**

The main sketch links the styles listed in **`SPECS`** in `tools/gen_eye_gallery_bundles.py`, in that order; the first one is shown at startup. Styles that are not in the firmware are listed there commented out. After a change, flash both boards: they synchronize the style by its position in the list. Tables that several styles have in common are stored once. Regenerate after edits:

```bash
python3 tools/gen_eye_gallery_bundles.py
```

Then compile as usual. The default set uses **42% of the app partition** with updates over WiFi (about 3.6 MB of 6.25 MB left). Another photorealistic color costs 65–100 KB, a classic style 130–190 KB. If that gets too tight, enlarge the app partitions in `partitions.csv`; the `spiffs` partition (3.4 MB) is not used.

### Photorealistic cat eyes

`tools/render_eyes.py` computes these eyes. There are no painted reflections, because the glass of the displays has real ones. There are three kinds:

- **Almond** (`cheshire_almond`, `amber_almond`, `emerald_almond`, `ember_almond`): like full, but the lids continue the outline painted on the head, separately for the left and the right eye. The upper lid moves parallel to it and sinks when the cat looks down. The outline comes from `sim/head_geometry.h`, so it only fits if the displays sit straight.
- **Full** (`cheshire_full`, `amber_full`, `emerald_full`, `ember_full`): the painted shape on the head is the eye, the display shows only its iris and pupil. Filled to the edge, with a slit pupil that slowly narrows and widens; lids only for blinking. The pupil size is synchronized between the boards.
- **Grim** (`cheshire`, `amber`; not in the firmware, commented out in `SPECS`, together 238 KB): a complete eye inside the display, with a slanted upper lid.

```bash
uv run tools/render_eyes.py                  # masters + data/*Eye.h
python3 tools/gen_eye_gallery_bundles.py     # link them
```

- `assets/eyes/iris_*.png`: high-resolution masters (3072×512) of the five iris colors, unrolled around the pupil.
- `assets/eyes/eye_*.png`: all 18 designs as finished 932×932 images, also the ones not in the firmware.
- **To add a design:** enter kind and color in `FIRMWARE` in the script, then add the new header to `SPECS`. `twotone` additionally needs one iris table per side; the glowing pupil of `shine` exists only as an image so far.
- **To change the pupil:** `pupil` in `KINDS` sets the narrowest and widest size.
- **To change the resolution:** set `FW_RES` (240 now, the panel has 466). Above about 256 the 16-bit polar table gets too coarse and needs a larger format in the renderer. Higher resolution costs flash and frame rate.

These eyes use four renderer options in `EyeRuntime`: `sclera = nullptr` (black around the iris and in the pupil), `lid_shade` (soft shadow below the upper lid), `full_disc` (lid maps only for blinking, synchronized pupil) and `lid_curves` (lid edges per column and side instead of lid maps, only 2 KB).

### AMOLED demos

**Swipe left across the middle of either display** from the startup eye. Each swipe advances both eyes one step down the table. Swipe right to go back. To stay on a design, set `AUTOM. WECHSEL` to `AUS` in the [settings menu](#settings-menu).

| Left swipes | Design | Source pixels per eye | Motion |
|---:|---|---|---|
| 1 | Music view (`bpm`) | 466×466 | No eye: what the microphones hear, see [below](#music-view). |
| 2 | Plasma Reactor (`plasma`) | 320×320 | Touch to gather arcs under one or two fingertips. Drag to draw a glowing trail. |
| 3 | DMT Dimension (`dmt`) | 320×320 | Touch to unfold a six-petalled tunnel. Drag to bend it. The shape relaxes on release. |
| 4 | Storm in a Bottle (`storm`) | 320×320 | Lightning crosses the inner rims with a 240 ms delay. The leading eye alternates. Touch to attract it. |
| 5 | Dragon Awakening (`dragon_awakening`) | 466×466 | Molten fibres stretch with the slit pupil. The eye follows the gaze and blinks. It looks at a finger. |
| 6 | Liquid Chrome (`liquid_chrome`) | 320×320 | Twelve drops split and merge, reflecting a studio of orange and blue lights. Wipe through the metal. |
| 7 | Aurora (`aurora`) | 466×466 | Mirrored ribbons turn into petals and a cat pupil. Turn the rim to spin them. |

On designs that react to the finger, change the eye with a short, straight stroke to the side: one finger, at least 4.5 mm, lifted within 0.6 seconds, up to about 34 degrees off the horizontal. Only the top and bottom centimeter of the display do not count. To interact along the same path, stay on the glass longer, go back and forth or use two fingers. The other eye mirrors the gesture unless you touch it too. Holding one finger still for three seconds opens the settings menu.

Run `make -C sim show` to preview Plasma to Liquid Chrome in sequence, or `make -C sim aurora` to skip to Aurora. The simulator uses a preset frame rate. Read the serial `FPS=` line on a board to measure actual performance.

`fx_show.cpp` uses the FX scratch buffer for the active scene. Regenerate its material and projection tables with `uv run tools/make_show.py` after changing their formulas. The tables are checked in, so ordinary builds only need the Arduino toolchain. `make -C sim SAN=1 check-show` checks the swipe order and compares the two scan directions on both eyes.

### Music view

`bpm` shows what the two microphones hear. **One swipe left from the startup eye.** It never comes up by itself, and it stays until somebody swipes on.

- **Big number and ring:** the beat within the phrase, 1 to 32. Gray while the 1 is only a guess; finding it takes about a minute.
- **`NO KICK`** with the number of beats since the kick went away; the bar is full after 32 beats. When the kick comes back: `DROP` after 20 beats or more, else a short `KICK`.
- **Dots:** `BEAT` is the predicted grid, `KICK` what was heard.
- **Below:** tempo, four bands from bass to highs, level of both microphones and their gain. `TOO LOUD` means that they clip.

Every board listens for itself, all the time and also with other styles, so the two numbers can differ. The detection is `beat_detector.cpp` and `song_structure.cpp`, `music.cpp` runs it in the background; how good it is and how to test it: [tools/mic_test](tools/mic_test/README.md). `MUSIC_ENABLE 0` in `config.h` leaves the microphones off. The simulator invents music at 126 BPM.

### Beat overlay

For checking the beat detection while any other eye is shown. `BEAT-ANZEIGE` in the [settings menu](#settings-menu) puts a small box on one of the displays; serial `c` goes from off to left to right.

- **Number:** the beat within the phrase, 1 to 32. Gray while the 1 is only a guess, `--` without music.
- **`PAUSE`** with the number of beats since the kick went away; the bar is full after 32.
- **`DROP`** for four seconds when the kick comes back after 14 beats or more, with the length of the pause. After a shorter one `KICK` for 1.5 seconds. Otherwise the tempo.

It shows what the eyes move to, so on the right display it is what the left one heard, and in `DEMO` the demo. It also works with `BEAT-MODUS` on `AUS`, but not in a build with `MUSIC_DANCE 0`. `bpm` never has it. The threshold for a drop is that of the movements; `bpm` only writes `DROP` from 20 beats on.

### Moving to the music

All eyes except `bpm` follow what the microphones hear (`dance.cpp`). Without music they look and move as if there were no microphones.

| In the music | What the eyes do |
|---|---|
| Every beat | A small pulse of size and pupil, never of brightness (except `ping_pong`) |
| The 1 of every bar | A stronger pulse, computed designs move on faster for a moment, and the gaze goes to its next place, where it stays for the bar |
| Bars 4 and 8 of the phrase | A step on each of the four beats: once around; left, right, middle, eyes shut. They open on the 1. Every second phrase is mirrored |
| No kick | The pulse stops after three beats. Then everything gets slower and darker, a little at first, a lot from 16 beats on. A touch ends that for six seconds |
| Kick back after 3 to 6 beats | A fill: only the pulse goes on |
| Kick back after 7 to 13 beats | A small drop: the same as below, but less of it, the more the longer the kick was missing (50 % after 8 beats, 80 % after 13). Meant for gaps from 8 beats on, but their length is sometimes measured too short |
| **Drop:** kick back after 14 beats or more | Lights up once, zooms in and moves strongly, each style in its own way; strong pulses for eight beats. This is the most there is |

**Real eyes** (photorealistic, `glitch_almond`, `dragon_awakening`) also look sleepy without a kick: the lids sink to about two thirds, they never close, not even to blink. The other styles have no lids.

At the drop, the pupil of the baked cat eyes (`cheshire_almond`, `amber_almond`, `emerald_almond`, `ember_almond`) snaps shut and bursts open. A white-hot front runs out of it, followed by neon waves in the eye's own colors, while the fibers whirl around (`startBurst()` in `eye_functions.cpp`). `glitch_almond` is torn to pieces in neon colors.

What a style does by itself, made from its own shapes (`FxFrame::calm`, `hit`, `drop_s`):

| Style | No kick | Drop |
|---|---|---|
| `disco` | The ball stops, the club gets dark, single tiles twinkle | All tiles light up once, then the ball whirls around, white with neon dots, and rolls out |
| `laser` | Slower, darker | Pushed hard: four and a half turns in three seconds. At full speed the beams melt into a wheel of neon light, then they come back one by one |
| `tunnel` | Slower, darker | Hyperspeed: frames and gaps glow in neon and race past for three seconds |
| `hypno` | Slower, darker | The spiral blazes in white and yellow and spins fast, pink and blue, until it has rolled out |
| `vinyl` | The record almost stops | Two extra turns |
| `sticker` | Slower, darker | A hard push of four turns, under a white strobe over the whole display |
| `disco_grin` | Slower, darker | The cat tears its mouth open at once, the ball in it lights up, and all of it spins like a scratched record |
| `cat_tunnel` | Slower, darker | Hyperspeed through three neon cats |
| `acid` | Slower, darker | Stirred hard: everything winds up to a neon spiral, then calms down |
| `symbols` | Slower, darker | The symbol jumps at you, white, and a shock wave of neon rings races out of it |
| `trippy`, `kitties` | Slower, darker | A swirl; `trippy` melts too |
| `storm` | Only clouds, no lightning | Three big bolts in both eyes at once, all clouds light up |
| `plasma` | Slower, darker | The core swells to a big white ball and sends out its shock front |
| `dragon_awakening` | Sleepy | The slit snaps shut to a line and a wave of fire runs out of it |
| `kaleido` | Slower, darker | All of it in neon colors, a push whirls it and the pieces tumble through all patterns |
| `dmt` | Slower, darker | A jump to full speed, with a white light from the depth |
| `liquid_chrome` | Slower, darker | The metal bursts, flies apart and flows together again |

#### Eyes made for the count

Five styles know where they are in the phrase of 32 beats (`FxFrame::count`), so their figures arrive on the beat and both eyes agree. Without music the count goes on quietly by itself.

| Style | Beat | 4 beats | 8 beats | 16 beats | Drop |
|---|---|---|---|---|---|
| `equalizer` | The bass shoots up, the push runs on to the highs | A quarter turn | Next colors | Turns the other way | All LEDs white, then neon rings race outwards |
| `alice_vortex` | A jolt forwards | The hole opens on the 1 | The twist swings over and back | Turns the other way | The tiles smear into a neon spiral |
| `event_horizon` | The hole swells | A wave of light runs out on the 1 | The disk tilts around | Gold, then violet | The hole collapses and explodes with a shock front, then grows again. Before that, in the break, it eats most of the disk |
| `ping_pong` | One flash | Both eyes on the 1, then left, right, left; in the next bar right, left, right | Next shape | | Both stay lit, neon rings race out of them |
| `scope` | A wave kicks out from the middle | Strongest on the 1 | Level, tilted, doubled and mirrored, tilted the other way | Green, then cyan | Bursts into five neon lines that find together again |

After a small drop they do less of the same; in `alice_vortex` the tiles then stay and only glow in neon.

In the last bar of a phrase all of them build up tension and let go on the 1. `make -C sim beats` starts the simulator in the demo, on `scope`; `←` shows the others.

`ping_pong` is the one style that gets brighter on the beat. That is one flash per beat for both eyes together, at most 2.5 per second at 152 BPM, the fastest tempo that is recognized, and never two within 350 ms.

The level of the bands (`stage_levels()`) comes from each eye's own microphones: it only sets sizes, so small differences do not matter. Everything else follows the left eye.

All others, and most of these too, get their own colors as neon at the drop: brighter, and white where there is no more room (`stage_line()`).

**Small drops** (`Dance::force_of()`, `FxFrame::force`) turn less far, light up less and swell less. `disco` and `tunnel` show all of their neon, but not for as long, because half the neon would flicker. `acid`, `disco_grin` and `sticker` do not whirl around several times: the first two swing out and back, the sticker turns once and has no strobe. A small one within five seconds after another drop only gives the zoom and the stronger pulses. A gap below seven beats makes none, and one below three is not noticed at all.

**In step with the bars.** What a style does by itself now and then lands on the 1 of a bar, so it fits the phrases of the music:

| Style | Every beat or bar (4 beats) | Every 8 beats | Every 16 beats | Every 32 beats |
|---|---|---|---|---|
| `glitch_almond` | | Short burst of errors | | Longer burst through beats 31 and 32 |
| `disco` | Spots change their color on the 1 | | The spots sweep once, some in 32 | |
| `laser` | The fan opens on the 1, closes until the next one, and its colors move on | | | |
| `tunnel` | One frame per beat | New shape | | Twists one way and back |
| `hypno` | The center swells every 2 beats | Runs backwards for so long, once in 32 | | |
| `symbols` | | Flips, the next symbol lands on the 1 | | |
| `kaleido` | | | The pieces tumble into another pattern | |
| `vinyl` | One turn per bar | | Scratched for a bar, back and forth on each beat | |
| `sticker` | A star on the 1; turns start on beat 4 and end on a 1 | | | |
| `trippy` | | New pupils | A twist or only the grin, in turn | |
| `disco_grin` | Rocks once per bar | | | Pulls on beats 9, 11 and 13, the ball is free from 17 to 27, then it bites shut |
| `cat_tunnel` | | | The next cat | |
| `kitties` | One ring per beat, heads lean on 2 and 4 | | | A swirl or only the grins, in turn |
| `aurora` | | | New shape | |
| `liquid_chrome` | | Leaps apart a little | | |
| `dragon_awakening` | | The slit opens and closes | The fire flares up | |
| `storm` | Lightning on the 1, in turns left and right, the other eye half a beat later | | | |
| `dmt` | | | The tunnel bends to one side and back | |
| `plasma` | | | The core sends out its shock front | |

The baked cat eyes only have the gaze, pupil and lids from the table at the top, and `acid` just flows with the tempo: more would look restless.

There are two clocks for this, both the same on both eyes. `FxFrame::song` is the musical time: 500 ms per beat whatever the tempo, and a phrase begins at every multiple of 16 s, so `song % 4000 == 0` is the 1 of every second bar (`landing()`, `stepped()` and `planned()` in `fx_eyes.cpp`). After a break, or when the 1 turns out to be somewhere else, it hurries or waits until it fits again; after a drop that takes up to 11 beats, hidden in the rush. `FxFrame::t` is for everything that flows. It also goes with the tempo, but only keeps in step with the single bar, so use periods of 500, 1000 or 2000 ms there. Without music both simply run on, as at 120 BPM.

Until the 1 of the phrase is known (about a minute), the gaze only goes from side to side, bar by bar.

**The left eye leads.** It sends the beat, the missing kick, the drop and the clock of the designs (`EYE_SYNC_TYPE_MUSIC`), so both eyes do the same. If the right eye hears nothing from it for 1.5 s, it uses its own microphones.

**Flash limit:** a drop, small or not, lights up once, and not again within five seconds. Some designs would flash too often if they sped up at a drop, so `speed_of()` in `stage.cpp` holds them back. `make -C sim check-dance` renders every eye through eight drops and seven fills of 4 beats and small drops after 8 beats, counts the changes of light and fails above three flashes per second. It also checks that both clocks are in step with the beat. `SIM_BPM=150` plays faster music, for the simulator too. Run it after every change to a design or to the choreography; it takes about three minutes.

`BEAT-MODUS` in the [settings menu](#settings-menu) switches all this off and on, `EYE_MUSIC_DANCE` in `config.h` sets how it starts. **Demo without music:** set `BEAT-MODUS` to `DEMO`, send `d` over serial, or run `make -C sim demo`. `MUSIC_DANCE 0` leaves the code out. In the simulator, `b` starts a full break and `d` makes a drop, both at once, `k` switches the kick off and on, `m` skips to the next pause (4, 8 or 32 beats) or its end. Not yet tried on a board.

### Computed eyes

The computed designs follow the baked eyes in the gallery. They use the shared clock in `fx_eyes.cpp`.

| Name | What it does |
|------|--------------|
| `glitch_almond` | Neon cat eye on a bad video connection, with the pointed pupil and the lids of the almond eyes (the upper one a little higher): follows the shared gaze, blinks like an old TV being switched off, now and then a burst of errors |
| `disco` | Mirror ball; every tile reflects moving spotlights |
| `laser` | Fan of beams that opens, closes and turns; the beams leave light behind that fades, so movement gets smeared (`kTrailMs` sets how long, `kTrailGlow` how bright); can be turned by touch |
| `tunnel` | Flight through frames that change shape |
| `hypno` | Spirals that turn against each other and change direction |
| `grin` | Cheshire grin: the fur stripes fade away, now and then it laughs (not in the firmware, commented out in `FX`) |
| `symbols` | Heart, X, star, smiley, flipping like a coin; can be turned and flipped |
| `kaleido` | Kaleidoscope with twelve mirrored wedges |
| `vinyl` | Record at 33 rpm with the Grinsekatze sticker as its label: the logo on glitter foil; sometimes someone scratches; can be turned by touch |
| `acid` | Flowing acid colors |
| `sticker` | The whole Grinsekatze logo on glitter foil: turns up to about three times to either side, stops upright, sideways, upside down or at any angle, winks once and goes on; each turn is random anew: both displays the same way, or mirrored; can be turned by touch |
| `sticker_black` | The same on black, only the grin glitters (not in the firmware, commented out in `FX`) |
| `trippy` | The logo as a neon sign in changing colors: it melts and ripples, the outline echoes outward, the pupils change shape (slit, star, disk, heart, X). Every 12 seconds something bigger, in turn: a swirl, or the cat fades until only eyes and grin are left. A finger stirs it |
| `disco_grin` | The cat of the sticker with a mirror ball in its mouth, its tiles look like teeth. Every 24 seconds it tears the mouth open, further with every jerk, until only the ball is left and turns for about 8 seconds; then the mouth snaps shut and the cat winks. Colored stars twinkle around it; can be turned by touch |
| `cat_tunnel` | Endless dive into the eye of the Grinsekatze: in the pupil sits the next cat in another color, and so on. The grins glitter like that of `sticker`; the eyes have the iris of `amber_almond` in dark anthracite (`kIrisLight` sets how dark). Seven seconds from cat to cat, straight ahead at a steady speed. The left display dives into the left eye, the right one into the right eye; turns only by touch |
| `kitties` | About a hundred small cats, filled with neon colors and with the faces cut out, stream out of a pointed slit pupil in rings of the same shape and grow on the way, without end, in two rainbow arms. Neighboring rings turn against each other, the heads sway, single cats wink, some have hearts or crosses for eyes, and all close their eyes when the big eye blinks: a black lid comes down from above, a bit slower than for the other eyes. Every 14 seconds something bigger, in turn: a swirl, or the cats fade ring by ring while their eyes and grins light up. A finger turns them around the pupil |
| `equalizer` | The sound as 48 bars of LEDs around the pupil, bass on one side, highs on the other. Peaks stay a moment. Made for music, see [Eyes made for the count](#eyes-made-for-the-count) |
| `alice_vortex` | Endless twisted chessboard that falls into the pupil; the two eyes twist against each other |
| `event_horizon` | A black hole in a tilted glowing disk; the streaks move faster the closer they are |
| `ping_pong` | Flashes that jump from eye to eye. Without music a glowing ball goes to and fro between them |
| `scope` | Green line of an oscilloscope with an echo, bent by the four frequency bands |
| `aurora` | Mirrored cyan and pink ribbons unfold into a five-petal rosette and a green and violet cat eye over a 24-second loop. Turn either display by touch. |

`fx_aurora.cpp` rasterizes antialiased filaments and stars at native resolution in strips of 12 lines, one strip per core. Only the diffuse glow uses a coarser grid, sampled every eight pixels. The two layers share an RGB565 mixing table. Everything fits in the existing FX scratch buffer.

Every frame is a function of the gaze and of `eye_sync_clock_ms()`, a clock that both boards share. **To add a design:** write a begin function (once per frame) and a pixel function (integers and table lookups only, it runs about 45,000 times per frame), add an `FxId`, a `case` in `fx_begin_frame()` and an entry in `k_designs`, and add a line to `FX` in `tools/gen_eye_gallery_bundles.py`.

### What touch does

There is no pressure sensor, so "resting" means time: effects are at their full strength after about 1.5 seconds, before the menu opens at 3.

| Design | Moving | Resting, then lifting | Tapping |
|---|---|---|---|
| `cheshire_almond`, `amber_almond`, `emerald_almond`, `ember_almond`, `glitch_almond` | The pupil follows the finger, the other eye squints at it across the nose | Pupils become slits, then open wide | Blinks |
| `liquid_chrome` | Drags the metal along like a liquid, with vortices. Two fingers pull it apart | Draws all drops together, then they splash away | |
| `acid` | Wipes through the colors like through a liquid | Sinks in and makes rings | |
| `storm` | Pushes the clouds. Sparks hang on to the finger and become more and more | They grow twice as fast, then lightning strikes from all sides and jumps to the other eye | A bolt strikes the finger |
| `dragon_awakening` | The whole iris arranges itself around the finger, the other eye looks the same way. Two fingers turn the slit | The pupil contracts under the finger while the fire builds up, then it bursts open | |
| `hypno` | Going around winds the spiral up, or opens it until it runs the other way; it springs back | Presses a dent that the arms bend around | A ring runs outwards |
| `kaleido` | Going around changes the pattern itself. Two fingers zoom | Zooms in slowly | A ring of light |
| `disco` | Spins the ball, with momentum | The finger is a white spotlight | A ring of colors runs around the ball |
| `tunnel` | Going around twists it; it springs back | Pulls a corner out of the frames and stops the flight, then the tunnel snaps back and catches up | |
| `symbols` | Turns the coin sideways or head over heels, with momentum; every half turn shows the next symbol | Gives way a little | Flips it into the air, it lands on another symbol |
| `plasma`, `dmt` | See [AMOLED demos](#amoled-demos) | | |
| The others | Turning, see below | | |

- **Where it is:** `Hand` in `fx_touch.h` turns the contacts into movement, charge, winding and springs; `Spread` arranges an iris around the finger; `Fluid` is the liquid, 24 x 24 cells. The baked eyes ask `fx_gaze()`.
- **Nothing may stay:** both boards work it out for themselves, so every effect has to fade to exactly 0, or the displays would drift apart. `make -C sim check-show` tests that.
- **To add a design:** name it in `fx_tracks_fingers()` and use `s_hand` in its begin function while `s_hand.active`.
- **To look at it:** `uv run tools/make_touch_sheets.py OUT_DIR [EYE ...]` renders every design under scripted gestures.

**Turning by touch:** `vinyl`, `laser`, `disco_grin`, `cat_tunnel`, `kitties` and the `sticker` designs can be turned like a record. A finger on the display stops the picture, it follows the finger around the middle in any direction, and when it is let go it keeps the speed (after a fast flick even more) and slows down. After that it finds back to its own movement: the record almost unnoticeably, the laser within a few seconds, the cat by rolling to its next stop, `disco_grin` by turning upright again. `kitties` rolls on, swings back and forth a few times, and drifts back unnoticed. The other display follows by radio, the record in the same direction, the laser and the cat mirrored. When the two cats were not mirrored at that moment, the other one turns from the angle it had.

`trippy` does not spin: the finger pulls its middle into a swirl and melts it, and when it is let go it swings back and forth like jelly until it rests.

- **Changing the eye** on these designs takes the same swipe, but through the middle third of the display. The eye changes when the finger lifts; until then the picture rests as long as it may become a swipe. Everything else turns the picture: moving along the upper or lower edge, going back and forth, staying on the glass. The limits are the `kSwipe...` constants in `eye_gallery.cpp`.
- **Where it is:** the gesture in `touch_poll_once()` and `spin_turns()` in `eye_gallery.cpp`, the movement in `spin_target()` in `fx_eyes.cpp`. `spin_boost()` gives fast flicks more speed than the finger had; the constants 3.5 and 0.9 in `spin_target()` set how long the momentum lasts: slow turns roll on for about 5 seconds, and rather onwards to the upright position than back.
- **To make another design turn:** name it in `fx_can_spin()`, move its own movement into a function of the clock and take the angle from `spin_angle()`; or use `wobble()` to let it swing.

**The logo** in `vinyl`, `sticker`, `trippy`, `disco_grin` and `cat_tunnel` comes from `assets/logo/grinsekatze.jpg`. `uv run tools/make_logo.py` turns it into `data/logo.h` (170 KB). For `trippy` that is a map with the distance to the next line instead of a picture, so that colors can run along the shape.

**Flashing light:** no design changes the brightness of the whole eye more than three times per second, because faster flashing can trigger seizures in people with photosensitive epilepsy. Keep it that way for new designs.

**One exception, on purpose:** at a drop, the whole display of `sticker` flashes white ten times per second, for about a second and at most every five seconds. `has_strobe()` in `stage.cpp` lists the styles that do this. In `DEMO` it comes every 15 seconds. **Do not show `sticker` with `BEAT-MODUS` on `AN` or `DEMO` to people with photosensitive epilepsy.**

**Cycle styles:** short **tap** on the glass (release to advance) or serial **`n`**, **`N`**, **CR/LF**. Debounce ~400 ms between touch advances.

**Legacy compile-time gallery:** `data/eye_asset.h` is still useful for one-header experiments, but `config.h` in this branch uses the generated gallery limits + bundles, not `eye_asset.h`. To compare a single raw header build, switch `config.h` back to `#include "data/eye_asset.h"` and drop the gallery `line_src` sizing (see git history / phase 1 plan).

| Style (default runtime set) | File |
|----------------------------|------|
| cheshire_almond, amber_almond, emerald_almond, ember_almond | `data/*AlmondEye.h` (generated, 240²) |
| cheshire, amber | `data/cheshireEye.h`, `data/amberEye.h` (generated, 240²) |
| glitch_almond, disco, laser, tunnel, hypno, symbols, kaleido, vinyl, acid, sticker, trippy, disco_grin, cat_tunnel, kitties, equalizer, alice_vortex, event_horizon, ping_pong, scope | `fx_eyes.cpp` (computed, see above) |
| aurora | `fx_aurora.cpp` (computed, 466²) |
| liquid_chrome, dragon_awakening, storm, dmt, plasma | `fx_show.cpp` and the tables from `tools/make_show.py` |
| bpm | `fx_music.cpp`, no eye, see [Music view](#music-view) |

Not in the firmware, but ready to use: cheshire_full, amber_full, emerald_full, ember_full (generated, 240²) and cat, default, doe, dragon, goat, nauga, newt, nosclera, owl, terminator (128²).

**Owl:** with `owl` in the rotation, Adafruit recommends disabling `#define TRACKING` in `config.h` if eyelid tracking looks wrong.

Design: `docs/superpowers/specs/2026-04-20-adafruit-eye-gallery-design.md` — phase 2 (touch + serial) implemented on branch `feat/adafruit-eye-gallery-phase2`.

## Repository layout

```
esp32-kitty-augen.ino                    Arduino entry point (setup/loop)
config.h                                 Per-board config (EYE_SIDE, geometry, flags)
display.ino                              Thin Arduino_GFX wrapper for CO5300 QSPI
display_async.cpp / display_async.h      DMA QSPI pixel stream (second SPI device)
eye_functions.cpp                        Scanline-streaming renderer + animation
eyes.h                                   Shared blink state + init/update prototypes
eye_gallery.cpp / eye_gallery.h          Runtime style index, serial + touch poll
fx_eyes.cpp / fx_eyes.h                  Computed designs (disco ball, lasers, ...)
render_cores.cpp / render_cores.h        Shares the lines of a frame between both cores
music.cpp / music.h                      Listens in the background: microphones, detection
beat_detector.*, song_structure.*        Tempo, beat, kick; count 1-32, missing kick (no Arduino)
es7210.cpp / es7210.h                    Microphone converter
fx_music.cpp / fx_music.h                The style `bpm`
dance.cpp / dance.h                      How the eyes move to beat, missing kick and drop (no Arduino)
stage.cpp / stage.h                      Puts that on the display: lids, light, clock of the designs
beat_overlay.cpp / beat_overlay.h        Count, pauses and drops on top of any eye
line_canvas.cpp / line_canvas.h          Text and shapes line by line, for the menu, the overlay and `bpm`
menu.cpp / menu.h                        Hidden settings menu
settings.cpp / settings.h                Values of the menu, the same on both boards; saves them
font5x7.h                                Font of the menu, `bpm` and the simulator
eye_runtime.h                            Per-style dimensions + PROGMEM pointers
eye_gallery_bundles.cpp                  Generated PROGMEM tables (run tools/gen_eye_gallery_bundles.py)
generated/eye_gallery_limits.h           Generated max source width/height
data/*.h, data/eye_asset.h               Per-eye headers; legacy single-include gallery
eye_sync.cpp / eye_sync.h                Pair-board sync (phase C gallery + phase B motion)
eye_anim.cpp / eye_anim.h                 Phase B: pulse-locked gaze + autoblink PRNG
wifi_ota.cpp / wifi_ota.h                Updates over WiFi
wifi_secrets.example.h                   Template for wifi_secrets.h (network, passwords)
flash_board1.sh, flash_board2.sh         Flash + monitor first / second ESP32 in board list
flash_ota.sh                             Update both boards over WiFi
flash_common.sh                          Board options and helpers of the flash scripts

sim/                                     Desktop simulator for both eyes (SDL2)
tools/hello_amoled/                      Standalone RGB smoke test for the panel
tools/mic_test/                          Microphone and beat detection test (own README)
tools/render_eyes.py                     Renders the photorealistic eyes (assets/eyes, data)
assets/eyes/                             High-resolution masters of those eyes
tools/make_logo.py                       Turns assets/logo into data/logo.h for the designs with the logo
tools/gen_eye_gallery_bundles.py         Builds eye_gallery_bundles.cpp + limits header
tools/make_eye_overview.py               Writes docs/eye-styles.md, the overview of all eyes
docs/hardware-notes.md                   Waveshare pin map + init notes
docs/superpowers/specs/                  Design specs (v2a row-expand, v2b async QSPI, …)
docs/superpowers/plans/                  Implementation plans
```

Only `display.ino` pulls in `Arduino_GFX`. The renderer uses `display_*` helpers in `display.ino` for the cold path and the C API in `display_async.h` (`display_pixelsBegin`, `display_pixelsAcquireChunk`, `display_pixelsSubmitChunk`, `display_pixelsEnd`) for the hot pixel stream. Swapping displays still centers on `display.ino` + `display_async.*` + `config.h`.

## Pair sync (ESP-NOW — phase C gallery + phase B animation)

When two boards run this firmware on the same WiFi channel, a tap on either board cycles **both** to the next gallery style (**phase C**). With **`EYE_SYNC_ANIM_ENABLE` 1** (default when `EYE_SYNC_ENABLE` 1), the **left-eye** board (STA MAC matches `EYE_SIDE_MAC_LEFT`) also broadcasts a shared animation seed and ~10 Hz `ANIM_PULSE` steps so gaze and autoblink stay correlated (**phase B**). The right eye follows pulse messages; if no pulses arrive for `EYE_SYNC_ANIM_FALLBACK_MS`, it falls back to the legacy local `random()` motion until the link recovers.

The left eye also sends its clock once per second (`EYE_SYNC_TYPE_CLOCK`). The right eye derives `eye_sync_clock_ms()` from it, which drives the computed eyes. If the link fails, the right eye keeps running on the last known offset.

Transport: ESP-NOW broadcast, `EYE0` magic — no router or extra Arduino libraries.

Configure in `config.h`:

```c
#define EYE_SYNC_ENABLE          1   // 0 = single-eye fallback (no WiFi linked)
#define EYE_SYNC_CHANNEL         11  // until it is changed in the settings menu
#define EYE_SYNC_ANIM_ENABLE     1   // 0 = phase C only (independent motion per board)
#define EYE_SYNC_ANIM_PULSE_MS   100 // leader pulse period (~10 Hz)
#define EYE_SYNC_ANIM_FALLBACK_MS 4000
#define EYE_SYNC_ANIM_LOG        0   // 1 = anim seed/pulse serial lines
```

Expected serial on each board (with `EYE_SYNC_LOG 1`):

```
eye_sync: init ok ch=11 mac=AA:BB:CC:DD:EE:FF
eye_sync: tx idx=0 flag=hb rc=0
eye_sync: rx idx=0 from=11:22:33:44:55:66 flag=hb
```

Tap on either board produces `flag=tap` on the sender and an arrow log (`eye_gallery: <- owl`) on the receiver. Asymmetric boot self-heals on the next heartbeat (≤ 2 s).

`eye_sync_tick()` is polled from inside `frame()` (alongside the existing touch poll) — `loop()` alone is too infrequent because `updateEye()` blocks for ~10 s per call, which would balloon RX latency. With the in-frame poll, RX latency is one render frame (~30 ms at ~34 FPS).

Design: phase C `docs/superpowers/specs/2026-04-28-eye-sync-phase-c-design.md`, phase B `docs/superpowers/specs/2026-04-29-eye-sync-phase-b-design.md`. Plan: `docs/superpowers/plans/2026-04-29-eye-sync-phase-b.md`.

## Performance

Measured on the left board (2026-12-30) with `RENDER_PROFILE` 1, 5 seconds per eye, at 40 MHz QSPI. Both cores share the lines of a frame (`render_cores.cpp`); `RENDER_DUAL_CORE 0` in `config.h` switches back to one. "Prepare" is the work once per frame, always on one core; "render" is the time for all lines on one core.

| Eye | One core | Both cores | Slowest frame | Prepare | Render |
|-----|---------:|-----------:|--------------:|--------:|-------:|
| `cheshire_almond` | 33.7 FPS | **41.4 FPS** | 25.5 ms | 0.5 ms | 20.8 ms |
| `amber_almond` | 33.0 FPS | **41.3 FPS** | 25.9 ms | 0.5 ms | 21.2 ms |
| `emerald_almond` | 32.6 FPS | **41.6 FPS** | 25.8 ms | 0.5 ms | 21.6 ms |
| `ember_almond` | 34.2 FPS | **41.5 FPS** | 25.3 ms | 0.5 ms | 20.4 ms |
| `cheshire` (not in the firmware) | 28.8 FPS | **39.9 FPS** | 28.5 ms | 0.5 ms | 25.8 ms |
| `amber` (not in the firmware) | 28.1 FPS | **40.9 FPS** | 27.9 ms | 0.5 ms | 26.7 ms |
| `glitch_almond` | 31.2 FPS | **41.1 FPS** | 25.7 ms | 0.9 ms | 22.3 ms |
| `disco` | 39.4 FPS | **39.4 FPS** | 26.2 ms | 2.2 ms | 8.9 ms |
| `laser` | 32.6 FPS | **41.0 FPS** | 25.4 ms | 1.1 ms | 20.4 ms |
| `tunnel` | 37.9 FPS | **40.2 FPS** | 26.0 ms | 1.7 ms | 14.6 ms |
| `hypno` | 33.8 FPS | **41.8 FPS** | 25.0 ms | 0.7 ms | 19.7 ms |
| `symbols` | 41.0 FPS | **41.2 FPS** | 28.1 ms | 1.1 ms | 9.6 ms |
| `kaleido` | 29.2 FPS | **29.2 FPS** | 35.1 ms | 11.0 ms | 6.0 ms |
| `vinyl` | 35.4 FPS | **36.1 FPS** | 28.9 ms | 4.5 ms | 11.6 ms |
| `acid` | 31.9 FPS | **31.9 FPS** | 32.2 ms | 8.2 ms | 6.0 ms |
| `sticker` | 30.8 FPS | **39.1 FPS** | 28.0 ms | 2.1 ms | 21.4 ms |
| `trippy` | 25.0 FPS | **35.0 FPS** | 31.1 ms | 2.2 ms | 29.0 ms |
| `disco_grin` | 25.1 FPS | **34.5 FPS** | 31.1 ms | 3.1 ms | 28.1 ms |
| `cat_tunnel` | 20.7 FPS | **29.2 FPS** | 45.9 ms | 2.2 ms | 37.5 ms |
| `kitties` | 19.2 FPS | **25.4 FPS** | 42.3 ms | 11.4 ms | 32.1 ms |
| `equalizer` | – | **40.2 FPS** | 26.6 ms | 1.1 ms | – |
| `alice_vortex` | – | **36.9 FPS** | 29.9 ms | 3.3 ms | – |
| `event_horizon` | – | **33.7 FPS** | 35.4 ms | 5 to 8 ms | – |
| `ping_pong` | – | **40.0 FPS** | 32.5 ms | 1.2 ms | – |
| `scope` | – | **26.9 FPS** | 48.2 ms | 8 to 10 ms | – |
| `aurora` | 14.0 FPS | **18.8 FPS** | 55.7 ms | 8.8 ms | 52.2 ms |
| `liquid_chrome` | 16.8 FPS | **20.6 FPS** | 53.2 ms | 23.7 ms | 25.9 ms |
| `dragon_awakening` | 16.4 FPS | **25.5 FPS** | 42.3 ms | 2.8 ms | 48.1 ms |
| `storm` | 25.7 FPS | **35.5 FPS** | 31.1 ms | 3.5 ms | 25.6 ms |
| `dmt` | 16.3 FPS | **23.9 FPS** | 45.7 ms | 3.4 ms | 48.0 ms |
| `plasma` | 20.8 FPS | **23.8 FPS** | 43.5 ms | 17.7 ms | 16.2 ms |
| `bpm` | – | **40.6 FPS** | 26.2 ms | – | – |

`equalizer` to `scope` were measured on 2026-12-31 over WiFi on the right board, while it listened and played the demo; `cheshire_almond` had 35.7 FPS then.

`aurora`, `plasma` and `storm` draw 12 lines ahead into a strip. Each core has its own strip and gets the lines in blocks of that size (`fx_block_lines()`). Their times for one core are from before, with strips of 24 lines. `disco_grin` and `cat_tunnel` vary by about 5 FPS with the picture.

**Listening** ([music view](#music-view)) is not in this table, except for `bpm`. While music plays it takes 11 to 15 % of the core that shares the rendering, whatever style is shown: 1 to 3 FPS less, for example 41.4 → 39.9 with `cheshire_almond` and 35.0 → 32.0 with `trippy`. Single pictures hardly get slower. In silence it takes 7 %. Measured on 2026-12-31 with a beat made up inside the firmware. `dmt` has been reworked since the table: 19.4 FPS, 17.9 while listening.

The buffer for finished lines holds three blocks. With it, 20 KB of internal RAM are free while WiFi and the pair sync run (19 KB at the lowest; 39 KB before these blocks). Listening takes 7 KB of them. If RAM gets too tight, `RENDER_STRIP_LINES` 8 saves 11 KB and costs some speed.

**Free internal RAM:** 39 KB at the lowest, in six minutes through all styles with WiFi, pair sync and listening (2026-12-31). Until then it was 8 KB, and less after a while: with 2 to 3 KB a board stayed in the network but answered neither pings nor updates for minutes. So the tables that only one or two designs need share their memory (`s_own` in `fx_eyes.cpp`), as the large ones already did (`s_mem`). New designs should put theirs there, too. `tools/measure_fps.py` shows the lowest value since the start.

`kaleido`, `acid` and `liquid_chrome` are limited by their prepare step. Selecting `symbols` or `vinyl` takes one slow frame (about 130 and 75 ms), because their tables are computed then. `glitch_almond` keeps its iris in PSRAM (161 KB).

Where the time goes with `cheshire_almond`, in ms per frame ("before" is commit `22616c6`; with both cores, "render" is only the waiting for lines that are not ready):

| | Render | Enlarge, copy, byte swap | SPI driver | Wait for DMA | Rest | Total |
|---|---:|---:|---:|---:|---:|---:|
| Before | 21.7 | 41.6 | 5.3 | 0.7 | 0.9 | 70.1 |
| One core | 20.8 | 5.1 | 2.2 | 0.6 | 0.9 | 29.7 |
| Both cores | 0.9 | 5.1 | 1.1 | 16.1 | 1.0 | 24.1 |

- **To measure:** `python3 tools/measure_fps.py ping_pong scope` over WiFi, without a cable. It shows each eye on both displays for 20 seconds, with the demo of the music, and prints frame rate, slowest frame, free internal RAM and the signal of the router and of the other board. The board answers on UDP port 4210 (`perf_remote.cpp`), always and without a password: in the home network anybody could change the eye that way, but nothing more.
- **Where the time goes:** `./flash_ota.sh --profile` builds with `RENDER_PROFILE 1`. Each `FPS=` line then lists the phases (`render`: until the next line was ready), and serial `n` switches the eye at once. Flash without it afterwards.
- **To check that a change keeps the picture:** `sim/compare_pixels.sh [REF]` renders a sequence of frames with the working tree and with an older commit, for all eyes, both sides and both settings of `DISPLAY_ROTATE_CCW90`, and compares every pixel. A second thread helps with the lines, like the second core.
- **To replace the enlarging:** `scaleLine()` in `eye_functions.cpp` turns one rendered line into one panel row; `emitLine()` repeats rows.
- **Lower limit:** the transfer alone takes about 22 ms, so more than about 40 FPS needs a faster bus.

## Archived branch: `feature/v2a-full-panel-render`

An early v2a variant that scales to 466×466 directly inside `drawEye()`. It was superseded by the row-expander design (merge `5d6ef52`) and is kept for reference only — **do not merge it**. One idea from it is still untested: running the QSPI bus at 80 MHz (`main` uses 40 MHz, `QSPI_ASYNC_CLOCK_HZ` in `display_async.cpp`).

## Known limitations / ideas for later

- **Nearest-neighbour upscale.** v2a fills the panel via integer-Bresenham NN duplication from the 240-baked asset; the scale factor (~1.94×) means obvious row/column repeats. A bilinear expander or a native-466 asset would look sharper. See `docs/superpowers/specs/2026-04-18-v2a-row-expand-design.md` "Future Work".
- **More speed.** See [Performance](#performance). Untested ideas: transpose the eye tables or copy them to PSRAM (the rotated renderer reads them column by column, which suits the 32 KB data cache badly), compute the visible part of a column once instead of testing the lids per pixel. Assessment, cost of higher resolutions and suggested order: [docs/rendering-pipeline-notes.md](docs/rendering-pipeline-notes.md).
- **TCA9554 expander, AXP2101 PMU, QMI8658 IMU, PCF85063 RTC** — present on the board, unused in this sketch. **CST9217** is used for gallery tap-to-advance. See `docs/hardware-notes.md` for pins and I²C addresses.
