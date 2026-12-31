// Two-eye simulator: window, input and power supply for two virtual boards.
// Each board is its own process (this binary re-executed with --board), because
// the firmware keeps its state in globals. See README "Simulator".

#include <SDL.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <deque>
#include <sstream>
#include <string>
#include <vector>

#include "font5x7.h"
#include "head_art.h"
#include "head_geometry.h"
#include "sim_shared.h"

extern char** environ;

// Logical canvas; SDL scales it (and mouse coordinates) to the real window.
static const int kWinW = 1100, kWinH = 860;

// --- Scene -----------------------------------------------------------------
struct Circle { float cx, cy, r; };
// Lit area / glass diameter. 43.8 mm lit area is typical for 1.75" round panels;
// the glass diameter of 47 mm is an ESTIMATE. Measure it and correct it here.
static const float kLitRatio = 43.8f / 47.0f;

// Look of the AMOLED next to the painted head. ESTIMATES, adjust them by comparing
// with the real head: at 78 % brightness the panel outshines
// room light, and its primaries are more saturated than sRGB (assumed here:
// Display P3). Not applied in the raw view.
static const float kPanelGlow       = 1.4f;  // 1 = as bright as white paint
static const float kPanelGlowAt     = 200;   // the brightness (0 .. 255) it was compared at
static const float kPanelSaturation = 1.2f;  // on top of the wider primaries
static const float kPanelToSrgb[3][3] = {{1.2249f, -0.2247f, 0}, {-0.0420f, 1.0419f, 0}, {-0.0197f, -0.0786f, 1.0979f}};

enum View { VIEW_HEAD, VIEW_EYES, VIEW_PHOTO, VIEW_PANELS, VIEW_RAW, VIEW_COUNT };
static const char* const kViewNames[] = {"head", "eyes", "photo", "panels", "raw"};

// Room light falling on the head. The displays emit their own light and are
// not affected, so they dominate more the darker it gets.
enum Light { LIGHT_ROOM, LIGHT_DUSK, LIGHT_NIGHT, LIGHT_COUNT };
static const char* const kLightNames[] = {"room", "dusk", "night"};
static const uint8_t     kLightLevel[] = {255, 120, 40};  // sRGB factor

static char    s_self[4096];
static int     s_shm_fd;
static SimShm* s_shm;
static int     s_radio[2];
static pid_t   s_pid[2];
static int     s_view  = VIEW_HEAD;
static int     s_light = LIGHT_ROOM;
static bool     s_help       = false;  // help overlay visible
static uint32_t s_hint_until = 0;      // show "h = help" until this tick
static uint32_t s_capped_us  = 0;      // frame time at simulated board speed
static bool    s_running = true;
static std::string   s_shot;  // screenshot to take after the next draw
static SDL_Renderer* s_ren;
static SDL_Texture*  s_photo_tex;
static SDL_Texture*  s_art_tex;
static SDL_Texture*  s_eye_tex[2];

static const char* side_name(int side) { return side == EYE_SIDE_LEFT ? "L" : "R"; }
[[noreturn]] static void die(const char* what) {
  perror(what);
  exit(1);
}

// --- Boards ----------------------------------------------------------------

static void board_start(int side) {
  memset((void*)&s_shm->board[side], 0, sizeof(BoardShm));
  char a_side[8], a_shm[16], a_radio[16];
  snprintf(a_side, sizeof(a_side), "%d", side);
  snprintf(a_shm, sizeof(a_shm), "%d", s_shm_fd);
  snprintf(a_radio, sizeof(a_radio), "%d", s_radio[side]);
  char  flag[] = "--board";
  char* argv[] = {s_self, flag, a_side, a_shm, a_radio, nullptr};
  if (int rc = posix_spawn(&s_pid[side], s_self, nullptr, nullptr, argv, environ)) {
    errno = rc;
    die("spawn board");
  }
}

static void board_stop(int side) {
  if (!s_pid[side]) return;
  kill(s_pid[side], SIGKILL);
  waitpid(s_pid[side], nullptr, 0);
  s_pid[side] = 0;
}

static void board_reset(int side) {
  printf("sim: reset %s\n", side_name(side));
  board_stop(side);
  board_start(side);
}

static void boards_check_alive() {
  for (int side = 0; side < 2; side++) {
    int status;
    if (!s_pid[side] || waitpid(s_pid[side], &status, WNOHANG) != s_pid[side]) continue;
    s_pid[side] = 0;
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
      s_running = false;  // Ctrl-C in the terminal hits the whole group
      continue;
    }
    printf("sim: board %s CRASHED (%s) - press %d to restart it\n", side_name(side),
           WIFSIGNALED(status) ? strsignal(WTERMSIG(status)) : "exit", side + 1);
    memset((void*)&s_shm->board[side], 0, sizeof(BoardShm));
  }
}

