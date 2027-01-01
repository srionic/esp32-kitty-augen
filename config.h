// v2a config for Waveshare ESP32-S3-Touch-AMOLED-1.75 (CO5300 QSPI, 466x466).
// Eye side (mirror / convergence) is chosen at boot from STA MAC — same firmware
// on both boards. See eye_side_init() and EYE_SIDE_MAC_* below.

#pragma once


#include "generated/eye_gallery_limits.h"

#define EYE_SIDE_LEFT  0
#define EYE_SIDE_RIGHT 1

// STA MAC bytes (same order as Serial / WiFi): match → that eye; else fallback.
#define EYE_SIDE_MAC_LEFT   0x44, 0x1B, 0xF6, 0x86, 0x23, 0x20
#define EYE_SIDE_MAC_RIGHT  0xA4, 0xCB, 0x8F, 0xD6, 0x46, 0x28
#define EYE_SIDE_MAC_FALLBACK EYE_SIDE_RIGHT
#define EYE_SIDE_MAC_LOG      1  // 1 = one boot line with resolved side + MAC

#define PANEL_WIDTH   466
#define PANEL_HEIGHT  466

// Physical panel = render target. Full-panel render in v2a.
#define RENDER_WIDTH  PANEL_WIDTH
#define RENDER_HEIGHT PANEL_HEIGHT

// Panel rows per DMA transfer. Queueing costs the CPU about 25 us per transfer, so
// few large ones are better. The bus, set up by Arduino_GFX, takes up to 8196
// pixels at once; there are two buffers of this size in internal RAM.
#define QSPI_ASYNC_CHUNK_ROWS 8
#define QSPI_ASYNC_CHUNK_PX   (QSPI_ASYNC_CHUNK_ROWS * RENDER_WIDTH)

// 1 = both cores render (render_cores.h), 0 = only the one that also sends the picture.
#ifndef RENDER_DUAL_CORE
#define RENDER_DUAL_CORE 1
#endif

// Upscale-only guard. The Bresenham expander is correct under downscale
// too, but shipping a misconfigured downscale build is almost certainly
// unintentional -- lock it out.
static_assert(EYE_GALLERY_MAX_SCREEN_W <= RENDER_WIDTH,
              "v2a assumes source asset width <= render/panel width");
static_assert(EYE_GALLERY_MAX_SCREEN_H <= RENDER_HEIGHT,
              "v2a assumes source asset height <= render/panel height");

// All after every start, until they are changed in the menu, or saved there (settings.h).
#define DISPLAY_BRIGHTNESS 100  // percent
#define EYE_MUSIC_DANCE    1    // the eyes move to the music (dance.h): 0 = off, 1 = on, 2 = demo
                                // without music, every style loops through beat, break and drop
#define EYE_BEAT_OVERLAY   0    // count, pauses and drops on top of the eye (beat_overlay.h), for
                                // checking the beat detection: 0 = off, 1 = left eye, 2 = right eye
#define EYE_AUTO_CHANGE_S  120  // another eye, at random, after so many seconds without a touch; a
                                // value of k_auto_change_s in settings.cpp, 0 = never

// CST9217 touch support. Requires SensorLib (arduino-cli lib install SensorLib).
// Set to 0 to build without touch (serial 'n' still cycles the gallery).
#define EYE_GALLERY_HAS_TOUCH 1

// Serial diagnostics for CST9217 (down/up, coordinates). Comment out to silence.
#define EYE_GALLERY_TOUCH_LOG 0

// --- Display rotation -----------------------------------------------------
// Compile-time display rotation. 1 = rotate output 90° CCW relative to
// panel native orientation; 0 = panel native. Drives the column-major
// renderer in eye_functions.cpp AND the touch coord transform in
// eye_gallery.cpp — never set these independently. (CO5300 MADCTL has no
// row/col exchange bit, so rotation is software-only on this panel.)
#define DISPLAY_ROTATE_CCW90 1

// The 90° CCW touch transform (eye_gallery.cpp rotate_touch_ccw90) assumes
// a square panel so it can use PANEL_WIDTH for both axes. If a future panel
// has W != H this needs revisiting.
static_assert(PANEL_WIDTH == PANEL_HEIGHT,
              "DISPLAY_ROTATE_CCW90 touch transform assumes a square panel");

// --- Performance log -------------------------------------------------------
// Serial line with the frame rate of the last interval. RENDER_PROFILE 1 adds the
// time per phase and lets serial 'n' switch eyes at once; it costs a little speed.
#define RENDER_PERF_INTERVAL_MS 5000
#ifndef RENDER_PROFILE
#define RENDER_PROFILE 0
#endif

// --- Music -----------------------------------------------------------------
// Listens with the microphones (music.h), for the style `bpm`. 0 leaves them off.
#if !defined(MUSIC_ENABLE)
#define MUSIC_ENABLE 1
#endif
// 0 = leaves out the movements to the music (dance.h); only `bpm` shows it then.
#if !defined(MUSIC_DANCE)
#define MUSIC_DANCE MUSIC_ENABLE
#endif

#define TRACKING
#define AUTOBLINK
#define IRIS_SMOOTH

#if !defined(IRIS_MIN)
  #define IRIS_MIN 90
#endif
#if !defined(IRIS_MAX)
  #define IRIS_MAX 130
#endif

// --- Eye sync (phase C) ----------------------------------------------------
// Set EYE_SYNC_ENABLE to 0 for the single-eye fallback build (no WiFi code).
#define EYE_SYNC_ENABLE         1
#define EYE_SYNC_CHANNEL        11    // WiFi channel both boards use until it is changed
                                      // in the menu, which saves it; for updates over
                                      // WiFi also the 2.4 GHz channel of the router
#define EYE_SYNC_COUNTRY        "DE"  // radio rules: channels 1 to 13
#define EYE_SYNC_HEARTBEAT_MS   2000  // heartbeat interval per board
#define EYE_SYNC_RACE_GUARD_MS  500   // ignore inbound for this window after local tap
#define EYE_SYNC_LOG            0     // 0 = silent; 1 = serial diagnostics

// --- Firmware updates over WiFi --------------------------------------------
// Also needs wifi_secrets.h, see wifi_secrets.example.h. See wifi_ota.h.
#if !defined(WIFI_OTA_ENABLE)
#define WIFI_OTA_ENABLE  EYE_SYNC_ENABLE
#endif

// --- Eye sync phase B (animation lockstep) --------------------------------
// Requires EYE_SYNC_ENABLE 1. When 0, no anim PRNG / pulse path is compiled.
#if !defined(EYE_SYNC_ANIM_ENABLE)
#define EYE_SYNC_ANIM_ENABLE  1
#endif
#if !defined(EYE_SYNC_ANIM_PULSE_MS)
#define EYE_SYNC_ANIM_PULSE_MS  100
#endif
#if !defined(EYE_SYNC_ANIM_FALLBACK_MS)
#define EYE_SYNC_ANIM_FALLBACK_MS  4000
#endif
#if !defined(EYE_SYNC_ANIM_LOG)
#define EYE_SYNC_ANIM_LOG  0
#endif
