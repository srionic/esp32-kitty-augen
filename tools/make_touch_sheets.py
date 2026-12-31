# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "pillow"]
# ///
"""Pictures of the designs under a scripted finger, to judge touch effects without a board.

    uv run tools/make_touch_sheets.py OUT_DIR [EYE ...]     (needs a C++ compiler)

Writes OUT_DIR/<eye>.png: per gesture 8 moments from left to right, the touched left eye
above the right one, which follows by radio. The gestures are in sim/touch_shots.cpp.
"""
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["sim/touch_shots.cpp", "eye_anim.cpp", "eye_gallery_bundles.cpp", "render_perf.cpp",
           "render_cores.cpp", "fx_eyes.cpp", "fx_aurora.cpp", "fx_show.cpp", "fx_touch.cpp",
           "fx_music.cpp", "music.cpp", "line_canvas.cpp", "stage.cpp", "dance.cpp", "beat_overlay.cpp"]

if len(sys.argv) < 2:
    sys.exit(__doc__)
out = Path(sys.argv[1]).resolve()
out.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(["c++", "-std=gnu++17", "-O2", "-funsigned-char", "-DMUSIC_DANCE=0", "-Wno-unused-function", "-Isim/shim",
                    "-I.", "-Isim", *SOURCES, "-o", f"{tmp}/touch_shots"], cwd=ROOT, check=True)
    Path(tmp, "raw").mkdir()
    subprocess.run([f"{tmp}/touch_shots", f"{tmp}/raw"], check=True)
    sheets = defaultdict(list)
    for path in sorted(Path(tmp, "raw").iterdir()):
        eye, gesture = path.stem.rsplit("_", 1)
        if len(sys.argv) > 2 and eye not in sys.argv[2:]:
            continue
        p = np.fromfile(path, dtype="<u2").reshape(466, -1).astype(int)
        rgb = np.stack([(p >> 11) * 255 // 31, (p >> 5 & 63) * 255 // 63, (p & 31) * 255 // 31], -1)
        picture = Image.fromarray(rgb.astype(np.uint8))
        ImageDraw.Draw(picture).text((4, 2), gesture, fill="white")
        sheets[eye].append(picture)
for eye, pictures in sheets.items():
    w, h = pictures[0].size
    sheet = Image.new("RGB", (w, (h + 6) * len(pictures)), (60, 60, 60))
    for i, picture in enumerate(pictures):
        sheet.paste(picture, (0, i * (h + 6)))
    sheet.save(out / f"{eye}.png")
    print(out / f"{eye}.png")