static void board_serial(int side, char c) {
  BoardShm& b = s_shm->board[side];
  b.serial_buf[b.serial_head % sizeof(b.serial_buf)] = c;
  b.serial_head++;
}

static void link_set(bool up) {
  s_shm->link_down = !up;
  printf("sim: radio link %s\n", up ? "up" : "DOWN");
}

static void router_set(uint32_t channel) {
  s_shm->router = channel;
  if (channel) printf("sim: home network on channel %u\n", channel);
  else printf("sim: no home network\n");
}

// --- View ------------------------------------------------------------------

// Position in the picture the viewer sees -> panel-native position.
static void view_to_panel(int vx, int vy, int* px, int* py) {
  if (s_view != VIEW_RAW && DISPLAY_ROTATE_CCW90) {
    *px = vy;
    *py = PANEL_WIDTH - 1 - vx;
  } else {
    *px = vx;
    *py = vy;
  }
}

// Maps head coordinates (head_geometry.h) to the canvas for the current view.
static void head_transform(float* scale, float* ox, float* oy) {
  if (s_view == VIEW_EYES) {
    *scale = 1.95f;
    *ox    = kWinW / 2.0f - *scale * (kGlassCenter[0].x + kGlassCenter[1].x) / 2;
    *oy    = kWinH * 0.42f - *scale * (kGlassCenter[0].y + kGlassCenter[1].y) / 2;
  } else {
    *scale = SDL_min((kWinW - 40) / kHeadW, (kWinH - 40) / kHeadH);
    *ox    = (kWinW - kHeadW * *scale) / 2;
    *oy    = (kWinH - kHeadH * *scale) / 2;
  }
}

// Lit area of a board on the canvas.
static Circle lit_area(int side) {
  if (s_view == VIEW_PANELS || s_view == VIEW_RAW) {
    const float r = PANEL_WIDTH / 2.0f;
    return {kWinW / 2.0f + (side == EYE_SIDE_LEFT ? -1 : 1) * (r + 30), kWinH / 2.0f, r};
  }
  float k, ox, oy;
  head_transform(&k, &ox, &oy);
  const HeadPoint& g = kGlassCenter[side];
  return {ox + k * g.x, oy + k * g.y, k * kGlassRadius * kLitRatio};
}

// Renders panel RAM into the board's texture and returns the used size. Pixels
// are averaged in linear light down to roughly `target` pixels across, which is
// what the eye does from a distance; plain GPU scaling would flicker.
static int update_eye_texture(int side, float target) {
  static float   lin5[32], lin6[64];
  static uint8_t srgb[4097];
  if (!srgb[4096]) {
    for (int i = 0; i < 32; i++) lin5[i] = powf(i / 31.0f, 2.2f);
    for (int i = 0; i < 64; i++) lin6[i] = powf(i / 63.0f, 2.2f);
    // Indexed by the square root, so that dark tones get enough steps.
    for (int i = 0; i <= 4096; i++) srgb[i] = (uint8_t)lroundf(255 * powf(i / 4096.0f, 2 / 2.2f));
  }
  static uint32_t out[PANEL_WIDTH * PANEL_HEIGHT];
  const BoardShm& b   = s_shm->board[side];
  const uint16_t* fb  = b.fb[b.front & 1];
  const bool      raw = s_view == VIEW_RAW;
  // The panel dims linearly in nits.
  const float     lum = b.brightness * (raw ? 1 / 255.0f : kPanelGlow / kPanelGlowAt);
  const int       f   = SDL_max(1, (int)(PANEL_WIDTH / target));
  const int       n   = PANEL_WIDTH / f;
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      float r = 0, g = 0, v = 0;
      int   inside = 0;
      for (int sy = y * f; sy < (y + 1) * f; sy++) {
        for (int sx = x * f; sx < (x + 1) * f; sx++) {
          const int dx = 2 * sx - (PANEL_WIDTH - 1), dy = 2 * sy - (PANEL_HEIGHT - 1);
          if (dx * dx + dy * dy > PANEL_WIDTH * PANEL_WIDTH) continue;  // round panel
          int px, py;
          view_to_panel(sx, sy, &px, &py);
          const uint32_t p = fb[py * PANEL_WIDTH + px];
          r += lin5[p >> 11];
          g += lin6[(p >> 5) & 63];
          v += lin5[p & 31];
          inside++;
        }
      }
      if (!inside) {
        out[y * n + x] = 0;
        continue;
      }
      const float k   = lum / inside;
      const auto  enc = [k](float v) { return (uint32_t)srgb[(int)(sqrtf(SDL_clamp(v * k, 0.0f, 1.0f)) * 4096)]; };
      if (!raw) {
        const auto  row = [&](const float* m) { return m[0] * r + m[1] * g + m[2] * v; };
        const float r2 = row(kPanelToSrgb[0]), g2 = row(kPanelToSrgb[1]), v2 = row(kPanelToSrgb[2]);
        const float gray = 0.2126f * r2 + 0.7152f * g2 + 0.0722f * v2;
        r = gray + kPanelSaturation * (r2 - gray);
        g = gray + kPanelSaturation * (g2 - gray);
        v = gray + kPanelSaturation * (v2 - gray);
      }
      out[y * n + x] = (uint32_t)(255 * inside / (f * f)) << 24 |
                       enc(r) << 16 | enc(g) << 8 | enc(v);
    }
  }
  const SDL_Rect used = {0, 0, n, n};
  SDL_UpdateTexture(s_eye_tex[side], &used, out, n * 4);
  return n;
}

