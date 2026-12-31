// See fx_touch.h.
#include "fx_touch.h"

#include <Arduino.h>
#include <math.h>

#ifndef __clang__  // the simulator on the Mac
#pragma GCC optimize("O2")
#endif

static constexpr float kTurn = 6.2831853f;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// A spring in small steps, so that it swings the same at any frame rate.
static void spring(float& x, float& v, float goal, float hertz, float damping, float dt) {
  const float w = kTurn * hertz;
  for (float left = dt; left > 0; left -= 0.008f) {
    const float h = left < 0.008f ? left : 0.008f;
    v += (w * w * (goal - x) - 2 * damping * w * v) * h;
    x += v * h;
  }
}

void Hand::update(uint8_t fx, const FxContacts& c, bool other, uint32_t t) {
  const int32_t ms = (int32_t)(t - last);
  // Another design was on show, or the clock was set.
  if (!used || fx != owner || ms > 1000 || ms < -1000) {
    *this = {};
    used  = true;
    owner = fx;
    dt    = 0.04f;
    edge  = ring = 100;
    fresh = true;
  } else {
    dt    = clampf(ms / 1000.0f, 0, 0.15f);
    fresh = false;
  }
  last = t;
  came = c.count && !down;
  left = !c.count && down;
  if (left) lasted = edge;
  if (came || left) edge = 0;
  else if (edge < 100) edge += dt;
  // At most three per second, however fast somebody taps: see the warning in fx_eyes.cpp.
  if ((came || (left && charge > 0.25f)) && ring > 0.35f) {
    ring      = 0;
    ringPower = came ? 1 : 1 + 0.6f * charge;
  } else if (ring < 100) ring += dt;

  if (c.count) {
    float tx = 0, ty = 0;
    for (int i = 0; i < c.count; i++) {
      tx += (c.point[i].x - 127.5f) / 127.5f / c.count;
      ty += (c.point[i].y - 127.5f) / 127.5f / c.count;
    }
    const float r = sqrtf(tx * tx + ty * ty);
    if (r > 1) {
      tx /= r;
      ty /= r;
    }
    float gap = 0, tilt = 0;
    if (c.count > 1) {
      const float gx = c.point[1].x - c.point[0].x, gy = c.point[1].y - c.point[0].y;
      gap  = max(12.0f, sqrtf(gx * gx + gy * gy));
      tilt = atan2f(gy, gx) / kTurn;
    }
    float turned = 0;
    if (came || c.count != count) {
      x = tx;
      y = ty;
      if (came) {
        vx = vy = spin = way = charge = 0;
        jellySpeed = coilSpeed = 0;
      }
      fromX = x;
      fromY = y;
    } else {
      fromX = x;
      fromY = y;
      const float follow = 1 - expf(-dt / 0.035f);
      x += (tx - x) * follow;
      y += (ty - y) * follow;
      const float mx = x - fromX, my = y - fromY;
      if (c.count > 1) {
        // The chip may swap the fingers.
        turned = tilt - slope;
        turned -= roundf(turned * 2) / 2;
        twist += turned;
        zoom = clampf(zoom + log2f(gap / apart), -1.5f, 1.5f);
      } else {
        // Close to the middle a finger would turn it very fast.
        const float cx = (x + fromX) / 2, cy = (y + fromY) / 2;
        turned = (cx * my - cy * mx) / max(0.15f, cx * cx + cy * cy) / kTurn;
      }
      if (dt > 0) {
        const float part = 1 - expf(-dt / 0.05f);
        vx += (mx / dt - vx) * part;
        vy += (my / dt - vy) * part;
        spin += (clampf(turned / dt, -5, 5) - spin) * part;
      }
      way += sqrtf(mx * mx + my * my);
    }
    wind += turned;
    apart = gap;
    slope = tilt;
    const float speed = sqrtf(vx * vx + vy * vy);
    if (edge > 0.15f) charge = clampf(charge + (speed < 0.5f ? dt / 1.35f : -dt * 0.7f), 0, 1);
    pull  = min(1.0f, pull + dt / 0.14f);
    burst = 0;
  } else {
    if (left) burst = charge;
    else burst *= expf(-dt / 0.55f);
    charge = max(0.0f, charge - dt / 0.12f);
    pull   = max(0.0f, pull - dt / 0.5f);
    const float fade = expf(-dt / 0.22f);
    vx *= fade;
    vy *= fade;
    fromX = x;
    fromY = y;
    wind = (wind + spin * dt) * expf(-dt / 1.5f);
    spin *= expf(-dt / 0.7f);
    zoom *= expf(-dt / 0.5f);
    twist = (twist - roundf(twist * 2) / 2) * expf(-dt / 0.6f);
  }
  down   = c.count != 0;
  count  = c.count;
  if (down || !active) remote = other;

  spring(jelly, jellySpeed, down ? 1 : 0, down ? 2.2f : 1.7f, down ? 0.75f : 0.16f, dt);
  if (down) {
    coilSpeed = dt > 0 ? clampf((wind - coil) / dt, -5, 5) : coilSpeed;
    coil      = wind;
  } else {
    spring(coil, coilSpeed, 0, 0.75f, 0.2f, dt);
  }

  active = down || pull > 0 || ring < 1.5f || fabsf(jelly) + fabsf(jellySpeed) * 0.1f > 0.004f ||
           fabsf(coil) + fabsf(coilSpeed) * 0.2f > 0.004f || fabsf(wind) + fabsf(spin) + fabsf(twist) > 0.004f ||
           burst > 0.004f;
  if (!used || (!active && !down)) {
    const float    age = edge;
    const uint32_t at  = last;
    const float    step = dt;
    const bool     anew = fresh;
    *this = {};
    used  = true;
    owner = fx;
    last  = at;
    dt    = step;
    edge  = age;
    ring  = 100;
    fresh = anew;
  }
}

