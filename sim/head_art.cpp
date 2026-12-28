#include "head_art.h"

#include <math.h>

#include <algorithm>
#include <vector>

#include "head_geometry.h"

namespace {

// All colors and light are linear; sRGB only at the very end.
struct Color { float r, g, b; };
Color operator*(Color c, float k) { return {c.r * k, c.g * k, c.b * k}; }
Color operator+(Color a, Color b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
Color mix(Color a, Color b, float t) { return a * (1 - t) + b * t; }
Color srgb(int r, int g, int b) {
  return {powf(r / 255.0f, 2.2f), powf(g / 255.0f, 2.2f), powf(b / 255.0f, 2.2f)};
}
float clamp01(float v) { return std::min(1.0f, std::max(0.0f, v)); }
float smooth(float a, float b, float v) {
  const float t = clamp01((v - a) / (b - a));
  return t * t * (3 - 2 * t);
}

// Paint colors, same as in assets/make_head.py.
const Color kBackground = srgb(128, 122, 114), kBlack = srgb(36, 34, 33),
            kPeach = srgb(240, 170, 136), kGold = srgb(178, 140, 78), kGlass = srgb(9, 9, 11);

// --- Noise in head coordinates (independent of the zoom) -------------------

float hash(int x, int y) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
  h          = (h ^ (h >> 13)) * 1274126177u;
  return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

float noise(float x, float y) {  // -1..1
  const int   ix = (int)floorf(x), iy = (int)floorf(y);
  const float fx = smooth(0, 1, x - ix), fy = smooth(0, 1, y - iy);
  const float a = hash(ix, iy) * (1 - fx) + hash(ix + 1, iy) * fx;
  const float b = hash(ix, iy + 1) * (1 - fx) + hash(ix + 1, iy + 1) * fx;
  return 2 * (a * (1 - fy) + b * fy) - 1;
}

float brush(float x, float y) {  // horizontal strokes with a slight wave
  const float w = y + 4 * noise(x / 60, y / 60);
  return 0.6f * noise(x / 26, w / 1.6f) + 0.4f * noise(x / 9, w / 0.8f);
}

// --- Canvas ----------------------------------------------------------------

struct Canvas {
  int                w, h;
  float              scale, ox, oy;
  std::vector<Color> px;
  std::vector<float> row;

  float head_x(int x) const { return (x + 0.5f - ox) / scale; }
  float head_y(int y) const { return (y + 0.5f - oy) / scale; }

  // Fills an anti-aliased polygon. shade(x, y) gets head coordinates.
  template <size_t N, typename Shade>
  void fill(const HeadPoint (&poly)[N], Shade shade) {
    const int kSub = 4;
    row.resize(w);
    std::vector<float> xs;
    for (int y = 0; y < h; y++) {
      std::fill(row.begin(), row.end(), 0.0f);
      bool any = false;
      for (int s = 0; s < kSub; s++) {
        const float sy = (y + (s + 0.5f) / kSub - oy) / scale;
        xs.clear();
        for (size_t i = 0; i < N; i++) {
          const HeadPoint &a = poly[i], &b = poly[(i + 1) % N];
          if ((a.y <= sy) != (b.y <= sy)) {
            xs.push_back(ox + scale * (a.x + (sy - a.y) * (b.x - a.x) / (b.y - a.y)));
          }
        }
        std::sort(xs.begin(), xs.end());
        for (size_t i = 0; i + 1 < xs.size(); i += 2) {
          const float a = std::max(xs[i], 0.0f), b = std::min(xs[i + 1], (float)w);
          for (int x = (int)a; x < b && x < w; x++) {
            row[x] += (std::min(b, x + 1.0f) - std::max(a, (float)x)) / kSub;
            any = true;
          }
        }
      }
      if (!any) continue;
      for (int x = 0; x < w; x++) {
        if (row[x] <= 0) continue;
        Color& p = px[(size_t)y * w + x];
        p        = mix(p, shade(head_x(x), head_y(y)), clamp01(row[x]));
      }
    }
  }

  // Calls f(pixel, x, y) for every pixel within r head units of a point.
  template <typename F>
  void around(float cx, float cy, float r, F f) {
    const int x0 = std::max(0, (int)floorf(ox + scale * (cx - r)));
    const int x1 = std::min(w - 1, (int)ceilf(ox + scale * (cx + r)));
    const int y0 = std::max(0, (int)floorf(oy + scale * (cy - r)));
    const int y1 = std::min(h - 1, (int)ceilf(oy + scale * (cy + r)));
    for (int y = y0; y <= y1; y++) {
      for (int x = x0; x <= x1; x++) f(px[(size_t)y * w + x], head_x(x), head_y(y));
    }
  }

  // Coverage of a shape edge at signed distance d (head units, inside > 0).
  float edge(float d) const { return clamp01(d * scale + 0.5f); }
};

// --- Mirror mosaic ---------------------------------------------------------

// What a mirror sees in direction (dx, dy) behind the viewer: a neutral room
// with dark floor and bright ceiling, plus a few lamps. Lamps stay visible when
// the room gets dark, which gives the sparkle at night.
Color room(float dx, float dy, float light) {
  const float shapes = 0.7f * noise(dx * 7 + 3, dy * 6) + 0.3f * noise(dx * 23, dy * 19);
  const float wall   = 0.02f + 0.55f * smooth(0.22f, -0.12f, dy) * smooth(-0.75f, 0.55f, shapes);
  Color       c      = Color{1.0f, 0.98f, 0.95f} * (wall * light);
  static const float lamps[][3] = {
      {-0.42f, -0.20f, 0.035f}, {0.12f, -0.30f, 0.045f}, {0.40f, -0.12f, 0.03f}, {-0.15f, 0.02f, 0.02f}};
  for (const auto& l : lamps) {
    const float d2 = (dx - l[0]) * (dx - l[0]) + (dy - l[1]) * (dy - l[1]);
    c = c + Color{1.0f, 0.88f, 0.70f} * (0.9f * powf(light, 0.4f) * expf(-d2 / (l[2] * l[2])));
  }
  return c;
}

// Vertical extent of the mouth at a given x.
bool mouth_span(float x, float* top, float* bottom) {
  *top    = 1e9f;
  *bottom = -1e9f;
  const size_t n = sizeof(kMouth) / sizeof(kMouth[0]);
  for (size_t i = 0; i < n; i++) {
    const HeadPoint &a = kMouth[i], &b = kMouth[(i + 1) % n];
    if ((a.x <= x) == (b.x <= x)) continue;
    const float y = a.y + (x - a.x) * (b.y - a.y) / (b.x - a.x);
    *top          = std::min(*top, y);
    *bottom       = std::max(*bottom, y);
  }
  return *bottom > *top;
}

void draw_tile(Canvas& c, float cx, float cy, int seed, float light) {
  const float half = 6.25f;
  const float rot  = 0.05f * (hash(seed, 1) - 0.5f);
  // Glued by hand: most tiles nearly flat, a few clearly tilted.
  const float tilt = hash(seed, 6) > 0.88f ? 0.22f : 0.05f;
  const float tx = tilt * (hash(seed, 2) - 0.5f), ty = tilt * (hash(seed, 3) - 0.5f);
  const float cs = cosf(rot), sn = sinf(rot);
  c.around(cx, cy, half * 1.5f, [&](Color& p, float x, float y) {
    const float u = (x - cx) * cs + (y - cy) * sn, v = (y - cy) * cs - (x - cx) * sn;
    const float d = half - std::max(fabsf(u), fabsf(v));
    const float a = c.edge(d);
    if (a <= 0) return;
    // Seen from 1500 units (about 1.1 m) in front of the head.
    const float dx = (x - kHeadW / 2) / 1500 + 2 * tx, dy = (y - kHeadH / 2) / 1500 + 2 * ty;
    Color       col = room(dx, dy, light);
    // Cut glass edges scatter light, most on the sides facing up.
    const float facing = std::max(-v, -u) >= half - 1.0f ? 0.60f : 0.30f;
    col = mix(Color{1.0f, 0.97f, 0.90f} * (facing * light), col, c.edge(d - 0.75f));
    p   = mix(p, col, a);
  });
}

void draw_mosaic(Canvas& c, float light) {
  const float kPitch = 13.5f;  // measured in the rectified photo
  const float seam   = (kScrews[0].x + kScrews[1].x) / 2;
  for (int col = -30; col <= 30; col++) {
    const float x = seam + (col + 0.5f) * kPitch;
    float       top, bottom;
    if (!mouth_span(x, &top, &bottom)) continue;
    // Tiles were glued from the upper lip down; the lower edge is a staircase.
    float y = top + kPitch / 2 + 1.5f * hash(col, 7);
    for (int i = 0; y + kPitch * 0.35f < bottom; i++, y += kPitch) {
      const int seed = (col + 100) * 1000 + i;
      draw_tile(c, x + 0.7f * (hash(seed, 4) - 0.5f), y + 0.7f * (hash(seed, 5) - 0.5f), seed, light);
    }
  }
  for (const HeadPoint& s : kScrews) {
    const float r = 7;
    c.around(s.x, s.y, r + 1, [&](Color& p, float x, float y) {
      const float u = (x - s.x) / r, v = (y - s.y) / r, d = sqrtf(u * u + v * v);
      const float hl = expf(-((u + 0.3f) * (u + 0.3f) + (v + 0.35f) * (v + 0.35f)) * 7);
      p = mix(p, Color{1, 1, 0.98f} * ((0.10f + 0.16f * (1 - d) + 0.5f * hl) * light), c.edge((1 - d) * r));
    });
  }
}

// The board: a black glass disc standing slightly proud of the wood.
void draw_glass(Canvas& c, const HeadPoint& e, float light) {
  c.around(e.x, e.y, kGlassRadius + 10, [&](Color& p, float x, float y) {
    const float sd = hypotf(x - e.x - 1, y - e.y - 2.5f) - kGlassRadius;
    p              = p * (1 - 0.55f * smooth(6, -1, sd));  // contact shadow
    const float d  = kGlassRadius - hypotf(x - e.x, y - e.y);
    const float up = clamp01((e.y - y + 0.5f * (e.x - x)) / (1.2f * kGlassRadius));
    Color       g  = kGlass * (1 + 0.8f * up);
    g              = g + Color{1, 1, 1} * (0.10f * up * smooth(1.4f, 0.4f, d));  // rim
    p              = mix(p, g * light, c.edge(d));
  });
}

}  // namespace

void head_art_render(uint32_t* argb, int w, int h, float scale, float ox, float oy,
                     float light) {
  Canvas c{w, h, scale, ox, oy, std::vector<Color>((size_t)w * h, kBackground * light), {}};

  const auto black = [&](float x, float y) {
    return kBlack * (light * (1 + 0.15f * brush(x, y) + 0.12f * noise(x / 40, y / 40)));
  };
  const auto peach = [&](float x, float y) {
    return kPeach * (light * (1 + 0.05f * brush(x, y) + 0.04f * noise(x / 30, y / 30)));
  };
  const auto gold = [&](float x, float y) {
    return kGold * (light * (1 + 0.10f * brush(x, y) + 0.10f * noise(x * 1.3f, y * 1.3f)));
  };
  c.fill(kHeadOutline, black);
  c.fill(kEarLeft, peach);
  c.fill(kEarRight, peach);
  c.fill(kNose, peach);
  c.fill(kGoldLeft, gold);
  c.fill(kGoldRight, gold);
  draw_mosaic(c, light);
  for (const HeadPoint& e : kGlassCenter) draw_glass(c, e, light);

  // Indexed by the square root, so that dark tones get enough steps.
  static uint8_t lut[4097];
  if (!lut[4096]) {
    for (int i = 0; i <= 4096; i++) lut[i] = (uint8_t)lroundf(255 * powf(i / 4096.0f, 2 / 2.2f));
  }
  const auto enc = [](float v) { return (uint32_t)lut[(int)(sqrtf(clamp01(v)) * 4096)]; };
  for (size_t i = 0; i < c.px.size(); i++) {
    argb[i] = 0xFF000000u | enc(c.px[i].r) << 16 | enc(c.px[i].g) << 8 | enc(c.px[i].b);
  }
}
