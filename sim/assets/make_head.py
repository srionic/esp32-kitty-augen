#!/usr/bin/env python3
"""Builds the cat head data for the simulator from one photo of the head.

    python3 sim/assets/make_head.py PHOTO.jpg      (needs ffmpeg)

Writes, both in the same rectified, frontal coordinates:
  sim/head_geometry.h        traced outlines for the drawn head
  sim/assets/head_photo.bmp  the photo, rectified and with its lighting removed

The outlines below were traced by hand in the 1024x768 photo. With a new photo
they have to be traced again and the camera angles fitted again.
"""
import math
import pathlib
import struct
import subprocess
import sys

W, H = 1024, 768

# Camera angles that make the head symmetric and both displays equal circles.
# Focal length assumes a 26 mm equivalent phone lens.
FOCAL, YAW, PITCH, ROLL = 769.0, 0.18629, 0.19252, -0.00636

# Outlines, clockwise, in photo pixels. "c" marks a corner; the rest is smoothed.
c = "c"
OUTLINES = {
    "head": [(33.3,99.3,c),(66.7,96),(100,100.7),(133,111.7),(166.7,126.7),(200,145),(226.7,167.3),(249.3,193.3),(250.7,196,c),
        (266.7,188.3),(300,176.7),(350,164),(400,158),(450,157),(480,160),(505,162.5),(543,170),(580,179.3),(620,192.7),(661.7,215,c),
        (670,204),(686.7,186),(713.3,166),(746.7,150),(780,143.3),(823.3,146,c),(825.7,147.3,c),(828.7,170),(828.3,200),(823.3,230),
        (813.3,260),(796.7,290),(776,316,c),(793.3,326.7),(813.3,341.7),(830,360),(840,383.3),(843.3,413),(839.3,450),(826.7,493.3),
        (810,530),(781.7,570),(746.7,608.3),(713.3,633.3),(680,655),(646.7,675),(613.3,692.7),(580,705),(546.7,715),(513.3,721.7),
        (480,726),(450,730),(416.7,731),(383.3,728.3),(350,720.7),(300,701.7),(250,676),(200,645),(150,608.3),(123.3,581.7),
        (96.7,551.7),(66.7,513.3),(46.7,480),(33.3,450),(26.7,420),(25,403.3),(28.3,380),(40,355),(60,335),(86.7,318.3),
        (101.7,301.7,c),(76.7,273.3),(56.7,243.3),(43.3,216.7),(33.3,183.3),(27.7,160),(27.7,133.3),(30,110)],
    "ear_l": [(61.7,128.3),(68.3,123.3),(83.3,123.3),(100,129.3),(120,136.7),(143.3,146),(163.3,157.7),(183.3,173.3),(203.3,188.3),
        (213.3,199.3),(221.3,210.7,c),(200,220.7),(176.7,235),(150,253.3),(133.3,268.3),(125,275,c),(113.3,267.3),(100,253.3),
        (88.3,233.3),(76.7,211.7),(66.7,186.7),(60,163.3),(57.7,140)],
    "ear_r": [(810,157.3,c),(809.3,186.7),(805,216.7),(798.3,240),(786.7,263.3),(773.3,281.7),(760,296,c),(746.7,278.3),(730,260),
        (710,245),(684,232.3,c),(696.7,211.7),(713.3,191.7),(730,178.3),(753.3,166.7),(780,161)],
    "gold_l": [(189.3,297.3,c),(200,281.7),(216.7,266.7),(233.3,256.7),(250,250.7),(266,248.5),(284,249.5),(303,257),(323.3,266.7),
        (346.7,281.7),(370,301.7),(386.7,320),(397.3,333.3),(396,337.3),(381.7,342,c),(360,330.7),(338.3,318.3),(320,311.7),
        (304.4,307.8),(278,305),(251.6,304.7),(233.3,307.3),(208.3,310),(196.7,305)],
    "gold_r": [(542.3,330.7,c),(563.3,310),(580,297.3),(603.3,285.3),(628,272.5),(650,270.7),(670,273.3),(683.3,279.3),(696.7,293.3),
        (706.7,305),(711.7,314),(707.7,323.3,c),(690,318.3),(661.7,314.3),(638,317),(616.7,321),(593.3,327.7),(573.3,335),
        (557.3,341),(550,339.3)],
    "nose": [(429,356.7),(443.3,350.7),(466.7,347.3),(493.3,346),(510,349.3),(524.3,359.3),(525,370),(516.7,386.7),(503.3,406.7),
        (490,416.7),(478,423.5),(470,422.7),(456.7,413.3),(446.7,400),(436.7,385),(429.3,371.7)],
    "mouth": [(105,359,c),(121.7,359,c),(138,370),(151.7,398),(168,420),(198,434),(230,446),(256.7,454),(300,457),(346.7,459),(373,461),
        (403,457),(423,445),(450,432),(471.7,426.7),(480,427),(500,436.7),(530,443),(573,451.7),(626.7,457),(686.7,464),(726.7,457),
        (746.7,443),(763,420),(776.7,390),(790,376.7,c),(808,391,c),(813,425),(813,460),(803,482),(791.7,506),(770,533),(746.7,555),
        (726.7,578),(703,603),(680,625),(645,650),(580,676.7),(516.7,693),(480,698),(455,701.7),(386.7,700),(350,686),(293,651),
        (250,625),(203,597),(173,574),(141.7,548),(111.7,512),(98,488),(83,466),(83,430),(86,386.7)],
}
DISCS = {"L": (278.5, 282.1, 34.8, 33.0), "R": (633.5, 297.1, 29.3, 30.0)}
SCREWS = [(473, 482), (473, 657)]


