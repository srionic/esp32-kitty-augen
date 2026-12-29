# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "pillow", "scipy"]
# ///
"""Turns the Grinsekatze logo into the pictures of the vinyl and sticker designs (fx_eyes.cpp).

    uv run tools/make_logo.py      reads assets/logo/grinsekatze.jpg, writes data/logo.h

Every texel is material * 32 + how black it is (0 .. 31). In the logo a black line
separates all areas, so that is all it takes for smooth edges. The first row is the
bottom of the picture.

  logo_label     label of the record: twice the source resolution, the nose in the middle
  logo_sticker   fills the display; eyes without pupils, because those move
"""
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

ROOT = Path(__file__).resolve().parent.parent
LABEL_SIZE = 232
LABEL_CENTER = (373, 343)   # logo pixel in the middle of the label: the nose
LABEL_SCALE = 0.283         # texels per logo pixel; the ear tips almost touch the edge
STICKER_SIZE = 240          # FX_SIZE
STICKER_RADIUS = 116.5      # texels, circle around the head; the glass has 120
# Eyes in logo pixels: pupil (ellipse), then the glint next to it. The right eye is
# mirrored at AXIS.
AXIS = 373
PUPIL, PUPIL_SIZE = (227, 283), (20, 38)
GLINT, GLINT_R, RING_R = (264, 260), 11, 18
FOIL, FUR, EAR, EYE, GRIN = range(5)  # LogoMaterial in fx_eyes.cpp
COLORS = {FUR: (180, 82, 255), EAR: (255, 82, 240), EYE: (240, 230, 75), GRIN: (255, 255, 255)}

img = np.asarray(Image.open(ROOT / "assets/logo/grinsekatze.jpg").convert("RGB")).astype(float)
names = list(COLORS)
dist = np.stack([np.linalg.norm(img - COLORS[m], axis=2) for m in names])
# Black share of a pixel: how far its brightest channel falls short of the area color.
dark = 1 - np.clip(img.max(axis=2) / 240, 0, 1)
mat = np.array(names)[dist.argmin(axis=0)]
solid = dark < 0.35

# White is the background, the mouth and the glints in the eyes. The rest are thin
# leftovers along the lines.
label, n = ndimage.label((mat == GRIN) & solid)
size = ndimage.sum_labels(np.ones_like(label), label, range(n + 1))
for i in range(1, n + 1):
    where = label == i
    if where[0, 0]:
        mat[where] = FOIL
    elif size[i] < 150:
        solid[where] = False
# The same for the other colors: areas have a certain size, everything else is line.
for m in (FUR, EAR, EYE):
    label, n = ndimage.label(ndimage.binary_opening((mat == m) & solid, iterations=2))
    size = ndimage.sum_labels(np.ones_like(label), label, range(n + 1))
    keep = np.isin(label, [i for i in range(1, n + 1) if size[i] > 1500])
    solid &= (mat != m) | ndimage.binary_dilation(keep, iterations=3)

# Lines take the material of the nearest area.
near = ndimage.distance_transform_edt(~solid, return_distances=False, return_indices=True)
mat = mat[tuple(near)]
black = np.where(solid, dark, 1.0)
black = np.where((mat == GRIN) & (dark < 0.9), np.clip(dark * 4, 0, 1), black)  # thin tooth lines



def bake(mat, black, size, center, scale):
    """Averages the logo down to size x size texels."""
    out = np.zeros((size, size), np.uint8)
    h, w = mat.shape
    sub = (np.arange(6) + 0.5) / 6 - 0.5
    for v in range(size):
        for u in range(size):
            x = np.rint(center[0] + (u + 0.5 - size / 2 + sub) / scale).astype(int)
            y = np.rint(center[1] - (v + 0.5 - size / 2 + sub) / scale).astype(int)
            gx, gy = np.meshgrid(x, y)
            ok = (gx >= 0) & (gx < w) & (gy >= 0) & (gy < h)
            m = np.where(ok, mat[gy.clip(0, h - 1), gx.clip(0, w - 1)], FOIL)
            b = np.where(ok, black[gy.clip(0, h - 1), gx.clip(0, w - 1)], 0.0)
            lit = np.bincount(m.ravel(), weights=(1.02 - b).ravel(), minlength=5)
            k = min(1.0, b.mean() * (2.2 if lit.argmax() == GRIN else 1.15))
            out[v, u] = lit.argmax() * 32 + round(k * 31)
    return out


