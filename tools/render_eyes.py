#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["numpy", "scipy", "pillow"]
# ///
"""Renders the photorealistic cat eyes: high-resolution masters and firmware tables.

    uv run tools/render_eyes.py            masters of all designs + firmware headers
    uv run tools/render_eyes.py --fw       firmware headers only
    python3 tools/gen_eye_gallery_bundles.py     afterwards, to link them

Writes
  assets/eyes/iris_<color>.png   iris unrolled: x = around the pupil, y = rim (top) to pupil
  assets/eyes/eye_<design>.png   the finished eye as the round display shows it
  data/<name>Eye.h               tables for the designs in FIRMWARE, at FW_RES

Everything is computed, so any resolution is possible: change FW_RES (panel: 466).
The polar table has 9 bits of angle and 7 bits of depth, which is enough up to
about 256; beyond that its format in the renderer has to grow as well.

No reflections are drawn: the glass of the real displays has its own.

Coordinates: the display is the unit disc, y down. Lids are drawn for the right
display (nose on the left); the firmware mirrors them for the other one.
"""
import pathlib
import sys

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter, map_coordinates

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW_RES = 240             # firmware pixels across the display
FW_IRIS = (512, 96)      # firmware iris texture: angle steps (max 512), depth steps
MASTER_IRIS = (3072, 512)
MASTER_RES = 932         # 2x panel

IRIS_R = 1.06            # iris radius; slightly larger than the display
TRAVEL = 0.30            # how far the gaze moves the iris in each direction
PUPIL = (0.11, 0.21)     # narrowest and widest pupil (q, see pupil_shape). Each board
                         # picks its own size, so a wide range looks uneven.
Q_REF = 0.15             # pupil at which iris texture and lighting are drawn
LID_SHADE = 28           # depth of the shadow below the upper lid, in lid steps

# --- Designs ----------------------------------------------------------------
# Color ramps run from the pupil (0) to the rim (1), in sRGB. fiber: 0 = velvet,
# 1 = strands. ramp2 is mixed in by patches, ramp3 colors the bright strands.
COLORS = {
    "amber": dict(seed=11, fiber=.45, limb=.17, gain=1.1, mix=.7,
        ramp=[(0, (150, 74, 8)), (.12, (232, 140, 14)), (.5, (255, 172, 26)), (.8, (226, 120, 10)), (1, (120, 50, 4))],
        ramp2=[(0, (205, 120, 16)), (.5, (255, 200, 60)), (1, (170, 84, 8))],
        ramp3=[(0, (255, 205, 90)), (1, (255, 190, 60))]),
    "emerald": dict(seed=23, fiber=.5, limb=.18, gain=1.15, mix=.8,
        ramp=[(0, (70, 130, 36)), (.15, (112, 186, 66)), (.5, (128, 190, 104)), (.8, (146, 160, 84)), (1, (60, 70, 30))],
        ramp2=[(0, (92, 160, 50)), (.5, (80, 168, 120)), (1, (120, 120, 60))],
        ramp3=[(0, (190, 235, 130)), (1, (200, 220, 150))]),
    "cheshire": dict(seed=37, fiber=.85, limb=.24, gain=1.25, mix=.5,
        ramp=[(0, (120, 190, 70)), (.18, (90, 206, 150)), (.5, (52, 178, 206)), (.8, (24, 112, 172)), (1, (8, 40, 80))],
        ramp2=[(0, (170, 215, 90)), (.4, (110, 220, 210)), (1, (20, 90, 150))],
        ramp3=[(0, (225, 250, 190)), (1, (190, 240, 250))]),
    "ember": dict(seed=71, fiber=1., limb=.30, gain=1.7, mix=.5,
        ramp=[(0, (255, 226, 90)), (.16, (255, 170, 24)), (.42, (236, 84, 8)), (.72, (130, 22, 6)), (1, (26, 4, 3))],
        ramp2=[(0, (255, 240, 140)), (.35, (255, 130, 14)), (1, (80, 10, 6))],
        ramp3=[(0, (255, 250, 190)), (1, (255, 170, 50))]),
    # split: second ramp for the half away from the nose, so the firmware will
    # need one iris per side for this one.
    "twotone": dict(seed=89, fiber=.9, limb=.24, gain=1.45, mix=.5,
        ramp=[(0, (190, 190, 60)), (.2, (222, 170, 40)), (.6, (196, 130, 30)), (1, (70, 40, 10))],
        ramp2=[(0, (225, 215, 90)), (.5, (240, 190, 70)), (1, (120, 70, 16))],
        ramp3=[(0, (255, 245, 180)), (1, (250, 225, 150))],
        split=[(0, (130, 190, 70)), (.25, (70, 190, 150)), (.6, (30, 140, 160)), (1, (8, 50, 70))]),
}
# design: (color, lids, pupil q)
DESIGNS = {
    "1_amber": ("amber", False, .12),
    "2_cheshire": ("cheshire", False, .15),
    "3_emerald_grim": ("emerald", True, .10),
    "4_ember_grim": ("ember", True, .10),
    "5_amber_night": ("amber", False, .42),
    "6_twotone": ("twotone", False, .17),
    "7_amber_grim": ("amber", True, .12),
    "8_cheshire_grim": ("cheshire", True, .15),
}
# data/<name>Eye.h: color. All have the grim lids.
FIRMWARE = {"cheshire": "cheshire", "amber": "amber"}

