#include <Arduino.h>
#include <algorithm>
#include "fx_show.h"
#include "generated/crystal_wall.h"
#include "generated/flight_wall.h"
#include "generated/show_polar.h"
#include "generated/cloud_layer.h"
#include "generated/dragon_heat.h"
#include "generated/liquid_light.h"

#ifndef __clang__
#pragma GCC optimize("O2")
#endif

static_assert(sizeof(Show) <= FX_SIZE * FX_SIZE, "keep showcase in the shared FX buffer");

namespace {
// Each 8x4 block of the material maps is contiguous (tools/make_show.py).
inline int tile(int u, int v, int width) {
  return (v & ~3) * width + (u & ~7) * 4 + (v & 3) * 8 + (u & 7);
}

constexpr float tau = 6.283185307f;
float cycle(uint32_t t, int ms) { return (t % ms) / (float)ms; }
float wave(float x) { return sinf(x * tau); }
float mix(float a, float b, float w) { return a + (b - a) * w; }
float smooth(float x) {
  x = max(0.f, min(1.f, x));
  return x * x * (3 - 2 * x);
}
// Up within rise seconds, then slowly back, over after all seconds. Exactly 0 without a drop.
float burst(const FxFrame& f, float rise, float all) {
  return f.drop_s < all ? f.force * smooth(f.drop_s / rise) * (1 - smooth((f.drop_s - rise) / (all - rise))) : 0;
}
float noise(uint32_t seed) {
  seed ^= seed >> 16;
  seed *= 0x7feb352du;
  seed ^= seed >> 15;
  seed *= 0x846ca68bu;
  seed ^= seed >> 16;
  return (seed >> 8) / 8388608.f - 1.f;
}
uint16_t rgb(int r, int g, int b) {
  return ((min(255, r) & 248) << 8) | ((min(255, g) & 252) << 3) | (min(255, b) >> 3);
}
}  // namespace

// A filament contributes both a thin antialiased core and scattered light.
// Put the latter on a 4-pixel grid, away from the much hotter pixel loop.
void Show::Electric::arc(Pt p, Pt q, float power) {
  if (power < 1 || count >= (int)(sizeof(lines) / sizeof(*lines))) return;
  auto fixed = [](float x) { return (int16_t)((x + 159.5f) * 16); };
  Segment& s = lines[count++];
  s = {fixed(p.x), fixed(p.y), fixed(q.x), fixed(q.y), (uint16_t)power};
  const int x = s.x, y = s.y;
  if ((unsigned)x >= N * 16 || (unsigned)y >= N * 16) return;
  const int a = x & 63, b = y & 63, l = s.light;
  uint16_t* g = glow + (y >> 6) * Grid + (x >> 6);
  g[0] += l * (64 - a) * (64 - b) >> 12;
  g[1] += l * a * (64 - b) >> 12;
  g[Grid] += l * (64 - a) * b >> 12;
  g[Grid + 1] += l * a * b >> 12;
}

void Show::Electric::plasma(const FxFrame& f, const FxContacts& fingers) {
  const uint32_t t = f.t;
  const float roll = cycle(t, 9200);
  const float ms = max((int32_t)0, (int32_t)(t - last));
  last = t;
  // Half of the leaders can split off to a second finger. Let each bundle
  // stretch along the stroke, then fan back out when the finger lifts.
  for (int i = 0; i < 2; i++) {
    Stream& s = stream[i];
    if (fingers.count) {
      const auto& p = fingers.point[i < fingers.count ? i : 0];
      s.tip = {(p.x - 127.5f) * (N - 1) / 255, (p.y - 127.5f) * (N - 1) / 255};
      if (!s.pull) s.tail = s.tip;
      const float follow = 1 - expf(-ms / 105);
      s.tail.x = mix(s.tail.x, s.tip.x, follow);
      s.tail.y = mix(s.tail.y, s.tip.y, follow);
      s.pull = min(1.f, s.pull + ms / 115);
    } else {
      s.pull = max(0.f, s.pull - ms / 440);
    }
  }
  const float pull = smooth(stream[0].pull);
  const float charge = cycle(f.song + 6560, 8000);  // .82, where the shock front starts, is on the 1 of every fourth bar
  // A drop sets off the shock front.
  const bool drop = f.drop_s < 1.2f;
  const float fire = drop ? 1.6f * f.hit : smooth((charge - .68f) * 5) * smooth((1 - charge) * 10);
  const float flow = cycle(t, 2000);
  for (int i = 0; i < 13; i++) {
    const float phase = i * .38197f;
    const float a = roll + i / 13.f + .042f * wave(flow + phase);
    const float dx = wave(a + .25f), dy = wave(a);
    // Take alternate filaments so the free arcs still cover the whole rim.
    const Stream& s = stream[(i / 2) & 1];
    const float attract = (i & 1) ? pull : 0.f;
    const float light = (130 + 90 * wave(flow - phase) + 60 * fire + 110 * f.hit) *
                        (1 - .63f * pull) + 195 * attract;
    Pt prev = {}, veil = {};
    for (int j = 1; j <= 56; j++) {
      const float r = j * 3.f, f = j / 56.f;
      const float bend = f * (42 * wave(phase + f * .64f - flow) +
                               11 * wave(3 * phase - f * 2.4f + 2 * flow) +
                               4 * wave(f * 6 + phase - 3 * flow) + 2 * noise(81 * i + j));
      Pt tip = {r * dx - bend * dy, r * dy + bend * dx};
      if (attract) {
        // Keep the roots separate, bend their middle into the wake, and
        // pin the last segment exactly to the glass under the fingertip.
        const float bow = 4 * f * (1 - f);
        const float curve = .32f * bow;
        const float wake = bow * f;
        tip.x = mix(tip.x, f * s.tip.x + curve * tip.x + wake * (s.tail.x - s.tip.x), attract);
        tip.y = mix(tip.y, f * s.tip.y + curve * tip.y + wake * (s.tail.y - s.tip.y), attract);
      }
      arc(prev, tip, light * (1.3f - .5f * f));
      // A fainter stream peels away from the hotter leader.
      const float split = (f * (19 + 26 * wave(phase + f * 1.5f - flow)) + 4 * wave(f * 4 - flow)) *
                          (1 - attract * f);
      const Pt wisp = {tip.x + split * dy, tip.y - split * dx};
      arc(veil, wisp, (240 - light * .65f) * (.28f + f * .6f) * (1 - .6f * (pull - attract)));
      veil = wisp;
      if ((j + i) % 14 == 0) {
        Pt branch = tip;
        const float h = noise(i * 83 + j);
        for (int k = 1; k <= 18; k++) {
          const float w = h * 2 + wave(k * .13f + phase - flow) + 1.5f * noise(j * 817 + k);
          const Pt next = {branch.x + 2 * dx - w * dy, branch.y + 2 * dy + w * dx};
          arc(branch, next, light * (18 - k) / 30);
          branch = next;
        }
      }
      prev = tip;
    }
  }
  for (int i = 0; i < 512; i++) {
    const float u = i / 128.f;
    colors[i] = rgb(255 * u, 15 * u + 108 * max(0.f, u - 1), 85 * u + 57 * wave(u * .48f) + 99 * max(0.f, u - 1.6f));
  }
  // Paint a short incandescent wake on the glow grid before diffusion.
  for (const Stream& s : stream) {
    if (!pull) break;
    for (int k = 0; k < 32; k++) {
      const float u = k / 32.f;
      const int x = (int)((mix(s.tip.x, s.tail.x, u) + 161.5f) / 4);
      const int y = (int)((mix(s.tip.y, s.tail.y, u) + 161.5f) / 4);
      glow[y * Grid + x] += (uint16_t)(650 * pull * (1 - u));
    }
  }
  // An imploding core releases a shock front once per cycle.
  const float radius = 200 * smooth(drop ? f.drop_s / .7f : (charge - .82f) * 6);
  // At a drop the core swells to a big white ball that wobbles while it shrinks again.
  const float ball = 84 * burst(f, .13f, 2.6f);
  float wobble[Grid];
  if (ball > 0) for (int i = 0; i < Grid; i++) wobble[i] = wave(i * .037f + 2 * flow);
  for (int y = 0; y < Grid; y++) for (int x = 0; x < Grid; x++) {
    const float dx = x * 4 - 159.5f, dy = y * 4 - 159.5f;
    const float r = sqrtf(dx * dx + dy * dy), d = (r - radius) / 5;
    glow[y * Grid + x] += (uint16_t)((1650 + 3500 * fire) / (1 + r * r * .011f) +
                                     1350 * fire / (1 + d * d));
    if (ball > 0) {
      const float edge = ball * (1 + .09f * wobble[x] * wobble[Grid - 1 - y]) - r;
      glow[y * Grid + x] += (uint16_t)(1500 * smooth(.5f + edge / 30));
    }
  }
}

