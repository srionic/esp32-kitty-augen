// Writes frames of every eye in the gallery as raw RGB565, for tools/make_eye_overview.py.
//   eye_shots DIR    one file per second and eye: DIR/<name>_<second>.raw
#define main pixel_hash_main
#include "pixel_hash.cpp"
#undef main

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  for (unsigned e = 0; e < EYE_GALLERY_NUM; e++) {
    eye_renderer_set_active(&eye_gallery[e]);
    g_eye_side = EYE_SIDE_LEFT;
    s_now_us   = 1000000;
    s_rand     = 1;
    eye_anim_init();
    uint32_t seed = 1234;  // from the name: independent of the order of the eyes
    for (const char* c = g_eye->name; *c; c++) seed = seed * 31 + (uint8_t)*c;
    eye_anim_reset_epoch(seed);
    eye.blink.state = NOBLINK;
    uint32_t step   = 0;
    for (int n = 1; n <= 24 * 30; n++) {
      s_now_us += 33333;
      if (s_now_us / 100000 != (s_now_us - 33333) / 100000) eye_anim_on_pulse(++step);
      frame((g_eye->iris_min + g_eye->iris_max) / 2);
      if (n % 30) continue;
      char path[512];
      snprintf(path, sizeof path, "%s/%s_%02d.raw", argv[1], g_eye->name, n / 30);
      FILE* f = fopen(path, "wb");
      if (!f) return 1;
      fwrite(s_picture, sizeof s_picture, 1, f);
      fclose(f);
    }
  }
}
