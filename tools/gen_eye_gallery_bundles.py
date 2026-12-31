#!/usr/bin/env python3
"""Emit generated/eye_gallery_limits.h and eye_gallery_bundles.cpp (sketch root).

Run from repo root:  python3 tools/gen_eye_gallery_bundles.py
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# (slug for C identifiers, path relative to ROOT)
#
# Flash: this set uses 42% of a 6.25 MB app partition, with updates over WiFi. `default_large.h`
# (not listed) would take about 570 KB.
SPECS: list[tuple[str, str]] = [
    # Photorealistic 240² eyes, see tools/render_eyes.py.
    ("cheshire_almond", "data/cheshireAlmondEye.h"),
    ("amber_almond", "data/amberAlmondEye.h"),
    ("emerald_almond", "data/emeraldAlmondEye.h"),
    ("ember_almond", "data/emberAlmondEye.h"),
    # Not in the firmware; uncomment to add.
    # ("cheshire", "data/cheshireEye.h"),
    # ("amber", "data/amberEye.h"),
    # ("cheshire_full", "data/cheshireFullEye.h"),
    # ("amber_full", "data/amberFullEye.h"),
    # ("emerald_full", "data/emeraldFullEye.h"),
    # ("ember_full", "data/emberFullEye.h"),
    # ("cat", "data/catEye.h"),
    # ("dragon", "data/dragonEye.h"),
    # ("nauga", "data/naugaEye.h"),
    # ("terminator", "data/terminatorEye.h"),
    # ("default", "data/defaultEye.h"),
    # ("doe", "data/doeEye.h"),
    # ("goat", "data/goatEye.h"),
    # ("newt", "data/newtEye.h"),
    # ("nosclera", "data/noScleraEye.h"),
    # ("owl", "data/owlEye.h"),
]

# Computed designs (fx_eyes.cpp), after the baked ones: (name, FxId).
FX: list[tuple[str, str]] = [
    ("glitch_almond", "FX_GLITCH_ALMOND"),
    ("disco", "FX_DISCO"),
    ("laser", "FX_LASER"),
    ("tunnel", "FX_TUNNEL"),
    ("hypno", "FX_HYPNO"),
    # ("grin", "FX_GRIN"),  # not in the firmware
    ("symbols", "FX_SYMBOLS"),
    ("kaleido", "FX_KALEIDO"),
    ("vinyl", "FX_VINYL"),
    ("acid", "FX_ACID"),
    ("sticker", "FX_STICKER"),
    # ("sticker_black", "FX_STICKER_BLACK"),  # not in the firmware
    ("trippy", "FX_TRIPPY"),
    ("disco_grin", "FX_DISCO_GRIN"),
    ("cat_tunnel", "FX_CAT_TUNNEL"),
    ("kitties", "FX_KITTIES"),
    # These need music, see "Moving to the music" in README.md.
    ("equalizer", "FX_EQUALIZER"),
    ("alice_vortex", "FX_VORTEX"),
    ("event_horizon", "FX_HORIZON"),
    ("ping_pong", "FX_PING_PONG"),
    ("scope", "FX_SCOPE"),
    ("aurora", "FX_AURORA"),
    # A left swipe from the boot eye visits these in reverse order.
    ("liquid_chrome", "FX_CHROME"),
    ("dragon_awakening", "FX_DRAGON"),
    ("storm", "FX_STORM"),
    ("dmt", "FX_DMT"),
    ("plasma", "FX_PLASMA"),
    # No eye: what the microphones hear. One swipe back from the boot eye.
    ("bpm", "FX_MUSIC"),
]

FX_WIDTH = {
    "FX_AURORA": "FX_AURORA_SIZE", "FX_DRAGON": "FX_DRAGON_SIZE",
    "FX_PLASMA": "FX_SHOW_SIZE", "FX_DMT": "FX_SHOW_SIZE",
    "FX_STORM": "FX_SHOW_SIZE", "FX_CHROME": "FX_SHOW_SIZE",
    "FX_MUSIC": "FX_MUSIC_SIZE",
}

# Computed designs that have the shape of an almond eye and use its tables.
FX_ALMOND = {"glitch_almond"}

INT_DEFINES = [
    "SCREEN_WIDTH",
    "SCREEN_HEIGHT",
    "SCLERA_WIDTH",
    "SCLERA_HEIGHT",
    "IRIS_WIDTH",
    "IRIS_HEIGHT",
    "IRIS_MAP_WIDTH",
    "IRIS_MAP_HEIGHT",
]


def parse_int_defines(text: str) -> dict[str, int]:
    defs: dict[str, int] = {}
    for name in INT_DEFINES:
        pat = re.compile(rf"^#define\s+{re.escape(name)}\s+(\d+)", re.MULTILINE)
        ms = list(pat.finditer(text))
        if ms:
            defs[name] = int(ms[-1].group(1))
    for name in ("IRIS_MIN", "IRIS_MAX", "LID_SHADE", "LID_DROP_MIN", "LID_DROP_MAX", "FULL_DISC"):
        pat = re.compile(rf"^#define\s+{re.escape(name)}\s+(\d+)", re.MULTILINE)
        ms = list(pat.finditer(text))
        if ms:
            defs[name] = int(ms[-1].group(1))
    return defs


def strip_symmetrical_eyelid_keep_else(text: str) -> str:
    """Sketch builds without SYMMETRICAL_EYELID; keep only #else branch."""
    key = "#ifdef SYMMETRICAL_EYELID"
    out: list[str] = []
    pos = 0
    while True:
        i = text.find(key, pos)
        if i < 0:
            out.append(text[pos:])
            break
        out.append(text[pos:i])
        e = text.find("#else", i)
        if e < 0:
            raise ValueError("SYMMETRICAL_EYELID block missing #else")
        fi = text.find("#endif // SYMMETRICAL_EYELID", e)
        if fi < 0:
            fi = text.find("#endif", e)
            if fi < 0:
                raise ValueError("SYMMETRICAL_EYELID block missing #endif")
        line_end = text.find("\n", fi)
        if line_end < 0:
            line_end = len(text)
        else:
            line_end += 1
        # body: after #else line through before #endif
        else_start = text.find("\n", e)
        if else_start < 0:
            else_start = e + len("#else")
        else:
            else_start += 1
        middle = text[else_start:fi]
        out.append(middle)
        pos = line_end
    return "".join(out)


