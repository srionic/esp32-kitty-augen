#include <Arduino.h>
#include "config.h"
#include "fx_aurora.h"

#ifndef __clang__
#pragma GCC optimize("O2")
#endif

static_assert(FX_AURORA_SIZE == PANEL_WIDTH, "Aurora draws at panel resolution");
static_assert(sizeof(Aurora) <= FX_SIZE * FX_SIZE, "must fit the existing FX scratch buffer");

namespace {
float mix(float a, float b, float t) { return a + t * (b - a); }
float ease(float x) {
  x = min(1.f, max(0.f, x));
  return x * x * (3 - 2 * x);
}

struct Tint { float r, g, b; };
constexpr Tint colors[][2] = {
  {{0, 0.82f, 1}, {1, 0.04f, 0.45f}},
  {{0.20f, 0.08f, 1}, {1, 0.37f, 0.01f}},
  {{0, 1, 0.58f}, {0.6f, 0.04f, 1}},
};

// Bright cores turn white. Leave one spare bit per channel for adding the sheets.
uint32_t pigment(Tint a, Tint b, float f, float v) {
  const float white = max(0.f, v - 0.87f) * 1.40f;
  auto channel = [&](float x, float y, int scale) {
    return (uint32_t)(min(1.f, mix(x, y, f) * v + white) * scale + 0.5f);
  };
  return channel(a.r, b.r, 31) << 16 | channel(a.g, b.g, 63) << 8 | channel(a.b, b.b, 31);
}
inline void add(uint8_t& p, int light) { p = min(255, p + light); }
}  // namespace