// Draws the head and background. The drawn head is only rendered again when
// view, light or window size change.
static void draw_head(int out_w, int out_h) {
  const uint8_t l = kLightLevel[s_light];
  float         k, ox, oy;
  head_transform(&k, &ox, &oy);

  if (s_view == VIEW_PHOTO) {
    SDL_SetRenderDrawColor(s_ren, 128 * l / 255, 122 * l / 255, 114 * l / 255, 255);
    SDL_RenderClear(s_ren);
    const SDL_FRect dst = {ox, oy, kHeadW * k, kHeadH * k};
    SDL_SetTextureColorMod(s_photo_tex, l, l, l);
    SDL_RenderCopyF(s_ren, s_photo_tex, nullptr, &dst);
    return;
  }

  static int  done_view = -1, done_light, done_w, done_h;
  const float s = SDL_min(out_w / (float)kWinW, out_h / (float)kWinH);
  const int   w = SDL_max(1, (int)(kWinW * s)), h = SDL_max(1, (int)(kWinH * s));
  if (done_view != s_view || done_light != s_light || done_w != w || done_h != h) {
    std::vector<uint32_t> px((size_t)w * h);
    head_art_render(px.data(), w, h, k * s, ox * s, oy * s, powf(l / 255.0f, 2.2f));
    if (s_art_tex) SDL_DestroyTexture(s_art_tex);
    s_art_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    SDL_UpdateTexture(s_art_tex, nullptr, px.data(), w * 4);
    done_view  = s_view;
    done_light = s_light;
    done_w     = w;
    done_h     = h;
  }
  SDL_SetRenderDrawColor(s_ren, 0, 0, 0, 255);
  SDL_RenderClear(s_ren);
  SDL_RenderCopy(s_ren, s_art_tex, nullptr, nullptr);
}

