# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "pillow"]
# ///
"""Write docs/eye-styles.md: every eye with picture, frame rate and flash use.

Run from anywhere with: uv run tools/make_eye_overview.py   (needs a C++ compiler)

Renders all eyes, also those that are commented out in gen_eye_gallery_bundles.py, with
the firmware's renderer in a temporary copy. The frame rates come from the table under
"Performance" in README.md, the flash use from the sizes of the tables.
"""
from __future__ import annotations

import re
import shutil
import subprocess
import tempfile
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "docs/eye-styles.md"
PICTURES = ROOT / "docs/eye-styles"
SIZE = 240  # pixels of a picture
PANEL = 466

# name: (second of the animation that the picture shows, description)
EYES = {
    "cheshire_almond": (17, "Photorealistic, lids follow the outline on the head; looks at the finger. Shown at startup"),
    "amber_almond": (23, "Same in amber. `cat_tunnel` borrows its iris"),
    "emerald_almond": (23, "Same in green"),
    "ember_almond": (22, "Same in red and yellow"),
    "glitch_almond": (6, "Neon cat eye on a bad video connection; looks at the finger"),
    "disco": (13, "Mirror ball with moving spotlights; can be spun"),
    "laser": (7, "Fan of beams that leave light behind; can be turned"),
    "tunnel": (15, "Flight through frames that change shape; can be stretched and twisted"),
    "hypno": (14, "Spirals that turn against each other; can be wound up and dented"),
    "symbols": (9, "Heart, X, star, smiley, flipping like a coin; can be turned and flipped"),
    "kaleido": (18, "Kaleidoscope with twelve mirrored wedges; turning changes the pattern"),
    "vinyl": (8, "Record with the logo as its label; can be turned"),
    "acid": (16, "Flowing acid colors; can be wiped like a liquid"),
    "sticker": (12, "The logo on glitter foil; can be turned"),
    "trippy": (3, "The logo as a melting neon sign; can be stirred"),
    "disco_grin": (3, "The cat with a mirror ball in its mouth; can be turned"),
    "cat_tunnel": (13, "Endless dive from cat to cat; can be turned"),
    "kitties": (4, "A hundred neon cats stream out of the pupil; can be turned"),
    "equalizer": (9, "The sound as bars of LEDs around the pupil. Made for music, like the next four"),
    "alice_vortex": (3, "Twisted chessboard that falls into the pupil"),
    "event_horizon": (7, "Black hole in a glowing disk"),
    "ping_pong": (4, "Flashes from eye to eye on the beat; without music a ball goes to and fro"),
    "scope": (5, "Line of an oscilloscope that kicks out on the beat"),
    "aurora": (8, "Ribbons of light unfold into a rosette; can be turned"),
    "liquid_chrome": (18, "Chrome drops that split and merge; can be wiped like a liquid"),
    "dragon_awakening": (4, "Molten fibers around a slit pupil; looks at the finger, the slit can be turned"),
    "storm": (14, "Lightning in dark clouds; strikes the finger"),
    "dmt": (13, "Twisting fractal tunnel; can be turned"),
    "plasma": (6, "Filaments from a hot core; can be turned"),
    "bpm": (24, "No eye: tempo, beat 1-32, missing kick and drops from the microphones (invented here)"),
    "cheshire": (8, "Photorealistic with a slanted, grim upper lid"),
    "amber": (6, "Same in amber"),
    "cheshire_full": (3, "Photorealistic, iris up to the edge, lids only for blinking"),
    "amber_full": (3, "Same in amber"),
    "emerald_full": (3, "Same in green"),
    "ember_full": (3, "Same in red and yellow"),
    "cat": (15, "Adafruit classic"),
    "dragon": (18, "Adafruit classic"),
    "nauga": (8, "Adafruit classic"),
    "terminator": (3, "Adafruit classic"),
    "default": (10, "Adafruit classic, human eye"),
    "doe": (16, "Adafruit classic"),
    "goat": (2, "Adafruit classic"),
    "newt": (3, "Adafruit classic"),
    "nosclera": (5, "Adafruit classic"),
    "owl": (9, "Adafruit classic"),
    "grin": (4, "Cheshire grin, the fur stripes fade away"),
    "sticker_black": (12, "`sticker` on black, only the grin glitters"),
}