def rot(yaw, pitch, roll):
    cy, sy, cp, sp, cr, sr = (f(a) for a in (yaw, pitch, roll) for f in (math.cos, math.sin))
    y = [[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]]
    p = [[1, 0, 0], [0, cp, -sp], [0, sp, cp]]
    z = [[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]]
    mul = lambda a, b: [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mul(z, mul(p, y))


RM = rot(YAW, PITCH, ROLL)


def project(m, x, y):
    v = (x / FOCAL, y / FOCAL, 1)
    a = [sum(m[i][k] * v[k] for k in range(3)) for i in range(3)]
    return FOCAL * a[0] / a[2], FOCAL * a[1] / a[2]


def smooth(pts, steps=8):
    """Closed Catmull-Rom curve that keeps marked corners sharp."""
    n, out = len(pts), []
    for i in range(n):
        p0, p1, p2, p3 = pts[i - 1], pts[i], pts[(i + 1) % n], pts[(i + 2) % n]
        if len(p1) == 3: p0 = p1
        if len(p2) == 3: p3 = p2
        for k in range(steps):
            t = k / steps
            out.append(tuple(.5 * (2 * b + (cc - a) * t + (2 * a - 5 * b + 4 * cc - d) * t * t +
                                   (3 * b - a - 3 * cc + d) * t ** 3)
                             for a, b, cc, d in zip(p0[:2], p1[:2], p2[:2], p3[:2])))
    return out


RAW = {k: [project(RM, x - W / 2, y - H / 2) for x, y in smooth(v)] for k, v in OUTLINES.items()}
MARGIN = 6
OX = min(p[0] for p in RAW["head"]) - MARGIN
OY = min(p[1] for p in RAW["head"]) - MARGIN
CW = math.ceil(max(p[0] for p in RAW["head"]) - OX + MARGIN)
CH = math.ceil(max(p[1] for p in RAW["head"]) - OY + MARGIN)


def to_head(x, y):
    X, Y = project(RM, x - W / 2, y - H / 2)
    return X - OX, Y - OY


GEO = {k: [(x - OX, y - OY) for x, y in v] for k, v in RAW.items()}


def disc(d):
    cx, cy, rx, ry = d
    p = [to_head(cx + rx * math.cos(t * math.pi / 18), cy + ry * math.sin(t * math.pi / 18)) for t in range(36)]
    area = abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(p, p[1:] + p[:1]))) / 2
    return sum(q[0] for q in p) / 36, sum(q[1] for q in p) / 36, math.sqrt(area / math.pi)