// Storm. A bolt grows along a deterministic, successively subdivided path.
// One comes on the 1 of every bar, in turns on the left and on the right display; the other one
// follows after half a beat.
//
// Touch: a bolt strikes the finger at once. Then more and more sparks hang on to it, also
// while it moves, and twice as fast while it rests. Lifted, it strikes from everywhere, and
// 240 ms later the lightning jumps over to the other eye. Never more than two strikes per
// second.
void Show::Electric::bolt(Pt from, Pt to, uint32_t seed, float grown, float power, float spread, bool branches) {
  constexpr int n = 64;
  Pt path[n + 1];
  path[0] = from;
  path[n] = to;
  const float dx = to.x - from.x, dy = to.y - from.y;
  spread *= sqrtf(dx*dx + dy*dy) / 300;
  for (int step = n / 2; step; step /= 2) {
    const float wide = 2.6f * spread * powf(step, .84f);
    for (int k = step; k < n; k += 2 * step) {
      const Pt a = path[k - step], b = path[k + step];
      path[k] = {(a.x + b.x) * .5f + wide * noise(seed + k), (a.y + b.y) * .5f + wide * noise(seed + k + 257)};
    }
  }
  const int head = min(n, (int)(grown * n));
  for (int k = 1; k <= head; k++) {
    arc(path[k-1], path[k], power * (1 + .25f * noise(seed + k)));
    if (!branches || k % 6) continue;
    Pt p = path[k];
    const float bx = noise(seed + k + 151), by = noise(seed + k + 321);
    for (int j = 0; j < min(22, 2 * (head - k)); j++) {
      const uint32_t key = seed + 71 * k + j;
      const Pt q = {p.x + bx * 3 + noise(key) * 2.8f, p.y + by * 3 + noise(key + 4096) * 2.8f};
      arc(p, q, power * (22 - j) / 55);
      p = q;
    }
  }
}