def strip_define_lines(text: str, names: list[str]) -> str:
    for name in names:
        text = re.sub(rf"^#define\s+{re.escape(name)}\b.*\n", "", text, flags=re.MULTILINE)
    return text


def expand_macro_brackets(text: str, d: dict[str, int]) -> str:
    sw, sh = d["SCREEN_WIDTH"], d["SCREEN_HEIGHT"]
    sclw, sclh = d["SCLERA_WIDTH"], d["SCLERA_HEIGHT"]
    imw, imh = d["IRIS_MAP_WIDTH"], d["IRIS_MAP_HEIGHT"]
    text = text.replace(
        "[SCLERA_HEIGHT * SCLERA_WIDTH]", f"[{sclh * sclw}]"
    )
    text = text.replace(
        "[IRIS_MAP_HEIGHT * IRIS_MAP_WIDTH]", f"[{imh * imw}]"
    )
    text = text.replace(
        "[SCREEN_HEIGHT * SCREEN_WIDTH]", f"[{sh * sw}]"
    )
    return text


def rename_tables(text: str, slug: str) -> str:
    pre = f"eye_{slug}_"
    text = text.replace("const uint16_t sclera[", f"const uint16_t {pre}sclera[")
    text = text.replace("const uint16_t iris[", f"const uint16_t {pre}iris[")
    text = text.replace("const uint8_t upper[", f"const uint8_t {pre}upper[")
    text = text.replace("const uint8_t lower[", f"const uint8_t {pre}lower[")
    text = text.replace("const uint16_t polar[", f"const uint16_t {pre}polar[")
    text = text.replace("const int16_t lid_curves[", f"const int16_t {pre}lid_curves[")
    return text


def transform_asset(raw: str, slug: str) -> str:
    t = strip_symmetrical_eyelid_keep_else(raw)
    d = parse_int_defines(raw)
    for k in INT_DEFINES:
        if k not in d:
            raise ValueError(f"{slug}: missing #define {k}")
    t = strip_define_lines(t, INT_DEFINES + ["IRIS_MIN", "IRIS_MAX", "LID_SHADE", "LID_DROP_MIN", "LID_DROP_MAX", "FULL_DISC"])
    t = expand_macro_brackets(t, d)
    t = rename_tables(t, slug)
    return t


def share_equal_tables(text: str, seen: dict[str, str]) -> tuple[str, dict[str, str]]:
    """Drop tables that an earlier eye already has. Returns the text and, for
    every table of this eye, the name of the table to use."""
    names: dict[str, str] = {}

    def visit(m: re.Match[str]) -> str:
        name = m.group(2)
        names[name] = seen.setdefault(m.group(1) + m.group(3), name)
        return m.group(0) if names[name] == name else f"// {name}: same as {names[name]}\n"

    text = re.sub(r"const (u?int\w+) (\w+)\[[^\]]*\] PROGMEM\s*=\s*(\{.*?\});\n?", visit, text, flags=re.DOTALL)
    return text, names


