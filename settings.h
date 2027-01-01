// What the hidden menu (menu.h) changes. The same on both boards: a change gets a
// higher revision and eye_sync sends it to the other eye. The channel is saved (NVS) as
// soon as it is used, the rest with the button in the menu; until then every start begins
// with the defaults from config.h.
#pragma once

#include <stdint.h>

#define SETTINGS_CHANNEL_MAX 13

// DANCE_DEMO: beat, break and drop in a loop, without music.
enum : uint8_t { DANCE_OFF, DANCE_ON, DANCE_DEMO, DANCE_NUM };

// The count, pauses and drops on top of the eye (beat_overlay.h), on one of the displays.
enum : uint8_t { BEAT_OVERLAY_OFF, BEAT_OVERLAY_LEFT, BEAT_OVERLAY_RIGHT, BEAT_OVERLAY_NUM };

// Whether the menu covers both eyes. SAVED: it was closed with the button that saves.
enum : uint8_t { MENU_CLOSED, MENU_OPEN, MENU_SAVED, MENU_NUM };

struct Settings {
  uint8_t  brightness;   // percent, 1 .. 100
  uint8_t  channel;      // WiFi channel of both boards, 1 .. SETTINGS_CHANNEL_MAX
  uint8_t  auto_change;  // index for settings_auto_change_s()
  uint8_t  dance;        // DANCE_...: whether the eyes move to the music
  uint8_t  beat_overlay; // BEAT_OVERLAY_...
  uint8_t  menu;         // MENU_...
  uint32_t revision;     // the higher one wins
};

/** Load what was saved. Call before the radio starts. */
void settings_init(void);

/** Save the channel. Call between two frames. */
void settings_save_channel(void);

const Settings& settings(void);

/** millis() of the last change, made here or on the other board. */
uint32_t settings_changed_ms(void);

/** Seconds between automatic eye changes, 0 = off. */
uint16_t settings_auto_change_s(void);

/** One step up (dir = 1) or down (-1), from the menu. Not while a frame is sent. */
void settings_step_brightness(int dir);
void settings_step_channel(int dir);
void settings_step_auto_change(int dir);
void settings_step_dance(int dir);
void settings_step_beat_overlay(int dir);
void settings_toggle_demo(void);  // DANCE_DEMO or DANCE_ON
void settings_next_beat_overlay(void);  // off, left, right, off ...
/** Opens or closes the menu on both boards. MENU_SAVED also saves the values on both.
 *  Not while a frame is sent. */
void settings_set_menu(uint8_t menu);

/** Values of the other board; taken over if they are newer. Not while a frame is sent. */
void settings_receive(const Settings& other);