void Show::Electric::storm(const FxFrame& f, int side, const Hand& hand) {
  constexpr int interval = 2000;
  const uint32_t t = f.t;
  const bool drop = f.drop_s < 1.56f;
  const int event = drop ? 7 : f.song / interval;  // the bolts of a drop must not change: the song may hurry now
  const bool firstEye = (event & 1) == (side < 0);
  int ms = (int)(f.song % interval) - (firstEye ? 0 : 250);
  // Calm before the storm, then the drop strikes both eyes at once. A strike that would have
  // come at the same time is left out.
  float power0 = max(0.f, 1 - 1.6f * f.calm);
  if (drop) {
    ms = (int)(f.drop_s * 1000);
    power0 = mix(.6f, 1.7f, f.force);
  } else if (f.drop_s * 1000 < ms + 1560) {
    ms = -1;
  }
  const float pulse = ms < 0 ? 0.f : smooth(ms / 120.f) * expf(-ms / 510.f);
  const float echo = smooth((ms - 300) / 95.f) * smooth((820 - ms) / 425.f);
  float energy = (pulse + .35f * echo) * power0;

  const Pt finger = {hand.x * 150, hand.y * 150};
  if (hand.down) calm = min(1.f, calm + hand.dt / .15f);
  else calm = max(0.f, calm - hand.dt / 1.6f);
  if (strike.power) strike.age += hand.dt;
  if (strike.age > 1.6f) strike = {};
  const bool charged = hand.left && load > .25f;
  const float full = load;  // when it was lifted
  if (hand.down) load = min(1.f, load + hand.dt * (hand.vx*hand.vx + hand.vy*hand.vy > .25f ? .36f : .72f));
  else load = max(0.f, load - hand.dt / .4f);
  if ((hand.came || charged) && (!strike.power || strike.age > .5f)) {
    strike = {charged && hand.remote ? -.24f : 0.f, charged ? .75f + .35f * full : .62f, finger, t};
  }
  const float flash = strike.age < 0 ? 0 : strike.power * smooth(strike.age / .09f) * expf(-strike.age / .3f);
  if (!drop) energy *= 1 - smooth(calm);
  sky = 96 + (int)((drop ? mix(84, 330, f.force) : 84) * energy + 18 * wave(cycle(t, 4800))) + (int)(84 * flash + 26 * load);  // a drop lights up all clouds

  const float flow = cycle(t, 18100);
  for (int i = 0; i < N; i++) {
    cloudX[i] = 32 + (int)(21 * wave(flow) + 6 * wave(i * .004f + 2 * flow));
    cloudY[i] = 32 + (int)(17 * wave(flow + .25f) + 7 * wave(i * .005f - 3 * flow));
  }
  // Wiping pushes the clouds, most of all those next to the finger.
  if (hand.down) {
    wind.x -= (hand.x - hand.fromX) * 110;
    wind.y -= (hand.y - hand.fromY) * 110;
  } else {
    wind.x *= expf(-hand.dt / .9f);
    wind.y *= expf(-hand.dt / .9f);
  }
  wind.x = max(-55.f, min(55.f, wind.x));
  wind.y = max(-55.f, min(55.f, wind.y));
  if (!hand.active && fabsf(wind.x) + fabsf(wind.y) < .5f) wind = {};
  if (wind.x || wind.y) for (int i = 0; i < N; i++) {
    auto near = [&](float p) { const float d = (i - 159.5f - p) / 75; return .3f + .7f / (1 + d*d); };
    cloudX[i] = max(0, min(63, cloudX[i] + (int)(wind.x * near(finger.y))));
    cloudY[i] = max(0, min(63, cloudY[i] + (int)(wind.y * near(finger.x))));
  }
  for (int i = 0; i < 512; i++) {
    const float v = i / 155.f;
    colors[i] = rgb(67 * v * v + 18 * v, 53 * v * v + 36 * v, 194 * v);
  }
  if (hand.pull > 0) {
    // Sparks that jump to a new shape ten times per second and glide in between.
    // Soft from the first moment on, also while the clouds are being pushed.
    const float grow = smooth(hand.pull) * (.7f + .3f * load) * (hand.remote ? .6f : 1);
    const uint32_t beat = t / 100;
    const float part = smooth(cycle(t, 100));
    // From three to ten of them; each new one fades in.
    for (int i = 0; i < 10; i++) {
      const float there = min(1.f, 3 + 7 * load - i);
      if (there <= 0) break;
      const float a = i * .38197f + cycle(t, 16000) + .05f * noise(i);
      const Pt rim = {164 * wave(a + .25f), 164 * wave(a)};
      const float reach = mix(noise(beat * 7 + i), noise(beat * 7 + 7 + i), part) * .2f;
      // From the finger outwards, so that they always hang on to it.
      for (int k = 0; k < 2; k++) {
        const float light = (k ? part : 1 - part) * (150 + 170 * load) * grow * there;
        bolt(finger, rim, 977 * (beat + k) + 131 * i, .5f + .5f * load + reach, light, 1, false);
      }
    }
    const int gx = (int)((finger.x + 161.5f) / 4), gy = (int)((finger.y + 161.5f) / 4);
    glow[gy * Grid + gx] += (uint16_t)(9000 * grow * (.25f + load));
  }
  if (flash > .02f) {
    const Pt inner = {-163, strike.at.y * .4f};
    const float grown = strike.age / .11f, light = 620 * flash;
    if (hand.remote) bolt(inner, strike.at, strike.seed, grown, light, 1, true);
    else {
      const int n = strike.power > .7f ? 5 : 1;
      for (int i = 0; i < n; i++) {
        // The first one comes from the outer rim above the finger.
        const float a = -.13f + i / 5.f + .04f * noise(strike.seed + i);
        const Pt rim = {164 * wave(a + .25f), 164 * wave(a)};
        bolt(rim, strike.at, strike.seed + 311 * i, grown, i ? .6f * light : light, 1, i < 2);
      }
      // On to the other eye.
      if (n > 1) bolt(strike.at, inner, strike.seed + 7, grown - 1, light, 1, true);
    }
  }
  if (ms < 0 || ms > 1560 || energy <= 0) return;
  // Both ends meet the inner rim at the same height. A drop is three bolts side by side, a small
  // one less.
  const int bolts = drop ? 1 + (int)roundf(2 * f.force) : 1;
  for (int bolt = 0; bolt < bolts; bolt++) {
    const uint32_t seed = 391 * event + (side < 0 ? 7919 : 0) + 50021 * bolt;
    const float shift = bolt == 1 ? -88 : bolt == 2 ? 88 : 0;
    const Pt center = {-163, 42 * noise(event + 11) + shift};
    const Pt outer = {134 + 24 * noise(seed), bolt ? .4f * shift + 60 * noise(seed + 13) : 137 * noise(seed + 13)};
    Pt path[129];
    path[0] = firstEye ? outer : center;
    path[128] = firstEye ? center : outer;
    for (int step = 64; step; step /= 2) {
      const float spread = 1.65f * powf(step, .84f);
      for (int k = step; k < 128; k += 2 * step) {
        const Pt a = path[k - step], b = path[k + step];
        path[k] = {(a.x + b.x) * .5f + spread * noise(seed + k),
                   (a.y + b.y) * .5f + 1.6f * spread * noise(seed + k + 257)};
      }
    }
    const int head = min(128, ms * 128 / (drop ? 90 : 230));
    for (int k = 1; k <= head; k++) {
      const float power = (430 + 130 * noise(seed + k)) * energy;
      arc(path[k-1], path[k], power);
      if (k % (bolt ? 9 : 6)) continue;
      Pt p = path[k];
      const float dx = noise(seed + k + 151), dy = noise(seed + k + 321);
      for (int j = 0; j < min(36, head - k); j++) {
        const uint32_t key = seed + 71 * k + j;
        const Pt q = {p.x + dx * 3 + noise(key) * 2.8f,
                      p.y + dy * 3 + noise(key + 4096) * 2.8f};
        arc(p, q, power * (36 - j) / 85);
        p = q;
      }
    }
  }
}