void Aurora::begin(uint32_t t, uint32_t song, bool column, int side, float turns, const int16_t (&sine)[1024]) {
  // Interpolate the shared sine table. Whole steps move the tips by over
  // a pixel and make the fine strands shimmer as the shape turns.
  auto wave = [&](float angle) {
    const float phase = angle * 1024;
    const int i = (int)floorf(phase);
    return mix(sine[i & 1023], sine[(i + 1) & 1023], phase - i) / 16384;
  };
  for (Strip& strip : strips) strip.first = -Rows;  // none
  memset(glow, 0, sizeof(glow));
  const float time = (t % 24000) * 0.001f;
  // Musical time: a new shape is there on the 1 of every fourth bar.
  const int scene = song / 8000 % 3, next = (scene + 1) % 3;
  const float fade = ease((song % 8000 * 0.001f - 4) / 4);
  const float slit = scene == 2 ? 1 - fade : next == 2 ? fade : 0;
  const float sn = wave(side * turns), cs = wave(side * turns + 0.25f);
  const float pulse = wave(time / 4);
  // Design coordinates are clockwise from the right. Mirror after rotation.
  auto point = [&](float angle, float rx, float ry) -> Point {
    const float u = rx * wave(angle + 0.25f), v = ry * wave(angle);
    const float x = side * (u * cs - v * sn), y = u * sn + v * cs;
    constexpr float center = (N - 1) * 0.5f;
    return {(int16_t)((center + x) * 64 + 0.5f), (int16_t)((center + y) * 64 + 0.5f)};
  };

  // Mix the two light intensities once per frame. The pixel loop only has
  // to look up RGB565, even where many filaments overlap.
  unsigned ink[2][64];
  for (int l = 0; l < 2; l++) {
    for (int i = 0; i < 64; i++)
      ink[l][i] = pigment(colors[scene][l], colors[next][l], fade, i / 40.f);
  }
  for (int i = 0; i < 64; i++) {
    for (int j = 0; j < 64; j++) {
      const unsigned c = ink[0][i] + ink[1][j];
      palette[i][j] = (min(31u, c >> 16) << 11) | (min(63u, c >> 8 & 255) << 5) | min(31u, c & 255);
    }
  }

  for (int l = 0; l < 2; l++) {
    const int dir = l ? -1 : 1;
    for (int i = 0; i < Steps; i++) {
      const float u = i / (float)Steps;
      const float phase = dir * time / 8 + 0.41f * l;
      const float twist = wave(3 * u + phase);
      const float petal = wave(5 * u - phase);
      // Two closed curves bound each sheet. Morph the same pair of edges
      // from twisted loops into five petals and finally a cat's pupil.
      // All radii stay within 227 pixels, leaving room for antialiasing.
      auto edge = [&](float s) {
        const float radius[] = {
          135 + 47 * twist + 42 * s * wave(2 * u - phase),
          135 + 66 * petal + 20 * s * wave(5 * u - phase + 0.25f),
          132 + 72 * s + 20 * wave(8 * u + phase + 0.13f * s),
        };
        const float angle[] = {
          0.074f * s * wave(2 * u - phase + 0.25f),
          0.063f * s + 0.026f * wave(5 * u - phase + 0.25f),
          s * (0.037f + 0.015f * pulse) + 0.023f * wave(8 * u + phase),
        };
        const float a = u + dir * mix(angle[scene], angle[next], fade);
        const float r = mix(radius[scene], radius[next], fade);
        if (s < 0) return point(a, mix(r, 121, slit), mix(r, 26 + 10 * pulse, slit));
        return point(a, r, r);
      };
      Section& c = sheet[l][i];
      c.a = edge(-1);
      c.b = edge(1);
      const float beam = 0.5f + 0.5f * wave(2 * u - dir * time / 3);
      c.light = 92 + (int)(33 * twist + 94 * beam * beam * beam);
      // A soft halo below the sharp strands. Splat a few samples into a coarse
      // light map, then diffuse it in two separable passes.
      for (int j = 0; j <= 8; j++) {
        const int x = c.a.x + ((c.b.x - c.a.x) * j >> 3);
        const int y = c.a.y + ((c.b.y - c.a.y) * j >> 3);
        const int a = x & 511, b = y & 511;
        uint16_t* p = &glow[l][(y >> 9) * Grid + (x >> 9)];
        p[0]        += c.light * (512 - a) * (512 - b) >> 17;
        p[1]        += c.light * a * (512 - b) >> 17;
        p[Grid]     += c.light * (512 - a) * b >> 17;
        p[Grid + 1] += c.light * a * b >> 17;
      }
    }
    sheet[l][Steps] = sheet[l][0];
    for (int pass = 0; pass < 3; pass++) {
      auto blur = [](uint16_t* p, int step) {
        int prev = 0;
        for (int i = 0; i < Grid - 1; i++, p += step) {
          const int v = *p;
          *p = (prev + 2 * v + p[step]) >> 2;
          prev = v;
        }
      };
      for (int i = 0; i < Grid; i++) blur(&glow[l][i * Grid], 1);
      for (int i = 0; i < Grid; i++) blur(&glow[l][i], Grid);
    }
    // Compress the brightest folds so the halo never hides the lines.
    for (auto& p : glow[l]) p = 400 * p / (225 + p);
  }

  // Deterministic dust, moving out through the two sheets.
  uint32_t seed = 39;
  auto random01 = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.f; };
  for (Star& star : stars) {
    float z = random01() + time / 12;
    z -= floorf(z);
    const float shine = wave(random01() + time / 3);
    const float r = 19 + 210 * z;
    star.p = point(random01() + z * 0.14f, r, r);
    star.size = random01() > 0.95f ? 5 : 1;
    star.light = (uint8_t)(ease(5 * min(z, 1 - z)) * (90 + 75 * shine));
  }

  // Transpose once for the normal, column-major stream.
  if (column) {
    for (auto& ribbon : sheet) for (Section& v : ribbon) {
      std::swap(v.a.x, v.a.y);
      std::swap(v.b.x, v.b.y);
    }
    for (Star& star : stars) std::swap(star.p.x, star.p.y);
    for (auto& field : glow) for (int y = 0; y < Grid; y++)
      for (int x = 0; x < y; x++) std::swap(field[x * Grid + y], field[y * Grid + x]);
  }
}

// Wu line in 1/64 pixel coordinates. Advance along the major axis, giving the
// two nearest pixels complementary weights. Half-open ends join without dots.
void Aurora::line(Strip& strip, Point a, Point b, int light, int layer) {
  const int first = strip.first;
  const bool steep = abs(b.y - a.y) > abs(b.x - a.x);
  if (steep) {
    std::swap(a.x, a.y);
    std::swap(b.x, b.y);
  }
  if (a.x > b.x) std::swap(a, b);
  int from = (a.x + 63) >> 6, to = (b.x + 63) >> 6;
  if (steep) {
    from = max(from, first);
    to = min(to, first + Rows);
  }
  if (from >= to) return;
  const int slope = (b.y - a.y) * 1024 / (b.x - a.x);
  int y = a.y * 16 + (((from * 64 - a.x) * slope) >> 6);
  for (int x = from; x < to; x++, y += slope) {
    const int lo = y >> 10, q = (light * (y & 1023)) >> 10;
    if (steep) {
      auto row = strip.light[layer][x - first];
      add(row[lo], light - q);
      add(row[lo + 1], q);
    } else {
      if ((unsigned)(lo - first) < Rows) add(strip.light[layer][lo - first][x], light - q);
      if ((unsigned)(lo + 1 - first) < Rows) add(strip.light[layer][lo + 1 - first][x], q);
    }
  }
}