EYES = {k: disc(d) for k, d in DISCS.items()}
RADIUS = (EYES["L"][2] + EYES["R"][2]) / 2


def coverage(poly, inset=0.0):
    """Anti-aliased polygon mask, CW*CH floats."""
    cov = [0.0] * (CW * CH)
    edges = list(zip(poly, poly[1:] + poly[:1]))
    for y in range(CH):
        for sub in range(4):
            sy = y + (sub + .5) / 4
            xs = sorted(xa + (sy - ya) * (xb - xa) / (yb - ya) for (xa, ya), (xb, yb) in edges if (ya <= sy) != (yb <= sy))
            for a, b in zip(xs[::2], xs[1::2]):
                a, b = max(a + inset, 0), min(b - inset, CW)
                for x in range(int(a), min(int(b) + 1, CW)):
                    cov[y * CW + x] += max(0.0, min(b, x + 1) - max(a, x)) / 4
    return cov


def rectify(raw):
    inv = [[RM[j][i] for j in range(3)] for i in range(3)]
    img = [[0.0] * (CW * CH) for _ in range(3)]
    for y in range(CH):
        for x in range(CW):
            sx, sy = project(inv, x + .5 + OX, y + .5 + OY)
            sx, sy = sx + W / 2 - .5, sy + H / 2 - .5
            sx, sy = min(max(sx, 0), W - 1.001), min(max(sy, 0), H - 1.001)
            ix, iy = int(sx), int(sy)
            fx, fy = sx - ix, sy - iy
            o = (iy * W + ix) * 3
            for ch in range(3):
                a, b = raw[o + ch], raw[o + 3 + ch]
                d, e = raw[o + W * 3 + ch], raw[o + W * 3 + 3 + ch]
                img[ch][y * CW + x] = (a + (b - a) * fx) * (1 - fy) + (d + (e - d) * fx) * fy
    return img


def write_bmp(path, img, alpha):
    out = bytearray()
    for y in reversed(range(CH)):
        for x in range(CW):
            i = y * CW + x
            a = round(255 * min(1, alpha[i]))
            out += bytes([min(255, max(0, round(img[ch][i]))) for ch in range(3)] + [a]) if a else b"\0\0\0\0"
    hdr = struct.pack("<IiiHHIIiiII", 108, CW, CH, 1, 32, 3, len(out), 2835, 2835, 0, 0)
    hdr += struct.pack("<IIII", 0xFF0000, 0xFF00, 0xFF, 0xFF000000) + b"BGRs" + b"\0" * 48
    pathlib.Path(path).write_bytes(b"BM" + struct.pack("<IHHI", 122 + len(out), 0, 0, 122) + hdr + out)


def load(path):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vf", f"scale={W}:{H}", "-f", "rawvideo",
                          "-pix_fmt", "bgr24", "-"], check=True, stdout=subprocess.PIPE).stdout
    assert len(raw) == W * H * 3, "photo must be 4:3"
    return raw


# --- Lighting removal ------------------------------------------------------

def box_blur(v, r):
    """Box blur of a CW*CH list, zero outside."""
    for stride, n, lines, step in ((1, CW, CH, CW), (CW, CH, CW, 1)):
        out = [0.0] * len(v)
        for l in range(lines):
            o = l * step
            s = sum(v[o + i * stride] for i in range(min(r, n)))
            for i in range(n):
                if i + r < n: s += v[o + (i + r) * stride]
                if i - r - 1 >= 0: s -= v[o + (i - r - 1) * stride]
                out[o + i * stride] = s
        v = out
    return v


def flatten(img, mask, target, radius, detail):
    """Evens out slow brightness/color changes within a mask to `target` (BGR).
    `detail` scales the fine structure that is kept (1 = as photographed)."""
    core = [1.0 if m > .98 else 0.0 for m in mask]
    weight = box_blur(box_blur(core, radius), radius)
    for ch in range(3):
        mean = box_blur(box_blur([p * w for p, w in zip(img[ch], core)], radius), radius)
        for i, m in enumerate(mask):
            if m <= 0 or weight[i] <= 0: continue
            ratio = img[ch][i] * weight[i] / max(mean[i], 1e-6)
            ratio = min(max(ratio, 0), 3) ** detail
            img[ch][i] += (target[ch] * ratio - img[ch][i]) * min(1, m)