void Show::Electric::diffuse() {
  auto blur = [](uint16_t* p, int step) {
    int prev = 0;
    for (int j = 0; j < Grid - 1; j++, p += step) {
      const int v = *p;
      *p = (prev + 2 * v + p[step]) >> 2;
      prev = v;
    }
  };
  for (int pass = 0; pass < 3; pass++) {
    for (int i = 0; i < Grid; i++) blur(glow + Grid * i, 1);
    for (int i = 0; i < Grid; i++) blur(glow + i, Grid);
  }
}

// Draw into strips so the full-resolution sharp cores need only 7.5 KiB.
void Show::Electric::paint(Strip& strip, bool column) const {
  const int first = strip.first;
  memset(strip.light, 0, sizeof(strip.light));
  for (int i = 0; i < count; i++) {
    const Segment& s = lines[i];
    int x = column ? s.y : s.x, y = column ? s.x : s.y;
    const int dx = (column ? s.v : s.u) - x, dy = (column ? s.u : s.v) - y;
    if (max(y, y + dy) < (first - 1) * 16 || min(y, y + dy) >= (first + Rows) * 16) continue;
    const int n = (max(abs(dx), abs(dy)) + 15) >> 4;
    for (int k = 0; k < n; k++) {
      const int u = x + dx * k / n, v = y + dy * k / n;
      if ((unsigned)u >= (N - 1) * 16) continue;
      for (int b = 0; b < 2; b++) {
        const int row = (v >> 4) + b - first;
        if ((unsigned)row >= Rows) continue;
        const int l = s.light * (b ? v & 15 : 16 - (v & 15));
        uint8_t* p = strip.light[row] + (u >> 4);
        p[0] = min(255, p[0] + (l * (16 - (u & 15)) >> 8));
        p[1] = min(255, p[1] + (l * (u & 15) >> 8));
      }
    }
  }
}

void Show::Electric::render(bool column, int index, uint16_t* out, int core) {
  Strip& strip = strips[core];
  const int first = render_block_first(index, N, Rows);
  if (strip.first != first) {
    strip.first = first;
    paint(strip, column);
  }
  const uint8_t* const arcs = strip.light[index - first];
  const uint8_t* light = arcs;
  uint8_t skyLine[N];
  if (sky) {
    light = skyLine;
    for (int i = 0; i < N; i++) {
      const int x = column ? index : i, y = column ? i : index;
      const int cloud = cloud_layer[384 * (x + cloudX[y]) + y + cloudY[x]];
      skyLine[i] = min(255, arcs[i] + ((cloud * sky) >> 8));
    }
  }
  const int stride = column ? Grid : 1, step = column ? 1 : Grid;
  const uint16_t* src = glow + (index >> 2) * step;
  auto sample = [&](const uint16_t* p) { return p[0] * (4 - (index & 3)) + p[step] * (index & 3); };
  int a = sample(src);
  for (int i = 0; i < N; i += 4) {
    src += stride;
    const int b = sample(src);
    for (int j = 0; j < 4; j++) {
      const int halo = (a * 4 + (b - a) * j) >> 5;
      out[i + j] = colors[min(511, light[i + j] + halo)];
    }
    a = b;
  }
}

// In a cylindrical tunnel the same wall goes past faster near the rim.
// The quarter-circle map fits in 72 KiB of flash. Smaller textures toward
// the vanishing point keep the intricate highlights from sparkling.
// Integral of smoothstep, including the time spent at full speed.
static float rampArea(float t, float duration) {
  const float u = min(1.f, t / duration);
  return duration * u*u*u * (1 - .5f*u) + max(0.f, t - duration);
}

// Both eyes integrate the same press and release times, independent of FPS.
// Travel is extra distance in seconds of normal flight, modulo one wall.
Show::Tunnel::Motion Show::Tunnel::at(uint32_t t) const {
  const float age = max((int32_t)0, (int32_t)(t - since)) * .001f;
  float pull, speed, extra;
  if (held) {
    const float run = max(0.f, age - .55f * (1 - start.pull));
    pull = mix(start.pull, 1, smooth(age / .48f));
    speed = mix(start.speed, 1, smooth(run / 2.45f));
    extra = start.speed * age + (1 - start.speed) * rampArea(run, 2.45f);
  } else {
    const float coast = min(age, 1.36f);
    pull = start.pull * (1 - smooth(age / 1.42f));
    speed = start.speed * (1 - smooth(coast / 1.36f));
    extra = start.speed * (coast - rampArea(coast, 1.36f));
  }
  return {pull, speed, fmodf(start.travel + 4.2f * extra, 5.3f)};
}

