# Follow-ups: eyes that react to the music

Status 2026-12-30: microphones and beat detector work in the cat, measurements in
[`tools/mic_test/`](../tools/mic_test/README.md#measured-on-a-board). Open: real volume at the
DJ booth, where the cat sits directly above the subwoofer. Since 2026-12-31 the eye firmware listens
too and shows the result in the style [`bpm`](../README.md#music-view). On `feat/music-choreography` all
eyes follow beat, missing kick and drop, see [Moving to the music](../README.md#moving-to-the-music);
that is only tried in the simulator so far. Background on the designs:
[eye-designs](eye-designs/README.md).

Principles:

- **Every design has to look good without sound.** The microphone only adds to it. If it clips,
  fails or hears nothing, the eyes go on as they do today.
- **No design changes the brightness of the whole eye more than three times per second**
  (photosensitive epilepsy, see the project README). Beats can come faster than that, and a
  misfiring beat detector certainly does, so limit it in the code, not by tuning. Movement, size
  and color may follow every beat.

## 1. Get the microphone running and test it

Known so far:

- The board has two microphones on an ES7210 (I²C control, I²S data). Pins, address and the
  question of the two MCLK pins are settled, see [hardware-notes.md](hardware-notes.md).
- The I²C bus (SDA 15, SCL 14) is shared with the touch controller.

Tasks:

- [x] Works on a board: standalone test sketch, like `tools/hello_amoled/`: initialize the ES7210, read I²S, print
      level, peak and clipping over serial
- [x] Works on a board with six real tracks: bands (bass, mids, highs) and a beat
      detector in the sketch, shown on the display
- [x] Works on the desktop with 50 labelled tracks: missing kick, drops and the beat within the
      phrase (1-32), see [measurements](../tools/mic_test/README.md#missing-kick-drops-and-the-count-1-32).
      There is no separate "break": the eyes should sink deeper with `depth`, the longer the kick is
      missing, and wake up the stronger
- [x] The same with the microphones in the cat, at moderate volume, live and on recordings, see
      [measurements](../tools/mic_test/README.md#with-the-microphones-in-the-cat)
- [x] Reworked version tried live with one track: all gaps and drops, nothing false
- [ ] Find the 1 sooner
- [ ] Record or log at the DJ booth, the cat mounted directly above the subwoofer. Open
      questions: does the microphone clip, does the vibration disturb it, how much gain is right?
      Enough sound gets into the head (tested 2026-12-30)
- [ ] Automatic gain, so that quiet and loud sets both work (written, not tried); detect silence
- [x] Detection in the eye firmware (`music.cpp`), with a view of its own
- [x] Cost in the firmware: 1 to 3 FPS and 7 KB of internal RAM, see
      [Performance](../README.md#performance). Built with `RENDER_PROFILE 1`, it prints a `music:`
      line with load and free RAM every 5 s
- [x] During an update over WiFi the eye stops listening (`music_pause()`): with it, one of two
      updates failed and 5 KB of internal RAM were left. Since then four in a row worked, 6 KB
      left at the lowest; after one that was broken off the eye listened again
- [ ] Let it run for hours with WiFi and watch the free RAM: only 12 KB are left at the lowest

Done when: at real volume the kick is detected reliably, and the frame rate hardly suffers.

## 2. Bring the sound to both eyes

- [x] The tempo update took 16 ms in one piece and made pictures stutter; it is spread over 24
      blocks now
- [x] Let the designs follow the beat grid; single kicks are reported wrongly too often
- [x] One small set of values for the designs in `FxFrame`: place in the phrase (`count`), is there a
      kick (`groove`), the four bands (`level`)
- [x] The left board sends the values to the other over ESP-NOW. Two microphones would
      hear slightly different things and the eyes would drift apart. It is
      `EYE_SYNC_TYPE_MUSIC`
- [x] When the radio link is down, the right eye listens for itself
- [x] Simulator: a fake beat, so that designs can be judged without a board

Note: designs are currently a pure function of the shared clock and the gaze. Sound is the first
input that is not, so both eyes must get it from the same source.

## 3. Build the missing designs

- [x] **Equalizer-Iris**: spectrum as bars around the pupil. Without music a calm wave runs
      through the bars, so that it looks intended and not like a wrong beat
- [ ] **Bass-Pupille**: neon cat eye whose pupil jumps open on the kick, with a ring running
      outwards. Without music the pupil slowly widens and narrows and twitches now and then

Drafts of both: [`ideas-preview.html`](eye-designs/ideas-preview.html).

## 4. Make existing designs react, where it helps

General mapping: kick = size and movement, mids = color, hi-hats = sparkle. Since 2026-12-31
the movements of all designs are in step with beats, bars and phrases, see
[Moving to the music](../README.md#moving-to-the-music). What is left of these suggestions is what
needs the single bands (bass, hi-hats). Best effect first:

| Design | Reaction |
|--------|----------|
| `grin` | Mouth opens wider on the bass, laughs at the drop |
| `glitch_almond` | Bursts of errors on the kick instead of at random |
| `disco` | Hi-hats make single tiles flash, the kick moves the spotlights |
| `laser` | The fan opens on the kick, colors change with the bars |
| `hypno` | Changes direction at the drop, speed follows the energy |
| `tunnel` | Flight speed follows the bass; the shape changes on a beat |
| `symbols` | Flips on the beat, the symbol pulses with the kick |
| `sticker`, `sticker_black` | Glitter follows the hi-hats; turns start and winks land on a beat |
| `trippy` | Melting follows the bass; the swirl comes at a drop |
| `disco_grin` | Every jerk of the mouth lands on a kick, the ball breaks free at the drop |
| `cat_tunnel` | The dive starts with the drop, its speed follows the energy; every new cat lands on a bar |
| `kitties` | The heads sway to the beat, the stream follows the energy; the swirl comes at a drop |
| `vinyl` | Scratches at breaks, glitter follows the hi-hats |
| `kaleido`, `acid` | Only subtle: color and flow speed follow the energy |

Leave the photorealistic cat eyes alone, at most the pupil could follow the bass slightly.

Across all designs:

- [x] **Drop:** after a quiet break the eyes close and tear open at the drop
- [x] **Drop:** with a new design: `equalizer`, `alice_vortex`, `event_horizon`, `ping_pong`, `scope`
- [ ] **Silence:** without music the cat gets sleepy and blinks slowly