def main() -> int:
    max_sw = max_sh = 0
    rows: list[tuple[str, str, dict[str, int]]] = []

    for slug, rel in SPECS:
        path = ROOT / rel
        raw = path.read_text(encoding="utf-8", errors="replace")
        d = parse_int_defines(raw)
        for k in INT_DEFINES:
            if k not in d:
                print(f"error: {slug} missing {k}", file=sys.stderr)
                return 1
        max_sw = max(max_sw, d["SCREEN_WIDTH"])
        max_sh = max(max_sh, d["SCREEN_HEIGHT"])
        rows.append((slug, rel, d))

    if any(fx in FX_WIDTH for _, fx in FX):
        max_sw, max_sh = max(466, max_sw), max(466, max_sh)

    gen_dir = ROOT / "generated"
    gen_dir.mkdir(parents=True, exist_ok=True)
    limits_h = gen_dir / "eye_gallery_limits.h"
    limits_h.write_text(
        f"""#pragma once
// Generated by tools/gen_eye_gallery_bundles.py — do not edit.
#include <stdint.h>
constexpr unsigned EYE_GALLERY_MAX_SCREEN_W = {max_sw};
constexpr unsigned EYE_GALLERY_MAX_SCREEN_H = {max_sh};
""",
        encoding="utf-8",
    )

    cpp_parts: list[str] = [
        "// Generated by tools/gen_eye_gallery_bundles.py — do not edit.\n"
        '#include <Arduino.h>\n'
        '#include "eye_runtime.h"\n'
        '#include "fx_eyes.h"\n\n'
    ]

    inits: list[str] = []
    seen: dict[str, str] = {}
    almond: tuple[str, str] | None = None  # fields of the first eye with lid_curves

    for slug, rel, d in rows:
        raw = (ROOT / rel).read_text(encoding="utf-8", errors="replace")
        body, tables = share_equal_tables(transform_asset(raw, slug), seen)
        cpp_parts.append(f"// --- begin {slug} ({rel}) ---\n")
        cpp_parts.append(body)
        if not cpp_parts[-1].endswith("\n"):
            cpp_parts.append("\n")
        cpp_parts.append(f"// --- end {slug} ---\n\n")

        pre = f"eye_{slug}_"
        iris_min = d.get("IRIS_MIN", 90)
        iris_max = d.get("IRIS_MAX", 130)
        inits.append(
            f"""  {{
    .name = "{slug}",
    .screen_w = {d["SCREEN_WIDTH"]},
    .screen_h = {d["SCREEN_HEIGHT"]},
    .sclera_width = {d["SCLERA_WIDTH"]},
    .sclera_height = {d["SCLERA_HEIGHT"]},
    .iris_width = {d["IRIS_WIDTH"]},
    .iris_height = {d["IRIS_HEIGHT"]},
    .iris_map_width = {d["IRIS_MAP_WIDTH"]},
    .iris_map_height = {d["IRIS_MAP_HEIGHT"]},
    .iris_min = {iris_min},
    .iris_max = {iris_max},
    .lid_shade = {d.get("LID_SHADE", 0)},
    .lid_drop_min = {d.get("LID_DROP_MIN", 0)},
    .lid_drop_max = {d.get("LID_DROP_MAX", 0)},
    .full_disc = {"true" if d.get("FULL_DISC") else "false"},
    .sclera = {tables.get(pre + "sclera", "nullptr")},
    .iris = {tables.get(pre + "iris", "nullptr")},
    .upper = {tables.get(pre + "upper", "nullptr")},
    .lower = {tables.get(pre + "lower", "nullptr")},
    .lid_curves = {tables.get(pre + "lid_curves", "nullptr")},
    .polar = {tables.get(pre + "polar", "nullptr")},
  }}"""
        )

        if not almond and pre + "lid_curves" in tables and d["SCREEN_WIDTH"] == 240:  # FX_SIZE
            almond = f"""
    .iris_width = {d["IRIS_WIDTH"]},
    .iris_height = {d["IRIS_HEIGHT"]},""", f"""
    .lid_shade = {d["LID_SHADE"]},
    .lid_drop_min = {d["LID_DROP_MIN"]},
    .lid_drop_max = {d["LID_DROP_MAX"]},
    .lid_curves = {tables[pre + "lid_curves"]},
    .polar = {tables[pre + "polar"]},"""

    for name, fx in FX:
        if name in FX_ALMOND and not almond:
            print(f"error: {name} needs an almond eye in SPECS", file=sys.stderr)
            return 1
        size, shape = almond if name in FX_ALMOND else ("", "")
        width = FX_WIDTH.get(fx, "FX_SIZE")
        inits.append(
            f"""  {{
    .name = "{name}",
    .screen_w = {width},
    .screen_h = {width},{size}
    .iris_min = 90,
    .iris_max = 130,{shape}
    .fx = {fx},
  }}"""
        )

    cpp_parts.append(
        "// `extern const` required at file scope so symbols are visible across TUs\n"
        "// (plain `const` globals have internal linkage in C++).\n"
        "extern const EyeRuntime eye_gallery[] = {\n"
        + ",\n".join(inits)
        + "\n};\n\n"
        "extern const unsigned EYE_GALLERY_NUM = "
        "sizeof(eye_gallery) / sizeof(eye_gallery[0]);\n"
    )

    out_cpp = ROOT / "eye_gallery_bundles.cpp"
    out_cpp.write_text("".join(cpp_parts), encoding="utf-8")
    print(f"Wrote {limits_h.relative_to(ROOT)}  max_screen=({max_sw}x{max_sh})")
    print(f"Wrote {out_cpp.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
