// Contact sheets of the designs under a scripted finger, both eyes, as raw RGB565:
//   touch_shots DIR
// Writes DIR/<eye>_<gesture>.raw: 8 moments across, touched (left) eye above the other one,
// each 233x233. tools/make_touch_sheets.py turns them into pictures. Every eye runs twice,
// because the firmware keeps its state in globals.
#define main pixel_hash_main
#include "pixel_hash.cpp"
#undef main
#include <functional>
#include <string>

static constexpr int kSize = PANEL_WIDTH / 2, kShots = 8;
static uint16_t      s_sheet[2 * kSize][kShots * kSize];

struct Gesture {
  const char* name;
  float       seconds;  // on the glass
  float       until;    // of the last picture
  std::function<int(float t, float xy[4])> at;  // -1 .. 1, returns the number of fingers
};
static const Gesture k_gestures[] = {
    {"hold", 2.0f, 3.6f, [](float, float* p) { p[0] = 0.5f, p[1] = -0.3f; return 1; }},
    {"wipe", 1.2f, 3.2f, [](float t, float* p) { p[0] = -0.8f + 1.4f * t, p[1] = 0.35f * sinf(5 * t); return 1; }},
    {"turn", 1.6f, 4.0f, [](float t, float* p) { p[0] = 0.7f * cosf(4 * t), p[1] = 0.7f * sinf(4 * t); return 1; }},
    {"rub", 3.0f, 5.0f, [](float t, float* p) { p[0] = 0.5f * sinf(7 * t), p[1] = -0.4f; return 1; }},
    {"press", 2.0f, 3.2f, [](float, float* p) { p[0] = 0.12f, p[1] = 0.15f; return 1; }},
    {"stir", 3.0f, 4.2f, [](float t, float* p) { p[0] = 0.55f * cosf(2 * t), p[1] = 0.45f * sinf(3 * t); return 1; }},
    {"tap", 0.12f, 0.9f, [](float, float* p) { p[0] = 0.25f, p[1] = 0.1f; return 1; }},
    {"pinch", 1.4f, 2.8f, [](float t, float* p) {
       const float r = 0.2f + 0.45f * t;
       p[0] = r, p[1] = 0.2f, p[2] = -r, p[3] = -0.2f;
       return 2;
     }},
};

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  for (unsigned e = 0; e < EYE_GALLERY_NUM; e++) {
    eye_renderer_set_active(&eye_gallery[e]);
    if (!fx_tracks_fingers(g_eye->fx)) continue;
    for (const Gesture& g : k_gestures) {
      for (int side = 0; side < 2; side++) {
        g_eye_side = side;
        s_now_us += 100000000;
        const uint32_t start = s_now_us / 1000 + 2000;
        eye_anim_init();
        eye_anim_reset_epoch(1234);
        eye.blink.state = NOBLINK;
        uint32_t   step = 0;
        int        shot = 0;
        FxContacts fingers{};
        fx_set_contacts(g_eye->fx, {}, true, start);
        fx_set_contacts(g_eye->fx, {}, false, start);
        while (shot < kShots) {
          s_now_us += 33000;
          if (s_now_us / 100000 != (s_now_us - 33000) / 100000) eye_anim_on_pulse(++step);
          const uint32_t now = s_now_us / 1000;
          const float    t   = ((int32_t)(now - start)) / 1000.0f;
          float          p[4] = {};
          const int      n    = t >= 0 && t < g.seconds ? g.at(t, p) : 0;
          if (n != fingers.count) fingers.changed = now;
          fingers.count = (uint8_t)n;
          for (int i = 0; i < n; i++) {
            fingers.point[i] = {(uint8_t)(127.5f + 127 * p[2 * i]), (uint8_t)(127.5f + 127 * p[2 * i + 1])};
          }
          fx_set_contacts(g_eye->fx, fingers, side == EYE_SIDE_RIGHT, now);
          frame((g_eye->iris_min + g_eye->iris_max) / 2);
          if (t < g.until * (shot + 1) / kShots) continue;
          for (int y = 0; y < kSize; y++) {
            for (int x = 0; x < kSize; x++) {
              // Panel rows are columns of the picture, from right to left.
              const int px = DISPLAY_ROTATE_CCW90 ? 2 * y : 2 * x, py = DISPLAY_ROTATE_CCW90 ? PANEL_WIDTH - 1 - 2 * x : 2 * y;
              s_sheet[side * kSize + y][shot * kSize + x] = s_picture[py * PANEL_WIDTH + px];
            }
          }
          shot++;
        }
      }
      const std::string path = std::string(argv[1]) + "/" + g_eye->name + "_" + g.name + ".raw";
      FILE* f = fopen(path.c_str(), "wb");
      if (!f) return 1;
      fwrite(s_sheet, sizeof s_sheet, 1, f);
      fclose(f);
    }
  }
}