void Show::Tunnel::begin(const FxFrame& f, const FxContacts& fingers) {
  const uint32_t t = f.t;
  constexpr float strength = .40f;
  const float ms = max((int32_t)0, (int32_t)(t - last));
  // The shared clock starts over when the left eye does. Go on from the last
  // frame instead of waiting for the old press or release to come round again.
  // Small corrections of the clock catch up by themselves.
  if ((int32_t)(since - t) > 100) {
    start = at(last);
    since = t;
  }
  last = t;
  if (held != (fingers.count != 0)) {
    const uint32_t edge = fingers.changed && t - fingers.changed <= max(350.f, ms) ? fingers.changed : t;
    start = at(edge);
    since = edge;
    held = fingers.count != 0;
  }
  if (held) {
    float x = 0, y = 0;
    for (int i = 0; i < fingers.count; i++) {
      x += fingers.point[i].x - 127.5f;
      y += fingers.point[i].y - 127.5f;
    }
    // Like the preview, leave room for the ring around the fingertip.
    const float scale = 138.f / max(138.f * 255 * fingers.count / (N-1), sqrtf(x*x + y*y));
    const float ease = 1 - expf(-ms / 82);
    aimX = mix(aimX, x*scale, ease);
    aimY = mix(aimY, y*scale, ease);
  }
  Motion m = at(t);
  // A drop is a jump to full speed, two whole walls further (a small one: one), with a light from the depth.
  const float jump = f.drop_s < 3 ? f.force * smooth(f.drop_s / .25f) * (1 - smooth((f.drop_s - 1.2f) / 1.8f)) : 0;
  const float focus = smooth(strength / .45f), g = focus*m.pull;
  const float steer = mix(.52f*m.speed, m.pull, focus);
  if (f.drop_s < 3) {
    m.speed = max(m.speed, jump);
    m.travel += (f.force < .75f ? 5.3f : 10.6f) / 1.975f * (rampArea(f.drop_s, .25f) - rampArea(max(0.f, f.drop_s - 1.2f), 1.8f));
  }
  const float roll = -cycle(t, 14600), bend = cycle(f.song, 8000);  // furthest out on the 1 of every second bar
  cx = N/2 + (int)(mix(26 * wave(bend), aimX, steer) * (1 - jump));
  cy = N/2 + (int)(mix(22 * wave(cycle(t, 5300)), aimY, steer) * (1 - jump));
  const float travel = cycle(t, 5300) + m.travel / 5.3f;
  const float throat = 12 + strength*g*(23 - 9*m.speed + 1.6f*wave(cycle(t, 4245)));
  const float span = m.speed*(.4f + .6f*m.speed)*(1 + 4.2f*m.speed)/5.2f;
  lens = g > 0;
  const float ball = 72 * burst(f, .12f, 2.2f), front = 330 * f.drop_s / .8f;
  blaze = ball > 0;
  if (blaze) for (int r = 0; r < Radii; r++) {
    const float d = (r - front) / 14;
    const float x = 1.3f * smooth((ball - r) / 70 + .4f) + (f.drop_s < 1 ? 1.2f * f.hit / (1 + d*d) : 0);
    light[r] = rgb(330 * x, 230 * x * x, 300 * x);
  }
  float arms[64], rays[64];
  if (lens) for (int a = 0; a < 64; a++) {
    arms[a] = wave(a/32.f);
    rays[a] = wave(3*a/64.f);
  }
  for (int r = 0; r < Radii; r++) {
    const float z = logf(164.f / (r + 4));
    const float h = (r - 12) / (42 + 3*m.speed);
    const float lensTwist = strength*g*(455 - 128*m.speed)/(1 + h*h);
    twist[r] = (int)(-1024 * roll + 80*z + 42*wave(z*.27f + bend) + lensTwist);
    depth[r] = (int)(-304*z - 512*travel + .42f*lensTwist);
    const float exposure = span*(.24f + .76f*smooth((r-28)/102.f));
    blur[r] = (uint8_t)(exposure < .275f ? exposure*32/.275f : 32 + (exposure-.275f)*32/.725f);
    if (!lens || r >= Rim) continue;
    const float d = r - throat;
    auto peak = [](float x) { return 1/(1+x*x); };
    const float fade = mix(1, smooth((d+1.5f)/3.2f), g);
    shade[r] = (int)(32*fade*(1-.42f*strength*g*peak((r-12-27*strength)/22)) + .5f);
    const float disc = g*(1.55f*peak((d-2)/1.45f) + .59f*peak((d-5)/6.7f));
    const int arm = (int)(64*(.11f*r/tau-cycle(t,2417))/2);
    const int ray = (int)(64*(cycle(t,3696)+.087f*r/tau)/3);
    for (int a=0; a<64; a++) {
      const float filament = peak((r-12-strength*(30-8*m.speed)-6*arms[(a+arm)&63])*.29f);
      const float fire = (disc*(1+.29f*rays[(a+ray)&63])+g*.68f*filament)*(.5f+.5f*strength)*fade;
      gold[r][a] = rgb(314*fire, 144*fire+32*fire*fire, 48*fire*fire);
    }
  }
  for (int a = 0; a < 1024; a++)
    warp[a] = (int)(33 * wave(3 * a / 1024.f - bend) + 10 * wave(7 * a / 1024.f + bend));
}

static inline uint32_t mix565(uint32_t a, uint32_t b, int weight) {
  a = (a | a<<16) & 0x07e0f81f;
  b = (b | b<<16) & 0x07e0f81f;
  const uint32_t c = ((a*(32-weight) + b*weight)>>5) & 0x07e0f81f;
  return (c | c>>16) & 65535;
}

void Show::Tunnel::render(bool column, int index, uint16_t* out) {
  const int dy = 2 * index - (N - 1);
  const int from = (N - 1 - (int)sqrtf(N * N - dy * dy)) / 2;
  memset(out, 0, from * sizeof(*out));
  memset(out + N - from, 0, from * sizeof(*out));
  for (int i = from; i < N - from; i++) {
    const int x = (column ? index : i) - cx, y = (column ? i : index) - cy;
    const int ax = x < 0 ? -1-x : x, ay = y < 0 ? -1-y : y;
    // At large steering offsets use the same polar map at half scale.
    const bool far = ax >= 192 || ay >= 192;
    const int q = show_polar[(ax >> far)*192 + (ay >> far)];
    const int r = (q & 255) << far;
    int a = q >> 8;
    if (x < 0) a = 511 - a;
    if (y < 0) a = 1023 - a;
    const int u = (a + twist[r]) & 255, v = (depth[r] + warp[a]) & 511;
    const int b = blur[r];
    uint32_t c;
    if (b < 32) {
      c = r > 94 ? crystal_wall[tile(u, v, 256)] :
          r > 44 ? crystal_wall[131072 + tile(u >> 1, v >> 1, 128)] :
                   crystal_wall[163840 + tile(u >> 2, v >> 2, 64)];
      if (b) c = mix565(c, flight_wall[tile(u,v>>2,256)], b);
    } else {
      c = flight_wall[32768 + tile(u,v>>3,256)];
      if (b < 64) c = mix565(flight_wall[tile(u,v>>2,256)], c, b-32);
    }
    if (r < Rim) {
      int l = min(32, max(0, (r - 12) * 2 / 3));
      if (lens) l = l * shade[r] >> 5;
      c = (((c & 0xf81f) * l >> 5) & 0xf81f) | (((c & 0x7e0) * l >> 5) & 0x7e0);
      if (lens) {
        const int fire = gold[r][a>>4];
        c = min(0xf800, (int)(c&0xf800)+(fire&0xf800)) |
            min(0x07e0, (int)(c&0x07e0)+(fire&0x07e0)) |
            min(31, (int)(c&31)+(fire&31));
      }
    }
    if (blaze) {
      const int l = light[r];
      c = min(0xf800, (int)(c&0xf800)+(l&0xf800)) | min(0x07e0, (int)(c&0x07e0)+(l&0x07e0)) |
          min(31, (int)(c&31)+(l&31));
    }
    out[i] = c;
  }
}

