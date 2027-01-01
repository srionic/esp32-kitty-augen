#pragma once

#include <stdint.h>

// --- Wire format -----------------------------------------------------------
// 8-byte packed message broadcast over ESP-NOW. See
// docs/superpowers/specs/2026-04-28-eye-sync-phase-c-design.md.
//
// Phase C only emits and accepts msg_type = EYE_SYNC_TYPE_GALLERY. Other
// values are reserved for phase B (animation sync) and must be ignored
// cleanly to keep the wire forward-compatible.

#define EYE_SYNC_MAGIC0  'E'
#define EYE_SYNC_MAGIC1  'Y'
#define EYE_SYNC_MAGIC2  'E'
#define EYE_SYNC_MAGIC3  '0'

#define EYE_SYNC_TYPE_GALLERY   1u
#define EYE_SYNC_TYPE_ANIM_SEED  2u
#define EYE_SYNC_TYPE_ANIM_PULSE 3u
// 4 was the brightness.
#define EYE_SYNC_TYPE_CLOCK      5u
// 6 was a push without holding.
#define EYE_SYNC_TYPE_SPIN       7u
#define EYE_SYNC_TYPE_SETTINGS   8u
#define EYE_SYNC_TYPE_CONTACTS   9u
#define EYE_SYNC_TYPE_MUSIC      10u

#define EYE_SYNC_WIRE_MAX        24u

#define EYE_SYNC_FLAG_TAP      0x01u  // bit 0: tap-triggered (else heartbeat)
#define EYE_SYNC_FLAG_TOUCHED  0x02u  // bit 1: somebody touches this display

struct __attribute__((packed)) EyeSyncMsg {
  uint8_t magic[4];   // 'E','Y','E','0'
  uint8_t msg_type;   // EYE_SYNC_TYPE_GALLERY in phase C
  uint8_t index;      // gallery index 0..N-1
  uint8_t flags;      // bit 0 = tap-triggered
  uint8_t reserved;   // pad to 8 bytes; reserved for phase B sequence number
};
static_assert(sizeof(EyeSyncMsg) == 8, "EyeSyncMsg wire format must be 8 bytes");

struct __attribute__((packed)) EyeSyncMsgAnimSeed {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_ANIM_SEED
  uint8_t  gallery_idx;
  uint8_t  flags;
  uint8_t  reserved;
  uint32_t anim_seed;  // LE
};
static_assert(sizeof(EyeSyncMsgAnimSeed) == 12, "EyeSyncMsgAnimSeed");

struct __attribute__((packed)) EyeSyncMsgAnimPulse {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_ANIM_PULSE
  uint8_t  gallery_idx;
  uint32_t step;       // LE, wire bytes 6–9
  uint16_t reserved;   // LE, send 0
};
static_assert(sizeof(EyeSyncMsgAnimPulse) == 12, "EyeSyncMsgAnimPulse");

struct __attribute__((packed)) EyeSyncMsgClock {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_CLOCK
  uint8_t  reserved[3];
  uint32_t clock_ms;   // LE, eye_sync_clock_ms() of the left eye
};
static_assert(sizeof(EyeSyncMsgClock) == 12, "EyeSyncMsgClock");

struct __attribute__((packed)) EyeSyncMsgSpin {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_SPIN
  uint8_t  held;       // these are the fields of FxSpin
  int16_t  speed;      // LE, 1/4096 turns per second
  uint32_t t;          // LE, stage_clock_ms()
  int32_t  angle;      // LE, 1/65536 turns
};
static_assert(sizeof(EyeSyncMsgSpin) == 16, "EyeSyncMsgSpin");

struct __attribute__((packed)) EyeSyncMsgSettings {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_SETTINGS
  uint8_t  brightness; // the rest as in struct Settings
  uint8_t  channel;
  uint8_t  auto_change;
  uint32_t revision;   // LE
  uint8_t  dance;
  uint8_t  beat_overlay;
  uint8_t  menu;
};
static_assert(sizeof(EyeSyncMsgSettings) == 15, "EyeSyncMsgSettings");

struct EyeSyncMsgContacts {
  uint8_t magic[4];
  uint8_t msg_type;
  uint8_t gallery_idx;
  uint8_t count;
  uint8_t xy[4];  // unmirrored x0, y0, x1, y1
  uint32_t changed;  // press/release, stage_clock_ms()
};
static_assert(sizeof(EyeSyncMsgContacts) <= EYE_SYNC_WIRE_MAX, "EyeSyncMsgContacts");

struct __attribute__((packed)) EyeSyncMsgMusic {
  uint8_t  magic[4];
  uint8_t  msg_type;   // EYE_SYNC_TYPE_MUSIC
  uint8_t  flags;      // 1 playing, 2 known, 4 gone; these are the fields of DanceCue
  uint8_t  count;
  uint8_t  phrase;
  uint8_t  gone_beats;
  uint8_t  drop;
  uint16_t period;     // LE, 1/32 ms
  uint32_t beat_ms;    // LE, shared clock
  uint32_t drop_ms;    // LE, shared clock
  uint32_t ahead;      // LE, clock of the designs minus shared clock
};
static_assert(sizeof(EyeSyncMsgMusic) == EYE_SYNC_WIRE_MAX, "EyeSyncMsgMusic");

// --- Public API ------------------------------------------------------------
// All functions are no-ops when EYE_SYNC_ENABLE == 0.

#ifdef __cplusplus
extern "C" {
#endif

/** Initialize WiFi STA + ESP-NOW + broadcast peer. Call once from setup()
 *  AFTER eye_gallery_init() so s_local_index can mirror the start index. */
void eye_sync_init(void);

/** Drain RX queue and (re)send heartbeat if interval elapsed.
 *  Call once per loop() iteration. Cheap: timestamp compare + (rare) queue drain. */
void eye_sync_tick(void);

/** Broadcast the current gallery index immediately. Call from
 *  eye_gallery_next() after a LOCAL advance (touch or serial). Sets the
 *  EYE_SYNC_FLAG_TAP flag and resets the race-guard timer. */
void eye_sync_broadcast_index(uint8_t idx);

/** Tell the other display about a LOCAL touch, see eye_gallery_touched(). */
void eye_sync_broadcast_touch(void);

/** Let the other display follow a LOCAL touch: fx_spin_state(). Call it about every
 *  30 ms while the picture is held and once when it is let go. */
void eye_sync_broadcast_spin(void);
struct FxContacts;
void eye_sync_broadcast_contacts(const struct FxContacts* fingers);

/** Milliseconds that run in step on both boards (a few ms apart): the left eye's
 *  millis(). Just millis() until the right eye has heard from the left one. */
uint32_t eye_sync_clock_ms(void);

/** The channel the radio uses. After a change in the menu it follows
 *  settings().channel once the other board knows about it. */
uint8_t eye_sync_channel(void);

/** True while a change of the settings is still being sent. */
bool eye_sync_settings_pending(void);

/** True if the other board was heard in the last seconds. rssi: its signal, dBm. */
bool eye_sync_peer(int* rssi);

#ifdef __cplusplus
}
#endif