void Aurora::paint(Strip& strip, int layer) const {
  const int first = strip.first;
  memset(strip.light[layer], 0, sizeof(strip.light[layer]));
  for (int i = 0; i < Steps; i++) {
    const Section& a = sheet[layer][i], &b = sheet[layer][i + 1];
    if (max(max(a.a.y, a.b.y), max(b.a.y, b.b.y)) < (first - 1) * 64 ||
        min(min(a.a.y, a.b.y), min(b.a.y, b.b.y)) >= (first + Rows) * 64) continue;
    for (int j = 0; j <= 16; j++) {
      auto strand = [j](const Section& v) -> Point {
        return {(int16_t)(v.a.x + (v.b.x - v.a.x) * j / 16),
                (int16_t)(v.a.y + (v.b.y - v.a.y) * j / 16)};
      };
      Point p = strand(a), q = strand(b);
      if (max(p.y, q.y) < (first - 1) * 64 || min(p.y, q.y) >= (first + Rows) * 64) continue;
      line(strip, p, q, j == 0 || j == 16 ? a.light * 2 : a.light * (51 + j) >> 6, layer);
    }
  }

  for (const Star& star : stars) {
    const int x = star.p.x >> 6, y = star.p.y >> 6;
    if (y + star.size < first || y - star.size >= first + Rows) continue;
    if (star.size == 1) {
      // Split a speck between four pixels for smooth subpixel motion.
      const int a = star.p.x & 63, b = star.p.y & 63;
      for (int i = 0; i < 2; i++) {
        if ((unsigned)(y + i - first) >= Rows) continue;
        auto row = strip.light[layer][y + i - first];
        const int v = star.light * (i ? b : 64 - b);
        add(row[x], v * (64 - a) >> 11);
        add(row[x + 1], v * a >> 11);
      }
      continue;
    }
    for (int dy = -star.size; dy <= star.size; dy++) {
      if ((unsigned)(y + dy - first) >= Rows) continue;
      for (int dx = -star.size; dx <= star.size; dx++) {
        if ((unsigned)(x + dx) >= N) continue;  // the rays can cross the panel edge
        const int d = dx * dx + dy * dy + 8 * abs(dx * dy);
        add(strip.light[layer][y + dy - first][x + dx], star.light * 5 / (3 + d));
      }
    }
  }
}

void Aurora::render(int index, uint16_t* out, int core) {
  Strip& strip = strips[core];
  const int first = render_block_first(index, N, Rows);
  if (strip.first != first) {
    strip.first = first;
    paint(strip, 0);
    paint(strip, 1);
  }
  const int y = index - first;
  // Skip whole blocks outside the round glass.
  const int dy = abs(2 * index - (N - 1));
  const int start = ((N - 1 - (int)sqrtf(N * N - dy * dy)) / 2) & ~7;
  memset(out, 0, start * sizeof(*out));
  memset(out + N - start, 0, start * sizeof(*out));
  for (int x = start; x < N - start; x += 8) {
    auto halo = [&](int l, int offset) {
      const int j = (x >> 3) + offset;
      const uint16_t* p = &glow[l][(index >> 3) * Grid + j];
      return p[0] * (8 - (index & 7)) + p[Grid] * (index & 7);
    };
    int a = halo(0, 0) * 8, b = halo(1, 0) * 8;
    const int da = halo(0, 1) - a / 8, db = halo(1, 1) - b / 8;
    for (int j = x; j < min(x + 8, N); j++, a += da, b += db) {
      const int i0 = min(255, strip.light[0][y][j] + (a >> 8)) >> 2;
      const int i1 = min(255, strip.light[1][y][j] + (b >> 8)) >> 2;
      out[j] = palette[i0][i1];
    }
  }
}