// Use the shared blink as a trigger. The heavy lid needs several frames
// to cross the full panel, even at low frame rates.
float Show::Dragon::lidOpening(const FxFrame& f) {
  constexpr uint32_t closeMs = 160, holdMs = 100, openMs = 260;
  if (!blinking) {
    if (f.open == 256) return 1.f;
    blinkStart = f.t;
    blinking = true;
  }
  const uint32_t elapsed = f.t - blinkStart;
  if (elapsed < closeMs) return 1.f - smooth((float)elapsed / closeMs);
  if (elapsed < closeMs + holdMs) return 0.f;
  if (elapsed >= closeMs + holdMs + openMs) blinking = false;
  return smooth((float)(elapsed - closeMs - holdMs) / openMs);
}

// A slit contracts against the fibres of the iris. The fibres slide apart
// as it dilates, while reflections stay on the curved surface above them.
//
// Touch: the whole iris arranges itself around the finger, and the pupil contracts under
// it, the more the longer it rests while the fire builds up. Lifted, it bursts open. Two
// fingers turn the slit.

void Show::Dragon::begin(const FxFrame& f, int side, const Hand& hand) {
  const float fire = cycle(f.song + 5600, 8000);  // .7, where it flares up, is on the 1 of every fourth bar
  const float own = max(smooth((fire - .54f) * 7) * smooth((1 - fire) * 4), min(1.6f, .75f * hand.charge + 1.6f * hand.burst));
  const float flare = max(own, f.hit);
  const float open = .5f + .5f * wave(cycle(f.t + 1000, 4000));  // widest on the 1 of every second bar
  // At a drop the slit snaps shut to a line, and a wave of fire runs out of it.
  const float width = mix(11 + 25 * open + 26 * own + .013f * f.pupil, 6, f.hit);
  // It goes into the table of the heat: this picture is too large to ask for it in every pixel.
  const float blast = burst(f, .1f, 3);
  auto blaze = [&](float x) {
    const float front = 420 * f.drop_s - fabsf(x);  // so far behind the front
    return front <= 0 ? 0 : (int)(blast * (75 + 300 * expf(-front / 50)) * smooth(front / 12));
  };
  const float opening = lidOpening(f);
  const float lidTop = (Size + 16) * (1 - opening) - 16;
  const float curvature = .0009f * wave(opening * .5f);
  cx = Size / 2 + side * (f.gazeX - 512) / 26 - 3;
  cy = Size / 2 + (f.gazeY - 512) / 26;
  const float look = smooth(hand.pull);
  // Both eyes look the same way. Mirrored like the rest of the scene, they would squint.
  const float same = hand.remote ? -1 : 1, handX = same * hand.x;
  if (hand.active) {
    // Close to the rim there would be no room left for the fibres.
    const float far = sqrtf(hand.x*hand.x + hand.y*hand.y), keep = far > .7f ? .7f / far : 1;
    Spread::make(node, Size, cx, cy, handX * keep, hand.y * keep, Size / 2, same * hand.twist, look);
  }
  // The reflection is on the surface above and moves less.
  cx = (int)mix(cx, Size / 2 + 50 * handX, look);
  cy = (int)mix(cy, Size / 2 + 50 * hand.y, look);
  dx = cx + side * (int)(-61 + 8 * wave(cycle(f.t, 9200)));
  dy = cy - 93 + (int)(6 * wave(cycle(f.t, 6700)));
  for (int i = 0; i < Size; i++) {
    const float h = (i - cy) / 198.f;
    pupil[i] = (int16_t)(width * (1 - h*h) * 16);
    const float x = i - cx;
    const float stretch = (width - 39) * wave(x / 500) * .52f;
    tex[i] = max(0, min(511, (int)(256 + x - stretch)));
    heat[i] = (int)(19 * wave(fabsf(x) / 155 - fire * 3) + 10 * wave(x / 72 + 2 * fire));
    if (blast > 0) heat[i] += blaze(x);
    lid[i] = (int)(lidTop + x*x * curvature);
  }
  touched = hand.active;
  last = blast > 0 ? Hottest - 1 : 511;
  if (touched) {
    const float held = look * hand.charge;
    const float full = max(6.f, mix(width, 30 - 17 * hand.charge, look) + 80 * hand.burst);
    const float tall = 198 - 60 * held;
    for (int i = 0; i < 2 * Size; i++) {
      const float x = i - Size, h = x / tall;
      wide[i] = (int16_t)(max(-1000.f, full * (1 - h*h)) * 16);
      const float stretch = (full - 39) * wave(x / 500) * .52f;
      column[i] = max(0, min(511, (int)(256 + x - stretch)));
      glow[i] = (int)(19 * wave(fabsf(x) / 155 - fire * 3) + 10 * wave(x / 72 + 2 * fire));
      if (blast > 0) glow[i] += blaze(x);
    }
  }
  for (int i = 0; i < (blast > 0 ? Hottest : 512); i++) {
    const float u = max(0.f, (i - 26) / 185.f) * (1 + flare * .32f);
    colors[i] = rgb(478 * u, 218 * u * u, 24 * u + 354 * max(0.f, u - 1.05f));
  }
}

// Color at a place of the touched iris, from its middle.
inline uint32_t Show::Dragon::iris(int u, int v) const {
  u += Size;
  v += Size;
  const int edge = abs(u - Size) * 16 - wide[v];
  if (edge <= 0) return 0;
  const int row = v - Size + 256;
  const int material = dragon_heat[column[u] * 512 + (row < 0 ? 0 : row > 511 ? 511 : row)];
  return colors[min(last, max(0, material + glow[u] + 30 + max(0, 53 - (edge >> 3))))];
}