def table(name, size, a):
    rows = "\n".join("  {" + ",".join(map(str, r)) + "}," for r in a)
    return f"const uint8_t {name}[{size}][{size}] PROGMEM = {{\n{rows}\n}};\n"


label_map = bake(mat, black, LABEL_SIZE, LABEL_CENTER, LABEL_SCALE)

# Smallest circle around the head.
head = (mat != FOIL) | (black > 0.5)
ys, xs = np.nonzero(head ^ ndimage.binary_erosion(head))
cx, cy = xs.mean(), ys.mean()
for step in np.geomspace(0.2, 1e-4, 4000):
    i = np.hypot(xs - cx, ys - cy).argmax()
    cx, cy = cx + (xs[i] - cx) * step, cy + (ys[i] - cy) * step
scale = STICKER_RADIUS / np.hypot(xs - cx, ys - cy).max()

# Fill the eyes: pupil and glint sit between and beside the yellow parts.
yy, xx = np.mgrid[: mat.shape[0], : mat.shape[1]]
glints = np.zeros(mat.shape, bool)
for x in (GLINT[0], 2 * AXIS - GLINT[0]):
    glints |= np.hypot(xx - x, yy - GLINT[1]) < RING_R - 5
disk = np.hypot(*np.mgrid[-32:33, -32:33]) <= 32
eyes = ndimage.binary_closing(((mat == EYE) & solid) | glints, structure=disk)
# The pupil hides the lower edge: continue it straight from one side to the other.
for x in (PUPIL[0], 2 * AXIS - PUPIL[0]):
    reach = PUPIL_SIZE[0] + 8
    left, right = (np.nonzero(eyes[:, c])[0].max() for c in (x - reach, x + reach))
    for c in range(x - reach, x + reach + 1):
        top = np.nonzero(eyes[:, c])[0].min()
        eyes[top : round(np.interp(c, (x - reach, x + reach), (left, right))) + 1, c] = True
mat, black = np.where(eyes, EYE, np.where(mat == EYE, FUR, mat)), np.where(eyes, 0.0, black)
near = ndimage.distance_transform_edt(black > 0.5, return_distances=False, return_indices=True)
mat = np.where(black > 0.5, mat[tuple(near)], mat)
black = np.where(glints & ~eyes, 1.0, black)
sticker = bake(mat, black, STICKER_SIZE, (cx, cy), scale)


def texel(p):  # logo pixel -> column, row from the top
    return (p[0] - cx) * scale + STICKER_SIZE / 2, (p[1] - cy) * scale + STICKER_SIZE / 2


px, py = texel(PUPIL)
gx, gy = texel(GLINT)
mirror = 2 * texel((AXIS, 0))[0]
(ROOT / "data/logo.h").write_text(
    "#pragma once\n// Generated by tools/make_logo.py - do not edit.\n#include <Arduino.h>\n\n"
    f"#define LOGO_SIZE {LABEL_SIZE}\n#define LOGO_STICKER_SIZE {STICKER_SIZE}\n\n"
    "// Left eye of the sticker in pixels from the top left; the right one is mirrored:\n"
    f"// x -> LOGO_MIRROR - x.\n#define LOGO_MIRROR {mirror:.2f}f\n"
    f"#define LOGO_PUPIL_X {px:.2f}f\n#define LOGO_PUPIL_Y {py:.2f}f\n"
    f"#define LOGO_PUPIL_W {PUPIL_SIZE[0] * scale:.2f}f\n#define LOGO_PUPIL_H {PUPIL_SIZE[1] * scale:.2f}f\n"
    f"#define LOGO_GLINT_X {gx:.2f}f\n#define LOGO_GLINT_Y {gy:.2f}f\n"
    f"#define LOGO_GLINT_R {GLINT_R * scale:.2f}f\n#define LOGO_RING_R {RING_R * scale:.2f}f\n\n"
    + table("logo_label", LABEL_SIZE, label_map) + "\n"
    + table("logo_sticker", STICKER_SIZE, sticker))
print(f"data/logo.h: scale {scale:.3f}, center {cx:.0f},{cy:.0f}")