# --- Helpers ----------------------------------------------------------------

def lin(c):
    return (np.asarray(c, float) / 255) ** 2.2

def smooth(a, b, v):
    t = np.clip((v - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)

def mix(a, b, k):
    return a * (1 - k) + b * k

def ramp(t, stops):
    pos, col = [s[0] for s in stops], np.array([lin(s[1]) for s in stops])
    return np.stack([np.interp(t, pos, col[:, k]) for k in range(3)], -1)

def noise(u, v, seed, period):
    """Smooth value noise, -1..1. Periodic in u."""
    grid = np.random.default_rng(seed).random((256, period)) * 2 - 1
    return map_coordinates(grid, [v % 256, u % period], order=3, mode="grid-wrap")

def fbm(u, v, seed, octaves, period):
    total = norm = 0
    for i in range(octaves):
        a = .55 ** i
        total = total + a * noise(u * 2**i, v * 2**i + 17 * i, seed + i, period * 2**i)
        norm += a
    return total / norm

def tone(c):  # filmic tone curve, linear -> linear
    c = np.clip(c, 0, None) * .85
    return np.clip(c * (2.51 * c + .03) / (c * (2.43 * c + .59) + .14), 0, 1)

def to_srgb8(c):
    return (np.clip(c, 0, 1) ** (1 / 2.2) * 255 + .5).astype("uint8")

# --- Iris geometry ----------------------------------------------------------
# The pupil family: q = 0 is a thin slit, q = 1 the circular iris rim. Every point
# of the iris is given by q and an angle; both directions are cheap to compute.

def pupil_shape(q):  # half height, half width
    return .60 + .40 * q, .03 + .97 * q

def half_width(y, q):  # of the pupil shape at height y: two arcs, pointed tips
    h, w = pupil_shape(q)
    r = (h * h + w * w) / (2 * w)
    return np.sqrt(np.clip(r * r - y * y, 0, None)) - (r - w)

def to_xy(q, ang):  # ang: 0..1, starting at the top, clockwise
    y = -pupil_shape(q)[0] * np.cos(2 * np.pi * ang)
    return np.where(ang < .5, 1, -1) * np.clip(half_width(y, q), 0, None), y

def from_xy(x, y):
    lo, hi = np.zeros_like(x), np.ones_like(x)
    for _ in range(24):
        q = (lo + hi) / 2
        inside = (abs(y) <= pupil_shape(q)[0]) & (abs(x) <= half_width(y, q))
        lo, hi = np.where(inside, lo, q), np.where(inside, q, hi)
    q = (lo + hi) / 2
    a = np.arccos(np.clip(-y / pupil_shape(q)[0], -1, 1)) / (2 * np.pi)
    return q, np.where(x >= 0, a, 1 - a) % 1

# --- Iris texture -----------------------------------------------------------

def iris_texture(style, size):
    """Linear RGB. Rows: rim (0) to pupil edge (last), columns: angle."""
    w, h = size
    ang, t = np.meshgrid((np.arange(w) + .5) / w, 1 - np.arange(h) / (h - 1))  # t: 0 pupil, 1 rim
    x, y = to_xy(Q_REF + (1 - Q_REF) * t, ang)
    r = np.hypot(x, y)
    s, fiber = style["seed"], style["fiber"]
    warp = .35 * fbm(ang * 12, t * 2.2, s + 50, 3, 12)
    fine = fbm(ang * 150 + warp * 3, t * 2.6, s, 4, 150)
    mid = fbm(ang * 52 + warp * 2, t * 2.4 + 5, s + 10, 4, 52)
    patch = fbm(x * 5 + 40, y * 5 + 40, s + 20, 5, 64)
    grain = fbm(x * 13 + 40, y * 13 + 40, s + 30, 4, 128)
    strand = np.clip(1 - abs(fbm(ang * 70 + warp * 3, t * 1.5, s + 40, 3, 70)) * 3.2, 0, 1) ** 3
    velvet = 1 - fiber

    col = ramp(np.clip(t + .16 * mid * fiber + .13 * patch, 0, 1), style["ramp"])
    col = mix(col, ramp(t, style["ramp2"]), smooth(-.15, .55, patch + .35 * mid)[..., None] * style["mix"])
    if "split" in style:
        col = mix(col, ramp(t, style["split"]), smooth(-.35, .35, x + .35 * patch)[..., None])
    val = 1 + .95 * (fiber * (.75 * fine + .95 * mid) + velvet * (.55 * patch + .6 * grain))
    col *= (np.clip(val, .12, 2.6) ** 1.25)[..., None]
    col = mix(col, ramp(t, style["ramp3"]),
              (strand * fiber * .38 * smooth(.02, .2, t) * smooth(1, .55, t))[..., None])
    crypts = smooth(.42, .75, fbm(ang * 40, t * 4 + 9, s + 60, 3, 40))
    vessels = smooth(.055, 0, abs(fbm(x * 4 + 20, y * 4 + 20, s + 70, 4, 64))) * smooth(.45, .85, t)
    col *= ((1 - .55 * fiber * crypts) * (1 - .30 * velvet * vessels))[..., None]

    # Relief, lit from the upper left. Slopes are taken in the texture and turned
    # into x/y with the inverse Jacobian.
    height = fiber * (.5 * fine + .8 * mid) + .22 * fiber * strand + velvet * (.6 * patch + .5 * grain)
    height = gaussian_filter(height * smooth(0, .06, t), (h / 420, w / 2500), mode=("nearest", "wrap"))
    grad = lambda f: (np.gradient(f, axis=0), (np.roll(f, -1, 1) - np.roll(f, 1, 1)) / 2)
    (ht, ha), (xt, xa), (yt, ya) = grad(height), grad(x), grad(y)
    det = xt * ya - xa * yt
    det = np.where(abs(det) < 1e-7, 1e-7 * np.where(det < 0, -1, 1), det)
    # The strands crowd together at the tips of the pupil; without this the relief
    # would turn black there.
    depth = .017 * np.clip(np.hypot(xa, ya) * w / (2 * np.pi) / .7, 0, 1) ** 1.5
    nx = np.clip(-(ht * ya - ha * yt) / det * depth, -2, 2)
    ny = np.clip(-(ha * xt - ht * xa) / det * depth, -2, 2)
    light = np.array([-.5, -.62, .62]) / np.linalg.norm([-.5, -.62, .62])
    diffuse = np.clip((nx * light[0] + ny * light[1] + light[2]) / np.sqrt(1 + nx * nx + ny * ny), 0, 3) / light[2]
    # The cornea focuses light on the far side of the iris.
    focus = .27 + np.exp(-(((x - .36) / .62) ** 2 + ((y - .46) / .50) ** 2)) \
        + .25 * np.exp(-((x / .8) ** 2 + (y / .8) ** 2))
    col *= (diffuse * focus * 1.25)[..., None]
    col *= (.15 + .85 * smooth(0, .07, t))[..., None]                        # edge of the pupil
    limb = smooth(1 - style["limb"], 1, r + .03 * mid * smooth(.5, 1, r))    # dark ring at the rim
    col *= (1 - .97 * limb)[..., None]
    return tone(col * style["gain"] * .80)

def resize_iris(tex, size):
    """Area-averaged; the angle wraps around."""
    pad = tex.shape[1] // 16
    k = size[0] / tex.shape[1]
    wide = np.concatenate([tex[:, -pad:], tex, tex[:, :pad]], 1)
    out = [np.array(Image.fromarray(wide[..., c].astype("float32")).resize(
        (round(wide.shape[1] * k), size[1]), Image.BOX)) for c in range(3)]
    return np.stack(out, -1)[:, round(pad * k):][:, :size[0]]

# --- Lids -------------------------------------------------------------------
# Each lid is a family of curves; a pixel stores the step (0..254) at which the
# lid reaches it. At rest the firmware keeps the upper lid just above the pupil
# (about step 90) and the lower lid at 254 minus that.

def lid_steps(x, y):
    # Upper lid: y = open + s * (shut - open) + 4 s (1 - s) * slant, solved for s.
    # The slant is strongest halfway, near the rest position: that is the grim look.
    upper_open, upper_shut = -1.00 - .20 * x + .30 * x * x, .46 - .10 * x
    slant = -.23 * x
    b = upper_shut - upper_open + 4 * slant
    s = 2 * (y - upper_open) / (b + np.sqrt(np.clip(b * b - 16 * slant * (y - upper_open), 0, None)))
    lower_open, lower_shut = 1.10 - .10 * x - .40 * x * x, .44 - .10 * x - .25 * x * x
    t = (lower_open - y) / (lower_open - lower_shut)
    return np.clip(s * 254, 0, 254), np.clip(t * 254, 0, 254)

def disc_grid(res, half=1.0):
    c = ((np.arange(res) + .5) / res * 2 - 1) * half
    return np.meshgrid(c, c)

def render_eye(tex, res, lids, q_pupil):
    """The finished eye, drawn like the firmware does but smooth."""
    ss = 2
    x, y = disc_grid(res * ss)
    q, ang = from_xy(x / IRIS_R, y / IRIS_R)
    t = (q - q_pupil) / (1 - q_pupil)
    h, w = tex.shape[:2]
    wrap = np.concatenate([tex[:, -4:], tex, tex[:, :4]], 1)
    at = [np.clip(1 - t, 0, 1) * (h - 1), ang * w - .5 + 4]
    col = np.stack([map_coordinates(wrap[..., c], at, order=1) for c in range(3)], -1)
    col *= ((t > 0) & (np.hypot(x, y) < 1))[..., None]
    if lids:
        upper, lower = lid_steps(x, y)
        rest = lid_steps(np.zeros(1), np.full(1, -IRIS_R / 2))[0][0]
        k = np.clip((upper - rest) / LID_SHADE, 0, 1) * np.clip((lower - (254 - rest)) / (LID_SHADE / 4), 0, 1)
        col *= (k ** 2.2)[..., None]
    return col.reshape(res, ss, res, ss, 3).mean((1, 3))

# --- Firmware tables --------------------------------------------------------

def c_array(ctype, name, values):
    v = values.ravel().tolist()
    fmt = "0x%04X" if ctype == "uint16_t" else "0x%02X"
    lines = (", ".join(fmt % n for n in v[i:i + 12]) for i in range(0, len(v), 12))
    return f"const {ctype} {name}[{len(v)}] PROGMEM = {{\n  " + ",\n  ".join(lines) + "\n};\n\n"

def firmware_header(tex):
    res, (iw, ih) = FW_RES, FW_IRIS
    travel = round(TRAVEL * res / 2)
    iris_res = 2 * round(IRIS_R * res / 2)
    x, y = disc_grid(iris_res)
    q, ang = from_xy(x, y)
    depth = np.where(np.hypot(x, y) < 1, np.round((1 - q) * 127), 127).astype(int)
    # Depth 127 outside of the iris is never inside the iris texture: black.
    polar = (np.floor(ang * 512).astype(int) % 512) * 128 + depth
    upper, lower = lid_steps(*disc_grid(res))

    small = np.clip(resize_iris(tex, (iw, ih)), 0, 1) ** (1 / 2.2)
    dither = np.random.default_rng(5).random(small.shape[:2])
    rgb = [np.minimum(np.floor(small[..., c] * m + dither), m).astype(int) for c, m in enumerate((31, 63, 31))]
    # The pupil edge sits at depth 128 * ih / iScale.
    scale = [round(128 * ih / (127 * (1 - p))) for p in PUPIL]
    defines = [("IRIS_MIN", scale[0]), ("IRIS_MAX", scale[1]), ("LID_SHADE", LID_SHADE),
               ("SCREEN_WIDTH", res), ("SCREEN_HEIGHT", res),
               ("SCLERA_WIDTH", res + 2 * travel), ("SCLERA_HEIGHT", res + 2 * travel),
               ("IRIS_MAP_WIDTH", iw), ("IRIS_MAP_HEIGHT", ih),
               ("IRIS_WIDTH", iris_res), ("IRIS_HEIGHT", iris_res)]
    return ("// Generated by tools/render_eyes.py - do not edit.\n"
            "// No sclera table: pupil and surroundings of the iris are black.\n"
            + "".join(f"#define {k} {v}\n" for k, v in defines) + "\n"
            + c_array("uint16_t", "iris", (rgb[0] << 11) | (rgb[1] << 5) | rgb[2])
            + c_array("uint8_t", "upper", np.round(upper).astype(int))
            + c_array("uint8_t", "lower", np.round(lower).astype(int))
            + c_array("uint16_t", "polar", polar))

def main():
    fw_only = "--fw" in sys.argv
    out = ROOT / "assets" / "eyes"
    out.mkdir(parents=True, exist_ok=True)
    needed = set(FIRMWARE.values()) if fw_only else set(COLORS)
    tex = {n: iris_texture(COLORS[n], MASTER_IRIS) for n in COLORS if n in needed}
    for name, color in FIRMWARE.items():
        (ROOT / "data" / f"{name}Eye.h").write_text(firmware_header(tex[color]))
        print(f"wrote data/{name}Eye.h")
    if fw_only:
        return
    for name, t in tex.items():
        Image.fromarray(to_srgb8(t)).save(out / f"iris_{name}.png", optimize=True)
    for name, (color, lids, q) in DESIGNS.items():
        Image.fromarray(to_srgb8(render_eye(tex[color], MASTER_RES, lids, q))).save(out / f"eye_{name}.png", optimize=True)
    print(f"wrote {len(tex)} iris masters and {len(DESIGNS)} eyes to {out.relative_to(ROOT)}/")

if __name__ == "__main__":
    main()