# Tables of the computed eyes: name -> (file, table). They are used in the code, so unlike
# those of the baked eyes the generator knows nothing about them.
FX_TABLES = {
    "vinyl": [("data/logo.h", "logo_label")],
    "sticker": [("data/logo.h", "logo_sticker")],
    "sticker_black": [("data/logo.h", "logo_sticker")],
    "disco_grin": [("data/logo.h", "logo_sticker")],
    "cat_tunnel": [("data/logo.h", "logo_sticker")],
    "trippy": [("data/logo.h", "logo_neon")],
    "liquid_chrome": [("generated/liquid_light.h", "liquid_light")],
    "dragon_awakening": [("generated/dragon_heat.h", "dragon_heat")],
    "storm": [("generated/cloud_layer.h", "cloud_layer")],
    "dmt": [("generated/crystal_wall.h", "crystal_wall"), ("generated/show_polar.h", "show_polar")],
}


def table_bytes(text: str) -> dict[str, int]:
    """Size of every table in a source file."""
    sizes = {}
    for bits, name, dims in re.findall(r"const u?int(\d+)_t (\w+)((?:\[[\d *]+\])+) PROGMEM", text):
        sizes[name] = int(bits) // 8 * int(np.prod([int(n) for n in re.findall(r"\d+", dims)]))
    return sizes


def gallery(bundles: str) -> dict[str, dict]:
    """The entries of eye_gallery[]: tables and size of the source picture."""
    limits = dict(re.findall(r"#define (FX_\w*SIZE) (\d+)", (ROOT / "fx_eyes.h").read_text()))
    eyes = {}
    for entry in bundles[bundles.index("eye_gallery[] = {"):].split(".name = ")[1:]:
        width = re.search(r"\.screen_w = (\w+)", entry)[1]
        eyes[entry.split('"')[1]] = {
            "px": int(limits.get(width, width)),
            "fx": ".fx = " in entry,
            "tables": set(re.findall(r"= (eye_\w+)", entry)),
        }
    return eyes


def render(tmp: Path) -> str:
    """Render all eyes into tmp/raw. Returns eye_gallery_bundles.cpp with all of them."""
    src = tmp / "src"
    shutil.copytree(ROOT, src, ignore=shutil.ignore_patterns(
        ".*", "build*", "assets", "docs", "wifi_secrets.h"))
    generator = src / "tools/gen_eye_gallery_bundles.py"
    generator.write_text(re.sub(r'^    # \("', '    ("', generator.read_text(), flags=re.M))
    subprocess.run(["python3", generator], check=True, stdout=subprocess.DEVNULL)
    code = [src / f for f in ("sim/eye_shots.cpp", "eye_anim.cpp", "eye_gallery_bundles.cpp",
                              "render_cores.cpp", "render_perf.cpp", "music.cpp", "line_canvas.cpp", "stage.cpp", "dance.cpp", "beat_overlay.cpp")] + sorted(src.glob("fx_*.cpp"))
    subprocess.run(["c++", "-std=gnu++17", "-O2", "-funsigned-char", "-DMUSIC_DANCE=0", f"-I{src}/sim/shim", f"-I{src}",
                    *code, "-o", tmp / "eye_shots"], check=True)
    (tmp / "raw").mkdir()
    subprocess.run([tmp / "eye_shots", tmp / "raw"], check=True)
    return (src / "eye_gallery_bundles.cpp").read_text()


