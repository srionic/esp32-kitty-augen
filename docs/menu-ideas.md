# Ideas for the settings menu

Noted for later, not started. None of these exists in the firmware yet, each needs its function first
and then an entry in the [menu](../README.md#settings-menu).

- **`AUSWAHL`** (`ALLE` / `AUGEN` / `EFFEKTE` / `FAVORITEN`): which eyes the automatic change picks from.
  Today it is every style but `bpm` (`show_random()` in `eye_gallery.cpp`). Favorites also need a way to
  mark an eye.
- **`TANZ-STAERKE`** (50 / 100 / 150 %): how strongly the eyes move to the music. Would scale the movement
  in `DancePose` (`dance.cpp`). The light of a drop must stay within the flash limit at 150 % too.
- **`WECHSEL BEI`** (`ZEIT` / `DROP` / `PHRASE`): the automatic change waits for a drop or for the 1 of a
  new phrase instead of coming in the middle of a bar. Without music it has to go by time.

Decided against: switching off the strobe (only the two stickers have one), battery display (there is no
battery).