// A loop of its own, because this is the largest picture of all: asking for the touch in
// every pixel cost a quarter of the frame rate. Not a template either: the compiler does not
// apply the O2 above to those.
void Show::Dragon::renderTouched(bool column, int index, uint16_t* out) {
  const int offset = 2 * index - (Size - 1);
  const int from = (Size - 1 - (int)sqrtf(Size * Size - offset * offset)) / 2;
  memset(out, 0, from * sizeof(*out));
  memset(out + Size - from, 0, from * sizeof(*out));
  Spread::Line line(node, Size, column, index);
  for (int i = from; i < Size - from; i++) {
    const int x = column ? index : i, y = column ? i : index;
    int u, v;
    line.at(i, u, v);
    uint32_t c = iris(u, v);
    const int sx = x - dx, sy = y - dy;
    if ((unsigned)(sx + 40) < 80 && (unsigned)(sy + 40) < 80) {
      const int d = sx*sx + sy*sy;
      if (d < 1024) {
        const int l = min(32, 4400 / (d + 4) - 4);
        c = 0xffff - (((((0xffff - c) & 0xf81f) * (32 - l) >> 5) & 0xf81f) |
                      ((((0xffff - c) & 0x07e0) * (32 - l) >> 5) & 0x07e0));
      }
      if ((sx - 23)*(sx - 23) + (sy - 17)*(sy - 17) < 15) c = 0xffff;
    }
    const int light = y - lid[x];
    if (light < 16) {
      c = light <= 0 ? 0 : (((c & 0xf81f) * light >> 4) & 0xf81f) |
                            (((c & 0x07e0) * light >> 4) & 0x07e0);
    }
    out[i] = c;
  }
}

void Show::Dragon::render(bool column, int index, uint16_t* out) {
  const int offset = 2 * index - (Size - 1);
  const int from = (Size - 1 - (int)sqrtf(Size * Size - offset * offset)) / 2;
  memset(out, 0, from * sizeof(*out));
  memset(out + Size - from, 0, from * sizeof(*out));
  for (int i = from; i < Size - from; i++) {
    const int x = column ? index : i, y = column ? i : index;
    const int edge = abs(x - cx) * 16 - pupil[y];
    uint32_t c = 0;
    if (edge > 0) {
      const int material = dragon_heat[tex[x] * 512 + 256 + y - cy];
      const int ring = max(0, 53 - (edge >> 3));
      c = colors[material + heat[x] + 30 + ring];
    }
    const int sx = x - dx, sy = y - dy;
    if ((unsigned)(sx + 40) < 80 && (unsigned)(sy + 40) < 80) {
      const int d = sx*sx + sy*sy;
      if (d < 1024) {
        const int l = min(32, 4400 / (d + 4) - 4);
        c = 0xffff - (((((0xffff - c) & 0xf81f) * (32 - l) >> 5) & 0xf81f) |
                      ((((0xffff - c) & 0x07e0) * (32 - l) >> 5) & 0x07e0));
      }
      if ((sx - 23)*(sx - 23) + (sy - 17)*(sy - 17) < 15) c = 0xffff;
    }
    const int light = y - lid[x];
    if (light < 16) {
      c = light <= 0 ? 0 : (((c & 0xf81f) * light >> 4) & 0xf81f) |
                            (((c & 0x07e0) * light >> 4) & 0x07e0);
    }
    out[i] = c;
  }
}

// Fluid metal. Smooth union of moving spheres, projected onto the glass.
// Evaluate the signed distance and normal at each vertex, then interpolate
// both for the specular environment lookup. Small satellites break away.
//
// Touch: wiping drags the metal along like a liquid. A resting finger draws the drops
// together, two fingers pull them apart. Lifted, they splash away and swing back.
void Show::Chrome::begin(const FxFrame& f, const Hand& hand, const FxContacts& fingers) {
  const uint32_t t = f.t;
  // At a drop the metal bursts: everything flies apart, whirls, and flows together again.
  // It leaps a little on the 1 of every second bar, too.
  const float in = (f.song % 4000) / 1000.f, leap = smooth(in / .18f) * (1 - smooth((in - .18f) / 1.3f));
  const float blast = max(burst(f, .22f, 3.2f), .3f * leap), left = f.drop_s < 3.2f ? 1 - f.drop_s / 3.2f : 0;
  // After a small one it swings back.
  const float whirl = f.force < 1 ? 0.15f * blast : f.drop_s < 3.2f ? 0.15f * (1 - left*left*left) : 0;
  struct Drop { float x, y, radius, inv; } drops[14];
  int count = 12;
  fluid.step(hand);
  const float spin = cycle(t, 12300), flow = cycle(t, 5700);
  drops[0] = {13 * wave(flow), 13 * wave(spin), 73 + 9 * wave(flow + .25f) - 26 * blast};
  for (int i = 1; i < 12; i++) {
    const float a = i * .38197f + spin + whirl + .033f * wave(i * .15f + flow);
    const float pulse = wave(i * .37f + flow);
    const float dist = (i < 6 ? 75 + 22 * pulse : 110 + 30 * pulse) + (i < 6 ? 34 : 20) * blast;
    drops[i] = {dist * wave(a + .25f), dist * wave(a),
                i < 6 ? 43 + 8 * wave(i * .6f + flow) : 11 + 5 * wave(i * .7f + flow) + 12 * blast};
  }
  if (hand.active) {
    const float pull = smooth(hand.pull);
    Pt tip[2] = {{hand.x * 160, hand.y * 160}, {}};
    if (fingers.count > 1) for (int i = 0; i < 2; i++) {
      tip[i] = {(fingers.point[i].x - 127.5f) * 1.25f, (fingers.point[i].y - 127.5f) * 1.25f};
    }
    for (int i = 0; i < 12; i++) {
      Drop& p = drops[i];
      const Pt& to = tip[fingers.count > 1 ? i & 1 : 0];
      const float wx = to.x - p.x, wy = to.y - p.y;
      if (hand.left) {
        // Away from the finger, small drops faster.
        const float sx = p.x + off[i].x - to.x, sy = p.y + off[i].y - to.y;
        const float a = i * .38197f, r = sqrtf(sx*sx + sy*sy) + 8;
        const float push = hand.burst * (p.radius < 20 ? 1500 : 800);
        speed[i].x += push * (.6f * sx / r + .5f * wave(a + .25f));
        speed[i].y += push * (.6f * sy / r + .5f * wave(a));
      }
      const float part = pull * (.18f + .62f * hand.charge) * (hand.down ? 1 : 0);
      const float stiff = p.radius < 20 ? 90 : 55, damp = hand.down ? 11 : 3.2f;
      for (float left = hand.dt; left > 0; left -= .01f) {
        const float h = min(.01f, left);
        speed[i].x += (stiff * (wx * part - off[i].x) - damp * speed[i].x) * h;
        speed[i].y += (stiff * (wy * part - off[i].y) - damp * speed[i].y) * h;
        off[i].x += speed[i].x * h;
        off[i].y += speed[i].y * h;
      }
      p.x += off[i].x;
      p.y += off[i].y;
    }
    // Metal climbs up to the finger itself.
    for (int i = 0; i < max(1, (int)fingers.count) && pull > .05f; i++) {
      drops[count++] = {tip[i].x, tip[i].y, pull * (24 + 24 * hand.charge)};
    }
  } else {
    for (int i = 0; i < 12; i++) off[i] = speed[i] = {};
  }
  for (int i = 0; i < count; i++) drops[i].inv = 1.f / drops[i].radius;
  const float curve = .21f + .10f * wave(flow);
  const float sn = wave(spin + whirl), cs = wave(spin + whirl + .25f);
  float ripple[Grid];
  for (int i = 0; i < Grid; i++) ripple[i] = wave(i / 37.f + flow) * (1 + 1.5f * blast);
  for (int y = 0; y < Grid; y++) for (int x = 0; x < Grid; x++) {
    float u = 4*x - 159.5f + 4 * ripple[y];
    float v = 4*y - 159.5f + 4 * ripple[x];
    float bowX = 0, bowY = 0;
    if (fluid.moving) {
      constexpr float cell = 4 * (Fluid::N - 1) / 320.f;
      u += Fluid::at(fluid.dx, x * cell, y * cell) * (4 / cell);
      v += Fluid::at(fluid.dy, x * cell, y * cell) * (4 / cell);
      // Waves in front of and behind the finger.
      bowX = .035f * Fluid::at(fluid.u, x * cell, y * cell);
      bowY = .035f * Fluid::at(fluid.v, x * cell, y * cell);
    }
    float d = -500, nx = 0, ny = 0, inv = 0;
    for (int i = 0; i < count; i++) {
      const Drop& p = drops[i];
      const float dx = u - p.x, dy = v - p.y;
      // Quadratic approximation to the signed distance near the surface.
      const float h = (p.radius*p.radius - dx*dx - dy*dy) * (.5f * p.inv);
      const float k = p.radius < 20 ? 13 : 43;
      if (h < d - k) continue;
      const float blend = min(1.f, .5f + .5f*(h-d)/k);
      d = mix(d, h, blend) + k * blend * (1-blend);
      nx = mix(nx, dx * p.inv, blend);
      ny = mix(ny, dy * p.inv, blend);
      inv = mix(inv, p.inv, blend);
    }
    if (d < -8) {
      field[y * Grid + x] = {0, 0, -256};
      continue;
    }
    nx += curve * ripple[y];
    ny -= curve * ripple[x];
    if (fluid.moving) {
      nx += bowX;
      ny += bowY;
    }
    const float scale = 127 * 32 / sqrtf(max(.05f, nx*nx + ny*ny + 2 * max(0.f,d) * inv));
    field[y * Grid + x] = {(int16_t)((nx*cs - ny*sn) * scale),
                           (int16_t)((ny*cs + nx*sn) * scale),
                           (int16_t)(max(-100.f, d) * 32)};
  }
}