def picture(raw: Path) -> Image.Image:
    # The stream is turned by 90 degrees (DISPLAY_ROTATE_CCW90).
    p = np.fromfile(raw, "<u2").reshape(PANEL, PANEL)[::-1].T
    rgb = np.stack([(p >> 11) * 255 // 31, (p >> 5 & 63) * 255 // 63, (p & 31) * 255 // 31], -1)
    img = Image.fromarray(rgb.astype(np.uint8)).resize((SIZE, SIZE), Image.LANCZOS)
    mask = Image.new("L", (SIZE * 4, SIZE * 4), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, SIZE * 4 - 1, SIZE * 4 - 1), fill=255)
    img.putalpha(mask.resize((SIZE, SIZE), Image.LANCZOS))
    return img


def main() -> None:
    fps = dict(re.findall(r"^\| `(\w+)`[^|]*\|[^|]*\| \*\*([\d.]+) FPS\*\*",
                          (ROOT / "README.md").read_text(), flags=re.M))
    active = list(gallery((ROOT / "eye_gallery_bundles.cpp").read_text()))

    with tempfile.TemporaryDirectory() as t:
        bundles = render(Path(t))
        eyes = gallery(bundles)
        if set(eyes) != set(EYES):
            raise SystemExit(f"EYES in this script does not fit: {sorted(set(eyes) ^ set(EYES))}")
        PICTURES.mkdir(exist_ok=True)
        for old in PICTURES.glob("*.webp"):
            old.unlink()
        for name, (second, _) in EYES.items():
            picture(Path(t) / f"raw/{name}_{second:02d}.raw").save(PICTURES / f"{name}.webp", quality=88)

    size = table_bytes(bundles)
    for name, tables in FX_TABLES.items():
        for file, table in tables:
            size[table] = table_bytes((ROOT / file).read_text())[table]
            eyes[name]["tables"].add(table)
    users = defaultdict(list)
    for name in active:
        for table in eyes[name]["tables"]:
            users[table].append(name)

    def kb(tables) -> int:
        return round(sum(size[t] for t in tables) / 1024)

    def flash(name: str) -> str:
        eye = eyes[name]
        if name not in active:
            extra = kb(t for t in eye["tables"] if not users[t])
            return f"+{extra} KB" if extra else "+ < 10 KB"
        own = kb(t for t in eye["tables"] if len(users[t]) == 1)
        shared = kb(t for t in eye["tables"] if len(users[t]) > 1)
        text = f"**{own} KB**" if own else "**< 10 KB**"
        return text + (f"<br>+ {shared} KB shared" if shared else "")

    def table(names) -> str:
        lines = ["| | Eye | FPS | Flash | Source pixels | |", "|---|---|---:|---:|---:|---|"]
        for n in names:
            rate = f"**{fps[n]}**" if n in fps else "–"
            lines.append(f'| <img src="eye-styles/{n}.webp" width="120" alt="{n}"> | `{n}` | {rate} '
                         f'| {flash(n)} | {eyes[n]["px"]}² | {EYES[n][1]} |')
        return "\n".join(lines)

    groups = defaultdict(set)
    for t, names in users.items():
        if len(names) > 1:
            groups[tuple(names)].add(t)
    shared = "\n".join(f"- **{kb(ts)} KB:** " + ", ".join(f"`{n}`" for n in names)
                       for names, ts in sorted(groups.items(), key=lambda g: -kb(g[1])))

    OUT.write_text(f"""<!-- Generated by tools/make_eye_overview.py, do not edit. -->
# Eye styles

All {len(eyes)} eyes in this repo: {len(active)} are in the firmware, {len(eyes) - len(active)} are switched off. The pictures come from the firmware's renderer and show the left eye; the AMOLED looks more saturated.

- **FPS:** measured on the board with both cores, see [Performance](../README.md#performance). "–" = never measured.
- **Flash:** size of the picture tables that only this eye uses, so what removing it frees. "< 10 KB" means that it has none and consists of code. Shared tables only go with the last eye that uses them.

To switch eyes on or off, see [Eye gallery](../README.md#eye-gallery-runtime-default-firmware).

## In the firmware

In the order of the gallery; a swipe to the right shows the next one.

{table(active)}

Shared tables:

{shared}

Commenting out a computed eye (from `{next(n for n in active if eyes[n]["fx"])}` on) in the list does not free its tables yet, because the code still refers to them.

## Switched off

"+" is what this eye alone would add to the current firmware. `cheshire` and `amber` share their tables, and so do the four `_full` eyes: the second one costs next to nothing.

{table(n for n in EYES if n not in active)}

## Updating this page

```bash
uv run tools/make_eye_overview.py
```

Run it after adding, removing or changing an eye, and after new measurements in the README. A new eye also needs a line in `EYES` in the script, and in `FX_TABLES` if it is computed and has tables of its own.
""")
    print(f"Wrote {OUT.relative_to(ROOT)} and {len(eyes)} pictures")


if __name__ == "__main__":
    main()
