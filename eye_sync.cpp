#include <Arduino.h>

#include "config.h"
#include "eye_sync.h"

#if EYE_SYNC_ENABLE

#include <WiFi.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <string.h>

#include "eye_anim.h"
#include "eye_gallery.h"
#include "eye_side.h"
#include "fx_eyes.h"
#include "settings.h"
#include "stage.h"
#include "wifi_ota.h"

#ifndef EYE_SYNC_LOG
#define EYE_SYNC_LOG 0
#endif

#ifndef EYE_SYNC_ANIM_LOG
#define EYE_SYNC_ANIM_LOG 0
#endif

static const uint8_t s_broadcast_addr[6] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static bool     s_inited               = false;
static uint8_t  s_local_index          = 0;
static uint32_t s_last_local_change_ms = 0;
static uint32_t s_last_heartbeat_ms    = 0;
static uint8_t  s_sta_mac[6]           = {0};

#if EYE_SYNC_ANIM_ENABLE
static uint32_t s_anim_step           = 0;
static uint32_t s_last_anim_pulse_ms  = 0;
#endif

// Shared clock for computed eyes. The left eye sends its own once per second.
#define EYE_SYNC_CLOCK_PERIOD_MS 1000u
static uint32_t s_last_clock_tx_ms = 0;
static uint32_t s_clock_offset_ms  = 0;  // right eye: add to millis()

// Changed settings are repeated, because broadcasts are not acknowledged. Then both
// boards change the channel, each on its own but at about the same time.
#define SETTINGS_REPEAT_MS 200u
#define SETTINGS_REPEATS   7
static uint8_t  s_channel            = EYE_SYNC_CHANNEL;
static uint32_t s_settings_revision  = 0;  // the one that was repeated last
static int      s_settings_repeats   = 0;  // still to send
static uint32_t s_last_settings_ms   = 0;

#define PEER_TIMEOUT_MS 5000u
static bool     s_peer_heard   = false;
static uint32_t s_peer_ms      = 0;
static int      s_peer_rssi_16 = 0;  // average, dBm * 16

typedef struct {
  uint8_t  len;
  int8_t   rssi;
  uint32_t rx_ms;
  uint8_t mac[6];
  uint8_t payload[EYE_SYNC_WIRE_MAX];
} EyeSyncRxSlot;

#define EYE_SYNC_RX_QSIZE 8u
static volatile EyeSyncRxSlot s_rx_queue[EYE_SYNC_RX_QSIZE];
static volatile uint8_t         s_rx_head = 0;
static volatile uint8_t         s_rx_tail = 0;

static void fill_magic(uint8_t* m) {
  m[0] = EYE_SYNC_MAGIC0;
  m[1] = EYE_SYNC_MAGIC1;
  m[2] = EYE_SYNC_MAGIC2;
  m[3] = EYE_SYNC_MAGIC3;
}