void Show::Chrome::render(bool column, int index, uint16_t* out) {
  const int step = column ? 1 : Grid, stride = column ? Grid : 1;
  const Normal* p = field + (index >> 2) * step;
  auto sample = [&](const Normal* q) {
    const int a = 4 - (index & 3), b = index & 3;
    return Normal{(int16_t)(a*q->x + b*q[step].x), (int16_t)(a*q->y + b*q[step].y),
                  (int16_t)(a*q->d + b*q[step].d)};
  };
  Normal a = sample(p);
  for (int i = 0; i < N; i += 4) {
    p += stride;
    const Normal b = sample(p);
    for (int j = 0; j < 4; j++) {
      const int d = (4-j)*a.d + j*b.d;
      if (d < 0) out[i+j] = 0;
      else {
        const int u = 128 + (((4-j)*a.x + j*b.x) >> 9);
        const int v = 128 + (((4-j)*a.y + j*b.y) >> 9);
        out[i+j] = liquid_light[tile(u, v, 256)];
      }
    }
    a = b;
  }
}

void Show::begin(uint8_t fx, const FxFrame& f, int side, const FxContacts& fingers, const Hand& hand, bool firstFrame) {
  mirror = side < 0;
  if (fx == FX_CHROME) {
    if (firstFrame) chrome.fluid.reset();
    chrome.begin(f, hand, fingers);
  }
  if (fx == FX_DRAGON) {
    if (firstFrame) dragon.blinking = false;
    dragon.begin(f, side, hand);
  }
  if (fx == FX_DMT) {
    if (firstFrame) {
      tunnel.last = f.t - 40;
      tunnel.since = f.t;
      tunnel.held = false;
      tunnel.start = {};
      tunnel.aimX = tunnel.aimY = 0;
    }
    tunnel.begin(f, fingers);
  }
  if (fx == FX_PLASMA || fx == FX_STORM) {
    for (auto& strip : electric.strips) strip.first = -RENDER_STRIP_LINES;  // none
    electric.count = 0;
    memset(electric.glow, 0, sizeof(electric.glow));
    electric.sky = 0;
    if (fx == FX_PLASMA) {
      if (firstFrame) {
        electric.last = f.t - 40;
        for (auto& s : electric.stream) s = {};
      }
      electric.plasma(f, fingers);
    } else {
      if (firstFrame || hand.fresh) {
        electric.strike = {};
        electric.calm = electric.load = 0;
        electric.wind = {};
      }
      electric.storm(f, side, hand);
    }
    electric.diffuse();
  }
}

void Show::render(uint8_t fx, bool column, int index, uint16_t* out, int core) {
  const int width = fx == FX_DRAGON ? FX_DRAGON_SIZE : N;
  if (mirror && column) index = width - 1 - index;
  if (fx == FX_CHROME) chrome.render(column, index, out);
  else if (fx == FX_DRAGON) {
    if (dragon.touched) dragon.renderTouched(column, index, out);
    else dragon.render(column, index, out);
  }
  else if (fx == FX_DMT) tunnel.render(column, index, out);
  else electric.render(column, index, out, core);
  if (mirror && !column) std::reverse(out, out + width);
}