static void draw() {
  int out_w = kWinW, out_h = kWinH;
  SDL_GetRendererOutputSize(s_ren, &out_w, &out_h);
  const bool head = s_view != VIEW_PANELS && s_view != VIEW_RAW;
  if (head) {
    draw_head(out_w, out_h);
  } else {
    SDL_SetRenderDrawColor(s_ren, 0x2A, 0x2A, 0x2E, 255);
    SDL_RenderClear(s_ren);
  }
  const float scale = SDL_min(out_w / (float)kWinW, out_h / (float)kWinH);
  for (int side = 0; side < 2; side++) {
    const Circle    e   = lit_area(side);
    const int       n   = update_eye_texture(side, 2 * e.r * scale);
    const SDL_Rect  src = {0, 0, n, n};
    const SDL_FRect dst = {e.cx - e.r, e.cy - e.r, 2 * e.r, 2 * e.r};
    // On the head the display adds light to the glass: black AMOLED pixels are
    // off, so the glass stays visible.
    SDL_SetTextureBlendMode(s_eye_tex[side], head ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
    SDL_RenderCopyF(s_ren, s_eye_tex[side], &src, &dst);
  }
}

// --- Help overlay ----------------------------------------------------------

// The single list of controls, for the overlay and for the terminal.
static const struct { const char *key, *text; } kControls[] = {
    {"drag", "on a display: quickly left/right = eye, other = touch the picture"},
    {"alt", "+ drag: a second finger opposite, to pinch and twist"},
    {"<- ->", "previous / next eye"},
    {"up dn", "flick the right edge of the record or cat, or trippy"},
    {"hold", "mouse still on a display for 3 s: settings menu"},
    {"v", "view (head, eyes, photo, panels, raw)"},
    {"a", "ambient light (room, dusk, night)"},
    {"n", "serial 'n' to the board under the mouse"},
    {"1 2", "reset left / right board"},
    {"o", "demo on / off: beat, break and drop in a loop"},
    {"c", "count, pauses and drops on the left / right eye / off"},
    {"b", "music: full break at once, kick off"},
    {"d", "music: drop at once, kick on"},
    {"k", "music: kick off / on"},
    {"m", "music: next kick pause / drop by itself"},
    {"l", "radio link on / off"},
    {"w", "home network: channel 11, channel 6, none"},
    {"f", "board speed / uncapped"},
    {"s", "save eyesim.bmp"},
    {"h", "show / hide this help"},
    {"q", "quit"},
};

static void print_controls() {
  for (const auto& c : kControls) printf("  %-5s %s\n", c.key, c.text);
}

struct TextLine { std::string key, text; };

// Draws lines of text on a dark box at the lower edge, clear of the eyes. Works
// in window pixels, so the font stays crisp.
static void draw_box(const std::vector<TextLine>& lines) {
  int w, h;
  SDL_GetRendererOutputSize(s_ren, &w, &h);
  size_t key_cols = 0, cols = 0;
  for (const auto& l : lines) key_cols = SDL_max(key_cols, l.key.size());
  if (key_cols) key_cols += 2;
  for (const auto& l : lines) cols = SDL_max(cols, key_cols + l.text.size());

  // Largest whole-pixel font size up to 2 canvas units per dot that fits.
  const float scale = SDL_min(w / (float)kWinW, h / (float)kWinH);
  const int   rows  = (int)lines.size();
  int dot = SDL_max(1, (int)(2 * scale + 0.5f));
  while (dot > 1 && (((int)cols * 6 + 16) * dot > w || (rows * 13 + 16) * dot > h)) dot--;
  const int box_w = ((int)cols * 6 + 16) * dot, box_h = (rows * 13 + 12) * dot;
  const int x0 = (w - box_w) / 2, y0 = h - box_h - 8 * dot;

  SDL_RenderSetLogicalSize(s_ren, 0, 0);
  SDL_SetRenderDrawBlendMode(s_ren, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(s_ren, 12, 12, 14, 225);
  const SDL_Rect box = {x0, y0, box_w, box_h};
  SDL_RenderFillRect(s_ren, &box);
  const auto text = [&](const std::string& str, int x, int y) {
    for (size_t i = 0; i < str.size(); i++) {
      if (str[i] < ' ' || str[i] > '~') continue;
      for (int c = 0; c < 5; c++) {
        for (int r = 0; r < 8; r++) {
          if (!(kFont5x7[str[i] - ' '][c] >> r & 1)) continue;
          const SDL_Rect px = {x + ((int)i * 6 + c) * dot, y + r * dot, dot, dot};
          SDL_RenderFillRect(s_ren, &px);
        }
      }
    }
  };
  for (int i = 0; i < rows; i++) {
    const int y = y0 + (8 + i * 13) * dot;
    SDL_SetRenderDrawColor(s_ren, 235, 190, 90, 255);
    text(lines[i].key, x0 + 8 * dot, y);
    SDL_SetRenderDrawColor(s_ren, 230, 230, 230, 255);
    text(lines[i].text, x0 + (8 + (int)key_cols * 6) * dot, y);
  }
  SDL_SetRenderDrawBlendMode(s_ren, SDL_BLENDMODE_NONE);
  SDL_RenderSetLogicalSize(s_ren, kWinW, kWinH);
}

static void draw_help(uint32_t now) {
  if (!s_help) {
    if (now < s_hint_until) draw_box({{"h", "help"}});
    return;
  }
  std::vector<TextLine> lines;
  for (const auto& c : kControls) lines.push_back({c.key, c.text});
  lines.push_back({"", ""});
  lines.push_back({"now", std::string("view ") + kViewNames[s_view] + ", light " +
                              kLightNames[s_light] + ", link " +
                              (s_shm->link_down ? "DOWN" : "up") + ", " +
                              (s_shm->frame_us ? "board speed" : "uncapped")});
  draw_box(lines);
}

static void screenshot(const std::string& path) {
  int w, h;
  SDL_GetRendererOutputSize(s_ren, &w, &h);
  SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGB888);
  SDL_RenderSetLogicalSize(s_ren, 0, 0);  // read the whole window, unscaled
  if (s && SDL_RenderReadPixels(s_ren, nullptr, s->format->format, s->pixels, s->pitch) == 0 &&
      SDL_SaveBMP(s, path.c_str()) == 0) {
    printf("sim: saved %s\n", path.c_str());
  } else {
    printf("sim: screenshot failed: %s\n", SDL_GetError());
  }
  SDL_RenderSetLogicalSize(s_ren, kWinW, kWinH);
  SDL_FreeSurface(s);
}

static SDL_Texture* load_photo() {
  std::string path = s_self;  // <repo>/sim/build*/eyesim
  path = path.substr(0, path.rfind('/')) + "/../assets/head_photo.bmp";
  SDL_Surface* s = SDL_LoadBMP(path.c_str());
  SDL_Texture* t = s ? SDL_CreateTextureFromSurface(s_ren, s) : nullptr;
  if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  SDL_FreeSurface(s);
  return t;
}

// --- Input -----------------------------------------------------------------

// Touch position in displayed panel pixels (0..465, upright picture).
static void touch_move(int side, int vx, int vy) {
  vx = SDL_clamp(vx, 0, PANEL_WIDTH - 1);
  vy = SDL_clamp(vy, 0, PANEL_HEIGHT - 1);
  int px, py;
  view_to_panel(vx, vy, &px, &py);
  s_shm->board[side].touch_x = px;
  s_shm->board[side].touch_y = py;
}

static void touch_down(int side, int vx, int vy, bool two = false) {
  touch_move(side, vx, vy);
  s_shm->board[side].second_down = two;
  s_shm->board[side].touch_down = true;
}

// Canvas position -> displayed panel pixel. False if outside the lit area.
static bool canvas_to_touch(int side, int cx, int cy, int* vx, int* vy) {
  const Circle e = lit_area(side);
  const float  u = (cx - e.cx) / e.r, v = (cy - e.cy) / e.r;
  *vx = (int)((u + 1) / 2 * PANEL_WIDTH);
  *vy = (int)((v + 1) / 2 * PANEL_HEIGHT);
  return u * u + v * v <= 1;
}

static void touch_up(int side) { s_shm->board[side].touch_down = false; }

// Simulated swipes, from the script or the arrow keys.
// turn != 0: around the middle, in degrees, starting on the right.
// back: goes there and back again, so many times.
static struct { bool active; int side, x, y, dx, dy, turn; uint32_t start, ms; int back; } s_swipe;
static uint32_t        s_swipe_until = 0;  // swipe and firmware debounce, ticks
static std::deque<int> s_key_swipes;       // waiting arrow keys: side * 4 + left, right, up, down

static const uint32_t kSwipeMs = 200;

// dir: left, right, up, down. x: where a vertical swipe takes place, in panel pixels.
static void swipe_start(int side, int dir, uint32_t now, int x = PANEL_WIDTH / 2,
                        uint32_t ms = kSwipeMs) {
  const int d = dir % 2 ? 100 : -100;
  s_swipe = {true, side, dir < 2 ? PANEL_WIDTH / 2 : x, PANEL_HEIGHT / 2,
             dir < 2 ? d : 0, dir < 2 ? 0 : d, 0, now, ms};
  touch_down(side, s_swipe.x, PANEL_HEIGHT / 2);
  s_swipe_until = now + ms + (dir < 2 ? 100 : 0);  // left, right: hold briefly at the end
}

static void turn_start(int side, int degrees, uint32_t ms, uint32_t now, bool two) {
  s_swipe = {true, side, PANEL_WIDTH * 7 / 8, PANEL_HEIGHT / 2, 0, 0, degrees, now, ms};
  touch_down(side, s_swipe.x, PANEL_HEIGHT / 2, two);
  s_swipe_until = now + ms;
}

// A finger that stays where it is.
static void hold_start(int side, int x, int y, uint32_t now, uint32_t ms) {
  s_swipe = {true, side, x, y, 0, 0, 0, now, ms};
  touch_down(side, x, y);
  s_swipe_until = now + ms;
}

// A straight stroke anywhere, lifted at its end.
static void drag_start(int side, int x, int y, int dx, int dy, uint32_t ms, int back, uint32_t now,
                       bool two = false) {
  s_swipe = {true, side, x, y, dx, dy, 0, now, ms, back};
  touch_down(side, x, y, two);
  s_swipe_until = now + ms;
}

// Returns true while a swipe is running or the firmware still debounces it.
static bool swipe_tick(uint32_t now) {
  if (s_swipe.active) {
    int t = (int)SDL_min(now - s_swipe.start, s_swipe.ms);
    if (s_swipe.back) {
      const int once = SDL_max(2, (int)s_swipe.ms / s_swipe.back);
      t %= once;
      t = SDL_min(t, once - t) * 2 * s_swipe.back;
    }
    const float a = s_swipe.turn * (float)M_PI / 180 * t / s_swipe.ms;
    const int   r = s_swipe.x - PANEL_WIDTH / 2;
    if (s_swipe.turn) {
      touch_move(s_swipe.side, PANEL_WIDTH / 2 + (int)lroundf(r * cosf(a)),
                 PANEL_HEIGHT / 2 + (int)lroundf(r * sinf(a)));
    } else touch_move(s_swipe.side, s_swipe.x + s_swipe.dx * t / (int)s_swipe.ms,
               s_swipe.y + s_swipe.dy * t / (int)s_swipe.ms);
    if (now >= s_swipe_until) {
      touch_up(s_swipe.side);
      s_swipe.active = false;
      s_swipe_until  = now + 350;  // firmware debounces the release for 250 ms
    }
    return true;
  }
  if (now < s_swipe_until) return true;
  if (s_key_swipes.empty() || s_shm->board[s_key_swipes.front() / 4].touch_down) return false;
  const int k = s_key_swipes.front();
  s_key_swipes.pop_front();
  swipe_start(k / 4, k % 4, now, PANEL_WIDTH * 3 / 4, k % 4 < 2 ? kSwipeMs : 50);
  return true;
}

static void on_key(SDL_Keycode key, int hover_side) {
  switch (key) {
    // Swipes rather than serial 'n': that is only read every few seconds.
    case SDLK_LEFT: s_key_swipes.push_back(hover_side * 4); break;
    case SDLK_RIGHT: s_key_swipes.push_back(hover_side * 4 + 1); break;
    case SDLK_UP: s_key_swipes.push_back(hover_side * 4 + 2); break;
    case SDLK_DOWN: s_key_swipes.push_back(hover_side * 4 + 3); break;
    case SDLK_n: board_serial(hover_side, 'n'); break;
    case SDLK_o: board_serial(0, 'd'); break;  // goes on to the other board by radio
    case SDLK_c: board_serial(0, 'c'); break;  // the same
    case SDLK_l: link_set(s_shm->link_down); break;
    case SDLK_w: router_set(s_shm->router == 11 ? 6 : (s_shm->router ? 0 : 11)); break;
    case SDLK_k:
      s_shm->music_kick = s_shm->music_kick == 2 ? 1 : 2;
      printf("sim: kick %s\n", s_shm->music_kick == 2 ? "OFF" : "on");
      break;
    case SDLK_b:
      s_shm->music_kick = 2;
      s_shm->music_breaks++;
      printf("sim: full break\n");
      break;
    case SDLK_d:
      s_shm->music_kick = 1;
      s_shm->music_drops++;
      printf("sim: drop\n");
      break;
    case SDLK_m:
      s_shm->music_kick = 0;
      s_shm->music_skips++;
      break;
    case SDLK_1: board_reset(EYE_SIDE_LEFT); break;
    case SDLK_2: board_reset(EYE_SIDE_RIGHT); break;
    case SDLK_f: s_shm->frame_us = s_shm->frame_us ? 0 : s_capped_us; break;
    case SDLK_v: s_view = (s_view + 1) % VIEW_COUNT; break;
    case SDLK_a: s_light = (s_light + 1) % LIGHT_COUNT; break;
    case SDLK_s: s_shot = "eyesim.bmp"; break;
    case SDLK_h: s_help = !s_help; break;
    case SDLK_ESCAPE:
      if (s_help) s_help = false;
      else s_running = false;
      break;
    case SDLK_q: s_running = false; break;
    default: break;
  }
}

// --- Script (--exec "wait 2000; swipe L right; shot a.bmp; quit") -----------

static std::deque<std::string> s_script;
static uint32_t                s_script_until = 0;  // busy until this tick

static int index_of(const std::string& name, const char* const* names, int count) {
  for (int i = 0; i < count; i++) {
    if (name == names[i]) return i;
  }
  return -1;
}

static const char* const kDirNames[] = {"left", "right", "up", "down"};

static void script_tick(uint32_t now) {
  if (swipe_tick(now)) return;
  if (s_script.empty() || now < s_script_until) return;

  std::istringstream in(s_script.front());
  s_script.pop_front();
  std::string cmd, a, b;
  in >> cmd >> a >> b;
  const int side = a == "R" ? EYE_SIDE_RIGHT : EYE_SIDE_LEFT;
  const bool has_side = a == "L" || a == "R";
  if (cmd.empty()) return;
  if (cmd == "wait") {
    s_script_until = now + (uint32_t)atoi(a.c_str());
  } else if (cmd == "swipe" && has_side && index_of(b, kDirNames, 4) >= 0) {
    int x = PANEL_WIDTH / 2, ms = kSwipeMs;
    in >> x;
    if (!in) x = PANEL_WIDTH / 2;
    else if (!(in >> ms) || ms < 1) ms = kSwipeMs;
    swipe_start(side, index_of(b, kDirNames, 4), now, x, (uint32_t)ms);
  } else if (cmd == "turn" && has_side && atoi(b.c_str())) {
    int         ms = 1000;
    std::string two;
    in >> ms >> two;
    turn_start(side, atoi(b.c_str()), (uint32_t)SDL_max(ms, 1), now, two == "two");
  } else if (cmd == "pinch" && has_side) {
    int to = 0, ms = 1000;
    in >> to >> ms;
    drag_start(side, PANEL_WIDTH / 2 + atoi(b.c_str()), PANEL_HEIGHT / 2, to - atoi(b.c_str()), 0,
               (uint32_t)SDL_max(ms, 1), 0, now, true);
  } else if (cmd == "drag" && has_side) {
    int         y = PANEL_HEIGHT / 2, dx = 0, dy = 0, ms = kSwipeMs;
    std::string back;
    int times = 1;
    in >> y >> dx >> dy >> ms >> back;
    if (!(in >> times) || times < 1) times = 1;
    drag_start(side, atoi(b.c_str()), y, dx, dy, (uint32_t)SDL_max(ms, 1), back == "back" ? times : 0, now);
  } else if (cmd == "hold" && has_side) {
    const int x = atoi(b.c_str());
    int       y = PANEL_HEIGHT / 2, ms = 0;
    in >> y >> ms;
    hold_start(side, x, y, now, (uint32_t)SDL_max(ms, 60));
  } else if (cmd == "next" && has_side) {
    board_serial(side, 'n');
  } else if (cmd == "router" && !a.empty()) {
    router_set((uint32_t)atoi(a.c_str()));
  } else if (cmd == "link" && (a == "on" || a == "off")) {
    link_set(a == "on");
  } else if (cmd == "reset" && has_side) {
    board_reset(side);
  } else if (cmd == "view" && index_of(a, kViewNames, VIEW_COUNT) >= 0) {
    s_view = index_of(a, kViewNames, VIEW_COUNT);
  } else if (cmd == "light" && index_of(a, kLightNames, LIGHT_COUNT) >= 0) {
    s_light = index_of(a, kLightNames, LIGHT_COUNT);
  } else if (cmd == "key" && (a == "left" || a == "right")) {
    on_key(a == "left" ? SDLK_LEFT : SDLK_RIGHT, EYE_SIDE_LEFT);
  } else if (cmd == "key" && a.size() == 1) {
    on_key(a[0], EYE_SIDE_LEFT);
  } else if (cmd == "shot" && !a.empty()) {
    s_shot = a;
  } else if (cmd == "quit") {
    s_running = false;
  } else {
    fprintf(stderr, "sim: bad --exec command: %s %s %s\n", cmd.c_str(), a.c_str(), b.c_str());
    s_running = false;
  }
}

// --- Main ------------------------------------------------------------------

static SimShm* map_shm(int fd) {
  void* p = mmap(nullptr, sizeof(SimShm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) die("mmap");
  return (SimShm*)p;
}

int main(int argc, char** argv) {
  if (argc == 5 && !strcmp(argv[1], "--board")) {
    board_run(atoi(argv[2]), map_shm(atoi(argv[3])), atoi(argv[4]));
  }

  int fps = 22;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--fps") && i + 1 < argc && atoi(argv[i + 1]) > 0) {
      fps = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--exec") && i + 1 < argc) {
      std::istringstream in(argv[++i]);
      for (std::string c; std::getline(in, c, ';');) s_script.push_back(c);
    } else {
      printf("usage: eyesim [--fps N] [--exec \"cmd; cmd; ...\"]\n"
             "--exec commands: wait MS | swipe L|R left|right|up|down [X [MS]] | hold L|R X Y [MS] |\n"
             "  drag L|R X Y DX DY [MS [back [TIMES]]] | pinch L|R FROM TO [MS] (pixels from the middle) |\n"
             "  turn L|R DEGREES [MS [two]] | next L|R | link on|off | router CHANNEL | reset L|R |\n"
             "  view head|eyes|photo|panels|raw |\n"
             "  light room|dusk|night | key X|left|right | shot FILE.bmp | quit\n\nControls:\n");
      print_controls();
      return strcmp(argv[i], "--help") ? 1 : 0;
    }
  }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  s_capped_us = 1000000u / (uint32_t)fps;

  if (!realpath(argv[0], s_self)) die("realpath");
  char tmp[] = "/tmp/eyesim.XXXXXX";
  if ((s_shm_fd = mkstemp(tmp)) < 0) die("mkstemp");
  unlink(tmp);
  if (ftruncate(s_shm_fd, sizeof(SimShm)) < 0) die("ftruncate");
  s_shm           = map_shm(s_shm_fd);
  s_shm->frame_us = s_capped_us;
  s_shm->router   = EYE_SYNC_CHANNEL;
  if (socketpair(AF_UNIX, SOCK_DGRAM, 0, s_radio) < 0) die("socketpair");

  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
  // Shrink to fit small screens. The dummy driver keeps the full size so that
  // scripted screenshots always look the same.
  float    fit = 1;
  SDL_Rect screen;
  if (strcmp(SDL_GetCurrentVideoDriver(), "dummy") != 0 &&
      SDL_GetDisplayUsableBounds(0, &screen) == 0) {
    fit = SDL_min(1.0f, SDL_min(screen.w / (float)kWinW, (screen.h - 40) / (float)kWinH));
  }
  SDL_Window* win = SDL_CreateWindow(
      "eyesim", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, (int)(kWinW * fit),
      (int)(kWinH * fit), SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (win) s_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
  if (win && !s_ren) s_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
  if (s_ren) {
    s_photo_tex = load_photo();
    for (SDL_Texture*& t : s_eye_tex) {
      t = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                            PANEL_WIDTH, PANEL_HEIGHT);
    }
  }
  if (!s_photo_tex || !s_eye_tex[0] || !s_eye_tex[1]) {
    fprintf(stderr, "SDL: %s\n", SDL_GetError());
    return 1;
  }
  SDL_RenderSetLogicalSize(s_ren, kWinW, kWinH);  // also scales mouse coordinates

  print_controls();
  if (s_script.empty()) s_hint_until = SDL_GetTicks() + 6000;
  board_start(EYE_SIDE_LEFT);
  board_start(EYE_SIDE_RIGHT);

  int      hover = EYE_SIDE_LEFT, drag = -1;
  uint32_t title_at = 0, title_frames[2] = {0, 0};
  while (s_running) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_QUIT) {
        s_running = false;
      } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        on_key(e.key.keysym.sym, hover);
        s_hint_until = 0;
      } else if (e.type == SDL_MOUSEMOTION) {
        hover = e.motion.x < kWinW / 2 ? EYE_SIDE_LEFT : EYE_SIDE_RIGHT;
        if (drag >= 0) {
          int x, y;
          canvas_to_touch(drag, e.motion.x, e.motion.y, &x, &y);
          touch_move(drag, x, y);
        }
      } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
        const int side = e.button.x < kWinW / 2 ? EYE_SIDE_LEFT : EYE_SIDE_RIGHT;
        int       x, y;
        if (canvas_to_touch(side, e.button.x, e.button.y, &x, &y)) {
          drag = side;
          touch_down(side, x, y, SDL_GetModState() & KMOD_ALT);
        }
      } else if (e.type == SDL_MOUSEBUTTONUP && drag >= 0) {
        touch_up(drag);
        drag = -1;
      }
    }
    script_tick(SDL_GetTicks());
    boards_check_alive();

    draw();
    draw_help(SDL_GetTicks());
    if (!s_shot.empty()) {
      screenshot(s_shot);
      s_shot.clear();
    }
    SDL_RenderPresent(s_ren);

    const uint32_t now = SDL_GetTicks();
    if (now - title_at >= 1000) {
      const uint32_t f[2] = {s_shm->board[0].frames, s_shm->board[1].frames};
      for (int side = 0; side < 2; side++) {
        if (f[side] < title_frames[side]) title_frames[side] = 0;  // was reset
      }
      char title[160];
      snprintf(title, sizeof(title), "eyesim  |  %s, %s light  |  L %u fps  R %u fps  |  link %s  |  kick %s  |  h = help",
               kViewNames[s_view], kLightNames[s_light], (f[0] - title_frames[0]) * 1000 / (now - title_at),
               (f[1] - title_frames[1]) * 1000 / (now - title_at),
               s_shm->link_down ? "DOWN" : "up",
               s_shm->music_kick == 2 ? "OFF" : s_shm->music_kick ? "on" : "auto");
      SDL_SetWindowTitle(win, title);
      title_frames[0] = f[0];
      title_frames[1] = f[1];
      title_at        = now;
    }
    SDL_Delay(4);  // vsync does not block while the window is hidden
  }

  board_stop(EYE_SIDE_LEFT);
  board_stop(EYE_SIDE_RIGHT);
  SDL_Quit();
  return 0;
}