# Paint colors (sRGB): photo average of the left and right half of the head.
# GOLD is metallic and varies with the light; darkened to match the head indoors.
BLACK, PEACH, GOLD, GLASS, MIRROR = (36, 34, 33), (240, 170, 136), (145, 110, 56), (9, 9, 11), (128, 128, 126)


def neutral_photo(raw):
    img = rectify(raw)
    head = coverage(GEO["head"], .8)
    masks = {k: coverage(p) for k, p in GEO.items() if k != "head"}
    circle = lambda x, y, r: [(x + r * math.cos(t * math.pi / 60), y + r * math.sin(t * math.pi / 60)) for t in range(120)]
    discs = [coverage(circle(x, y, RADIUS + 1)) for x, y, _ in EYES.values()]
    glass = [min(1, a + b) for a, b in zip(*discs)]
    black = [max(0, 1 - g - sum(m[i] for m in masks.values())) if head[i] > 0 else 0 for i, g in enumerate(glass)]
    gray = [.11 * b + .59 * g + .3 * r for b, g, r in zip(*img)]
    for ch in range(3):  # mirrors: drop color, keep only tile edges and texture
        img[ch] = [v + (g - v) * min(1, m) for v, g, m in zip(img[ch], gray, masks["mouth"])]
    bgr = lambda col: col[::-1]
    flatten(img, black, bgr(BLACK), 14, .7)
    for k, col in (("ear_l", PEACH), ("ear_r", PEACH), ("nose", PEACH), ("gold_l", GOLD), ("gold_r", GOLD)):
        flatten(img, [m * (1 - g) for m, g in zip(masks[k], glass)], bgr(col), 14, 1)
    flatten(img, masks["mouth"], bgr(MIRROR), 9, .6)
    flatten(img, glass, bgr(GLASS), 5, .5)
    return img, head


# --- Geometry header -------------------------------------------------------

def write_header(path):
    num = lambda v: f"{v:.1f}f"
    lines = ["// Generated by sim/assets/make_head.py - do not edit.",
             "// Outlines of the real cat head, traced from a photo and rectified. Units are",
             "// pixels of head_photo.bmp.", "#pragma once", "",
             "struct HeadPoint { float x, y; };", "",
             f"static const float kHeadW = {CW}, kHeadH = {CH};",
             f"static const float kGlassRadius = {num(RADIUS)};  // both boards, average",
             "static const HeadPoint kGlassCenter[2] = {  // EYE_SIDE_LEFT, EYE_SIDE_RIGHT"]
    lines += ["    {%s, %s}," % (num(EYES[k][0]), num(EYES[k][1])) for k in "LR"] + ["};"]
    lines += ["static const HeadPoint kScrews[] = {" +
              ", ".join("{%s, %s}" % tuple(map(num, to_head(*s))) for s in SCREWS) + "};"]
    for name, const in (("head", "kHeadOutline"), ("ear_l", "kEarLeft"), ("ear_r", "kEarRight"), ("gold_l", "kGoldLeft"),
                        ("gold_r", "kGoldRight"), ("nose", "kNose"), ("mouth", "kMouth")):
        lines += ["", f"static const HeadPoint {const}[] = {{"]
        pts = ["{%s, %s}" % (num(x), num(y)) for x, y in GEO[name]]
        lines += ["    " + ", ".join(pts[i:i + 5]) + "," for i in range(0, len(pts), 5)] + ["};"]
    pathlib.Path(path).write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    here = pathlib.Path(__file__).resolve().parent
    write_header(here.parent / "head_geometry.h")
    write_bmp(here / "head_photo.bmp", *neutral_photo(load(sys.argv[1])))
    print(f"wrote head_geometry.h and head_photo.bmp ({CW}x{CH})")