// --- Around the finger ---------------------------------------------------------

void Spread::make(Node* node, int size, float cx, float cy, float fx, float fy, float reach,
                  float turn, float part) {
  const float R = size / 2.0f, inside = 1 - fx * fx - fy * fy;
  const float cs = cosf(turn * kTurn), sn = sinf(turn * kTurn);
  const int   n = nodes(size);
  for (int j = 0; j < n; j++) {
    for (int i = 0; i < n; i++, node++) {
      const float x = i * 8, y = j * 8;
      const float px = (x - R) / R - fx, py = (y - R) / R - fy;
      const float r = sqrtf(px * px + py * py) + 1e-4f;
      const float along = (px * fx + py * fy) / r;
      const float rim   = sqrtf(along * along + inside) - along;  // from the finger to the rim
      const float s = clampf(r / rim, 0, 1), w = s * s * (3 - 2 * s);
      const float scale = R * (1 - w) + reach * w / rim;
      const float ex = (x - cx) * (1 - part) + px * scale * part;
      const float ey = (y - cy) * (1 - part) + py * scale * part;
      node->u = (int16_t)(16 * clampf(ex * cs + ey * sn, 2 - size, size - 2));
      node->v = (int16_t)(16 * clampf(ey * cs - ex * sn, 2 - size, size - 2));
    }
  }
}

// --- Liquid ------------------------------------------------------------------

void Fluid::reset() { *this = {}; }

float Fluid::at(const float* f, float gx, float gy) {
  gx = clampf(gx, 0, N - 1.001f);
  gy = clampf(gy, 0, N - 1.001f);
  const int   i = (int)gx, j = (int)gy;
  const float s = gx - i, r = gy - j;
  f += j * N + i;
  return (f[0] * (1 - s) + f[1] * s) * (1 - r) + (f[N] * (1 - s) + f[N + 1] * s) * r;
}

// The finger takes the liquid along on its whole way since the frame before.
void Fluid::push(const Hand& hand) {
  constexpr float half = (N - 1) / 2.0f, kFinger = 2.1f;  // cells
  const float ax = (hand.fromX + 1) * half, ay = (hand.fromY + 1) * half;
  const float bx = (hand.x - hand.fromX) * half, by = (hand.y - hand.fromY) * half;
  const float len = bx * bx + by * by;
  const float fu = clampf(hand.vx, -5, 5) * half, fv = clampf(hand.vy, -5, 5) * half;
  for (int j = 1; j < N - 1; j++) {
    for (int i = 1; i < N - 1; i++) {
      const float k  = len > 0 ? clampf(((i - ax) * bx + (j - ay) * by) / len, 0, 1) : 0;
      const float ex = i - ax - k * bx, ey = j - ay - k * by;
      const float d  = (ex * ex + ey * ey) / (kFinger * kFinger);
      if (d > 4) continue;
      const float w = expf(-d);
      u[j * N + i] += (fu - u[j * N + i]) * w;
      v[j * N + i] += (fv - v[j * N + i]) * w;
    }
  }
}

// Moves two fields along with the flow.
void Fluid::carry(float* f, float* g, float dt) {
  for (int j = 0; j < N; j++) {
    for (int i = 0; i < N; i++) {
      const int   k  = j * N + i;
      const float gx = i - u[k] * dt, gy = j - v[k] * dt;
      a[k] = at(f, gx, gy);
      b[k] = at(g, gx, gy);
    }
  }
}

// Liquid cannot be squeezed: what arrives somewhere has to leave. This makes the vortices.
void Fluid::settle() {
  for (int j = 1; j < N - 1; j++) {
    for (int i = 1; i < N - 1; i++) {
      const int k = j * N + i;
      a[k] = 0.5f * (u[k + 1] - u[k - 1] + v[k + N] - v[k - N]);
    }
  }
  for (int n = 0; n < 10; n++) {
    for (int j = 1; j < N - 1; j++) {
      for (int i = 1; i < N - 1; i++) {
        const int k = j * N + i;
        p[k] = (p[k - 1] + p[k + 1] + p[k - N] + p[k + N] - a[k]) * 0.25f;
      }
    }
  }
  for (int j = 1; j < N - 1; j++) {
    for (int i = 1; i < N - 1; i++) {
      const int k = j * N + i;
      u[k] -= 0.5f * (p[k + 1] - p[k - 1]);
      v[k] -= 0.5f * (p[k + N] - p[k - N]);
    }
  }
}

void Fluid::step(const Hand& hand) {
  if (hand.fresh && moving) reset();
  const bool pushed = hand.down && !hand.came && hand.vx * hand.vx + hand.vy * hand.vy > 0.01f;
  if (!moving && !pushed) return;
  if (pushed) push(hand);
  moving = true;
  settle();
  const float dt = hand.dt;
  carry(dx, dy, dt);
  const float back = expf(-dt / (hand.down ? 2.6f : 1.5f));
  float most = 0;
  for (int k = 0; k < N * N; k++) {
    dx[k] = clampf((a[k] - u[k] * dt) * back, -N / 2, N / 2);
    dy[k] = clampf((b[k] - v[k] * dt) * back, -N / 2, N / 2);
  }
  carry(u, v, dt);
  const float slow = expf(-dt / 1.1f);
  for (int k = 0; k < N * N; k++) {
    u[k] = a[k] * slow;
    v[k] = b[k] * slow;
    most = max(most, fabsf(dx[k]) + fabsf(dy[k]) + 0.3f * (fabsf(u[k]) + fabsf(v[k])));
  }
  if (most < 0.02f && !hand.down) reset();
}