#if EYE_SYNC_ANIM_ENABLE
static void send_anim_seed(uint8_t gallery_idx, uint8_t flags, uint32_t seed) {
  EyeSyncMsgAnimSeed msg;
  fill_magic(msg.magic);
  msg.msg_type    = (uint8_t)EYE_SYNC_TYPE_ANIM_SEED;
  msg.gallery_idx = gallery_idx;
  msg.flags       = flags;
  msg.reserved    = 0;
  msg.anim_seed   = seed;
  (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
#if EYE_SYNC_ANIM_LOG
  Serial.printf("eye_sync: tx anim_seed idx=%u seed=0x%08X\n", (unsigned)gallery_idx,
                (unsigned)seed);
#endif
}

static void send_anim_pulse(uint8_t gallery_idx, uint32_t step) {
  EyeSyncMsgAnimPulse msg;
  fill_magic(msg.magic);
  msg.msg_type    = (uint8_t)EYE_SYNC_TYPE_ANIM_PULSE;
  msg.gallery_idx = gallery_idx;
  msg.step        = step;
  msg.reserved    = 0;
  (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
#if EYE_SYNC_ANIM_LOG
  Serial.printf("eye_sync: tx anim_pulse idx=%u step=%u\n", (unsigned)gallery_idx,
                (unsigned)step);
#endif
}

static uint32_t make_anim_seed(uint8_t gallery_idx) {
  return esp_random() ^ ((uint32_t)gallery_idx << 17) ^
         ((uint32_t)s_sta_mac[5] << 8);
}

/** Left eye: new RNG epoch for iris + gaze; broadcast ANIM_SEED. */
static void leader_publish_anim_epoch(uint8_t gallery_idx, uint8_t flags) {
  uint32_t seed = make_anim_seed(gallery_idx);
  randomSeed(seed);
  eye_anim_reset_epoch(seed);
  s_anim_step = 0;
  send_anim_seed(gallery_idx, flags, seed);
}
#endif  // EYE_SYNC_ANIM_ENABLE

static void on_recv_cb(const esp_now_recv_info_t* info, const uint8_t* data,
                       int len) {
  if (info != nullptr &&
      memcmp(info->src_addr, s_sta_mac, 6) == 0) {
    return;
  }
  if (len < 8 || len > (int)EYE_SYNC_WIRE_MAX) {
    return;
  }
  uint8_t next = (uint8_t)((s_rx_head + 1u) % EYE_SYNC_RX_QSIZE);
  if (next == s_rx_tail) {
    return;
  }
  s_rx_queue[s_rx_head].len   = (uint8_t)len;
  s_rx_queue[s_rx_head].rssi =
      (info != nullptr && info->rx_ctrl != nullptr) ? (int8_t)info->rx_ctrl->rssi : 0;
  s_rx_queue[s_rx_head].rx_ms = millis();
  memcpy((void*)s_rx_queue[s_rx_head].payload, data, (size_t)len);
  if (info != nullptr) {
    memcpy((void*)s_rx_queue[s_rx_head].mac, info->src_addr, 6);
  } else {
    memset((void*)s_rx_queue[s_rx_head].mac, 0, 6);
  }
  s_rx_head = next;
}

static void send_msg(uint8_t index, uint8_t flags) {
  EyeSyncMsg msg;
  fill_magic(msg.magic);
  msg.msg_type = EYE_SYNC_TYPE_GALLERY;
  msg.index    = index;
  msg.flags    = flags;
  msg.reserved = 0;

  esp_err_t r = esp_now_send(s_broadcast_addr,
                             (const uint8_t*)&msg, sizeof(msg));
#if EYE_SYNC_LOG
  Serial.printf("eye_sync: tx idx=%u flag=%s rc=%d\n",
                (unsigned)index,
                (flags & EYE_SYNC_FLAG_TAP) ? "tap" : "hb",
                (int)r);
#else
  (void)r;
#endif
}

static void send_settings(void) {
  const Settings&    s = settings();
  EyeSyncMsgSettings msg;
  fill_magic(msg.magic);
  msg.msg_type    = EYE_SYNC_TYPE_SETTINGS;
  msg.brightness  = s.brightness;
  msg.channel     = s.channel;
  msg.auto_change = s.auto_change;
  msg.revision    = s.revision;
  msg.dance       = s.dance;
  msg.beat_overlay = s.beat_overlay;
  msg.menu         = s.menu;
  (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
}

#if MUSIC_DANCE
// At every beat and whenever something happens, so the right eye never has to guess for long.
static void music_sync_tick(uint32_t now) {
  static uint32_t sent_ms = 0;
  static DanceCue sent    = {};
  uint32_t        ahead;
  const DanceCue  cue  = stage_cue(&ahead);
  const bool      news = cue.playing != sent.playing || cue.gone != sent.gone ||
                    cue.beat_ms != sent.beat_ms || cue.drop_ms != sent.drop_ms;
  if (now - sent_ms < (news ? 20u : 250u)) return;
  sent_ms = now;
  sent    = cue;
  EyeSyncMsgMusic msg;
  fill_magic(msg.magic);
  msg.msg_type   = EYE_SYNC_TYPE_MUSIC;
  msg.flags      = (uint8_t)(cue.playing | cue.known << 1 | cue.gone << 2);
  msg.count      = cue.count;
  msg.phrase     = cue.phrase;
  msg.gone_beats = cue.gone_beats;
  msg.drop       = cue.drop;
  msg.period     = (uint16_t)lroundf(cue.period_ms * 32);
  msg.beat_ms    = cue.beat_ms;
  msg.drop_ms    = cue.drop_ms;
  msg.ahead      = ahead;
  (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
}
#endif

static void settings_sync_tick(uint32_t now) {
  if (settings().revision != s_settings_revision) {
    s_settings_revision = settings().revision;
    s_settings_repeats  = SETTINGS_REPEATS;
    s_last_settings_ms  = now - SETTINGS_REPEAT_MS;
  }
  // While searching for networks the radio is on other channels.
  if (wifi_ota_scanning() || now - s_last_settings_ms < SETTINGS_REPEAT_MS) {
    return;
  }
  if (s_settings_repeats > 0) {
    s_settings_repeats--;
    s_last_settings_ms = now;
    send_settings();
  } else if (settings().channel != s_channel) {
    s_channel    = settings().channel;
    s_peer_heard = false;
    wifi_ota_leave();
    const esp_err_t r = esp_wifi_set_channel(s_channel, WIFI_SECOND_CHAN_NONE);
    Serial.printf("eye_sync: channel %u%s\n", s_channel, r == ESP_OK ? "" : " FAILED");
    if (r == ESP_OK) {
      settings_save_channel();
    }
  }
}

static void drain_one_rx(const EyeSyncRxSlot* slot) {
  const uint8_t* p   = slot->payload;
  uint8_t        len = slot->len;
  uint8_t        mac[6];
  memcpy(mac, (const void*)slot->mac, 6);

  if (len < 8 || p[0] != EYE_SYNC_MAGIC0 || p[1] != EYE_SYNC_MAGIC1 ||
      p[2] != EYE_SYNC_MAGIC2 || p[3] != EYE_SYNC_MAGIC3) {
    return;
  }

  uint8_t msg_type = p[4];

  const int rssi_16 = slot->rssi * 16;
  s_peer_rssi_16    = s_peer_heard ? s_peer_rssi_16 + (rssi_16 - s_peer_rssi_16) / 8 : rssi_16;
  s_peer_heard      = true;
  s_peer_ms         = slot->rx_ms;

  if (msg_type == EYE_SYNC_TYPE_GALLERY) {
    if (len != (int)sizeof(EyeSyncMsg)) {
      return;
    }
    EyeSyncMsg m;
    memcpy(&m, p, sizeof(EyeSyncMsg));
#if EYE_SYNC_LOG
    Serial.printf("eye_sync: rx idx=%u from=%02X:%02X:%02X:%02X:%02X:%02X flag=%s\n",
                  (unsigned)m.index, mac[0], mac[1], mac[2], mac[3], mac[4],
                  mac[5], (m.flags & EYE_SYNC_FLAG_TAP) ? "tap" : "hb");
#endif
    if (m.flags & EYE_SYNC_FLAG_TOUCHED) {
      eye_gallery_touched();
    }
    if (m.index == s_local_index) {
      return;
    }
    uint32_t since_local = (uint32_t)(millis() - s_last_local_change_ms);
    if (since_local < EYE_SYNC_RACE_GUARD_MS) {
#if EYE_SYNC_LOG
      Serial.println("eye_sync:   ignore (race-guard)");
#endif
      return;
    }
#if EYE_SYNC_ANIM_ENABLE
    const uint8_t prev_idx = s_local_index;
#endif
    eye_gallery_apply_remote_index(m.index);
    s_local_index = m.index;
#if EYE_SYNC_ANIM_ENABLE
    if (g_eye_side == EYE_SIDE_LEFT && m.index != prev_idx) {
      leader_publish_anim_epoch(m.index,
                                (uint8_t)(m.flags & EYE_SYNC_FLAG_TAP));
    }
#endif
    return;
  }

#if EYE_SYNC_ANIM_ENABLE
  if (msg_type == EYE_SYNC_TYPE_ANIM_SEED) {
    if (len != (int)sizeof(EyeSyncMsgAnimSeed)) {
      return;
    }
    EyeSyncMsgAnimSeed m;
    memcpy(&m, p, sizeof(m));

    uint32_t since_local = (uint32_t)(millis() - s_last_local_change_ms);
    // Phase C race guard: after a local tap, ignore peer traffic that might
    // carry the *previous* gallery index. For ANIM_SEED, a matching
    // gallery_idx is the leader's epoch for the style we *just* selected on
    // touch — it must not be dropped (leader only sends once).
    if (since_local < EYE_SYNC_RACE_GUARD_MS &&
        m.gallery_idx != s_local_index) {
      return;
    }
    if (g_eye_side == EYE_SIDE_LEFT) {
      return;
    }
    if (m.gallery_idx != s_local_index) {
      eye_gallery_apply_remote_index(m.gallery_idx);
      s_local_index = m.gallery_idx;
    }
    randomSeed(m.anim_seed);
    eye_anim_reset_epoch(m.anim_seed);
#if EYE_SYNC_ANIM_LOG
    Serial.printf("eye_sync: rx anim_seed idx=%u from=%02X:%02X:...\n",
                  (unsigned)m.gallery_idx, mac[0], mac[1]);
#endif
    return;
  }

  if (msg_type == EYE_SYNC_TYPE_ANIM_PULSE) {
    if (len != (int)sizeof(EyeSyncMsgAnimPulse)) {
      return;
    }
    EyeSyncMsgAnimPulse m;
    memcpy(&m, p, sizeof(m));
    if (m.gallery_idx != s_local_index) {
      return;
    }
    if (g_eye_side == EYE_SIDE_LEFT) {
      return;
    }
    eye_anim_on_pulse(m.step);
#if EYE_SYNC_ANIM_LOG
    Serial.printf("eye_sync: rx anim_pulse step=%u\n", (unsigned)m.step);
#endif
    return;
  }
#endif  // EYE_SYNC_ANIM_ENABLE

  if (msg_type == EYE_SYNC_TYPE_CONTACTS) {
    if (len != sizeof(EyeSyncMsgContacts)) return;
    EyeSyncMsgContacts m;
    memcpy(&m, p, sizeof(m));
    if (m.gallery_idx != s_local_index || m.gallery_idx >= EYE_GALLERY_NUM || m.count > 2) return;
    const uint8_t fx = eye_gallery[m.gallery_idx].fx;
    if (!fx_tracks_fingers(fx)) return;
    const FxContacts fingers{m.count, {{m.xy[0], m.xy[1]}, {m.xy[2], m.xy[3]}}, m.changed};
    fx_set_contacts(fx, fingers, true, stage_clock_ms());
    return;
  }

  if (msg_type == EYE_SYNC_TYPE_SPIN) {
    if (len != (int)sizeof(EyeSyncMsgSpin)) {
      return;
    }
    EyeSyncMsgSpin m;
    memcpy(&m, p, sizeof(m));
    fx_spin_follow({m.t, m.angle / 65536.0f, m.speed / 4096.0f, m.held != 0});
    return;
  }

  if (msg_type == EYE_SYNC_TYPE_MUSIC) {
    if (len != (int)sizeof(EyeSyncMsgMusic) || g_eye_side == EYE_SIDE_LEFT) {
      return;
    }
    EyeSyncMsgMusic m;
    memcpy(&m, p, sizeof(m));
    DanceCue cue;
    cue.playing    = m.flags & 1;
    cue.known      = m.flags & 2;
    cue.gone       = m.flags & 4;
    cue.count      = m.count;
    cue.phrase     = m.phrase;
    cue.gone_beats = m.gone_beats;
    cue.period_ms  = m.period / 32.0f;
    cue.beat_ms    = m.beat_ms;
    cue.drop_ms    = m.drop_ms;
    cue.drop       = m.drop;
    stage_receive(cue, m.ahead);
    return;
  }

  if (msg_type == EYE_SYNC_TYPE_SETTINGS) {
    if (len != (int)sizeof(EyeSyncMsgSettings)) {
      return;
    }
    EyeSyncMsgSettings m;
    memcpy(&m, p, sizeof(m));
    settings_receive({m.brightness, m.channel, m.auto_change, m.dance, m.beat_overlay, m.menu, m.revision});
    return;
  }

  if (msg_type == EYE_SYNC_TYPE_CLOCK) {
    if (len != (int)sizeof(EyeSyncMsgClock) || g_eye_side == EYE_SIDE_LEFT) {
      return;
    }
    EyeSyncMsgClock m;
    memcpy(&m, p, sizeof(m));
    // Counted from the arrival: this runs up to one frame later.
    const int32_t error = (int32_t)(m.clock_ms - slot->rx_ms - s_clock_offset_ms);
    if (error > 100 || error < -100) {
      s_clock_offset_ms += (uint32_t)error;
    } else {
      s_clock_offset_ms += (uint32_t)(error / 4);  // average out radio delays
    }
    return;
  }
}


void eye_sync_init(void) {
  WiFi.persistent(false);  // the WiFi password stays out of the NVS
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);    // asleep between beacons, a connected board misses ESP-NOW
  // Without a country the radio does not send on channels 12 and 13.
  if (esp_wifi_set_country_code(EYE_SYNC_COUNTRY, /*ieee80211d_enabled=*/false) != ESP_OK) {
    Serial.println("eye_sync: country FAILED");
  }
  s_channel           = settings().channel;
  s_settings_revision = settings().revision;
  if (esp_wifi_set_channel(s_channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
    Serial.printf("eye_sync: channel %u FAILED\n", s_channel);
  }

  esp_wifi_get_mac(WIFI_IF_STA, s_sta_mac);

  if (esp_now_init() != ESP_OK) {
#if EYE_SYNC_LOG
    Serial.println("eye_sync: esp_now_init FAILED");
#endif
    return;
  }

  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, s_broadcast_addr, 6);
  peer.channel = 0;  // the current one, also if the router changes it
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
#if EYE_SYNC_LOG
    Serial.println("eye_sync: add_peer FAILED");
#endif
    return;
  }

  esp_now_register_recv_cb(on_recv_cb);

  s_inited             = true;
  s_local_index        = 0;
  s_last_heartbeat_ms  = millis();
#if EYE_SYNC_ANIM_ENABLE
  s_last_anim_pulse_ms = millis();
  s_anim_step          = 0;
  if (g_eye_side == EYE_SIDE_LEFT) {
    leader_publish_anim_epoch(s_local_index, 0);
  }
#endif

#if EYE_SYNC_LOG
  Serial.printf("eye_sync: init ok ch=%d mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                s_channel, s_sta_mac[0], s_sta_mac[1], s_sta_mac[2],
                s_sta_mac[3], s_sta_mac[4], s_sta_mac[5]);
#endif
}

void eye_sync_tick(void) {
  if (!s_inited) {
    return;
  }
  while (s_rx_tail != s_rx_head) {
    EyeSyncRxSlot slot;
    memcpy(&slot, (const void*)&s_rx_queue[s_rx_tail], sizeof(EyeSyncRxSlot));
    s_rx_tail = (uint8_t)((s_rx_tail + 1u) % EYE_SYNC_RX_QSIZE);
    drain_one_rx(&slot);
  }

  uint32_t now = millis();
  if ((uint32_t)(now - s_last_heartbeat_ms) >= EYE_SYNC_HEARTBEAT_MS) {
    send_msg(s_local_index, /*flags=*/0);
    send_settings();  // for a board that was off during a change
    s_last_heartbeat_ms = now;
  }
  settings_sync_tick(now);

  // A clock message that leaves late would set the other clock wrong.
  if (g_eye_side == EYE_SIDE_LEFT && !wifi_ota_scanning() &&
      (uint32_t)(now - s_last_clock_tx_ms) >= EYE_SYNC_CLOCK_PERIOD_MS) {
    s_last_clock_tx_ms = now;
    EyeSyncMsgClock msg;
    fill_magic(msg.magic);
    msg.msg_type = EYE_SYNC_TYPE_CLOCK;
    memset(msg.reserved, 0, sizeof(msg.reserved));
    msg.clock_ms = eye_sync_clock_ms();
    (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
  }

#if MUSIC_DANCE
  if (g_eye_side == EYE_SIDE_LEFT) music_sync_tick(now);
#endif

#if EYE_SYNC_ANIM_ENABLE
  if (g_eye_side == EYE_SIDE_LEFT) {
    if ((uint32_t)(now - s_last_anim_pulse_ms) >= (uint32_t)EYE_SYNC_ANIM_PULSE_MS) {
      s_last_anim_pulse_ms = now;
      s_anim_step++;
      eye_anim_on_pulse(s_anim_step);
      send_anim_pulse(s_local_index, s_anim_step);
    }
  }
#endif
}

void eye_sync_broadcast_index(uint8_t idx) {
  if (!s_inited) {
    return;
  }
  uint32_t now           = millis();
  s_local_index          = idx;
  s_last_local_change_ms = now;
  s_last_heartbeat_ms    = now;
  send_msg(idx, EYE_SYNC_FLAG_TAP);
#if EYE_SYNC_ANIM_ENABLE
  if (g_eye_side == EYE_SIDE_LEFT) {
    leader_publish_anim_epoch(idx, EYE_SYNC_FLAG_TAP);
  }
#endif
}

void eye_sync_broadcast_touch(void) {
  if (s_inited) {
    send_msg(s_local_index, EYE_SYNC_FLAG_TOUCHED);
  }
}

void eye_sync_broadcast_contacts(const FxContacts* fingers) {
  if (!s_inited) return;
  EyeSyncMsgContacts msg{};
  fill_magic(msg.magic);
  msg.msg_type = EYE_SYNC_TYPE_CONTACTS;
  msg.gallery_idx = s_local_index;
  msg.count = fingers->count;
  msg.changed = fingers->changed;
  for (int i = 0; i < msg.count; i++) {
    msg.xy[2*i] = fingers->point[i].x;
    msg.xy[2*i+1] = fingers->point[i].y;
  }
  (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
}

void eye_sync_broadcast_spin(void) {
  FxSpin spin;
  if (!s_inited || !fx_spin_state(&spin)) {
    return;
  }
  EyeSyncMsgSpin msg;
  fill_magic(msg.magic);
  msg.msg_type = EYE_SYNC_TYPE_SPIN;
  msg.held     = spin.held;
  msg.speed    = (int16_t)lroundf(spin.speed * 4096);
  msg.t        = spin.t;
  msg.angle    = (int32_t)lroundf(remainderf(spin.angle, 1) * 65536);
  // Broadcasts are not acknowledged. Letting go must arrive; the second one is ignored.
  for (int i = spin.held ? 1 : 0; i < 2; i++) {
    (void)esp_now_send(s_broadcast_addr, (const uint8_t*)&msg, sizeof(msg));
  }
}

uint32_t eye_sync_clock_ms(void) { return millis() + s_clock_offset_ms; }

uint8_t eye_sync_channel(void) { return s_channel; }

bool eye_sync_settings_pending(void) {
  return s_settings_repeats > 0 || settings().revision != s_settings_revision ||
         settings().channel != s_channel;
}

bool eye_sync_peer(int* rssi) {
  *rssi = s_peer_rssi_16 / 16;
  return s_peer_heard && millis() - s_peer_ms < PEER_TIMEOUT_MS;
}

#else  // EYE_SYNC_ENABLE == 0 — fallback no-ops, no WiFi code linked.

void eye_sync_init(void)                    {}
void eye_sync_tick(void)                    {}
void eye_sync_broadcast_index(uint8_t idx)  { (void)idx; }
void eye_sync_broadcast_touch(void)         {}
void eye_sync_broadcast_spin(void)          {}
void eye_sync_broadcast_contacts(const FxContacts*) {}
uint32_t eye_sync_clock_ms(void)            { return millis(); }
uint8_t eye_sync_channel(void)              { return EYE_SYNC_CHANNEL; }
bool eye_sync_settings_pending(void)        { return false; }
bool eye_sync_peer(int* rssi)               { *rssi = 0; return false; }

#endif
