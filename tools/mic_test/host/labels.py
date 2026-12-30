"""Compares missing kicks, drops and the count of song_structure.cpp with labelled tracks.

The labels come from Raveform (https://mir-aidj.github.io/raveform/, CC BY 4.0) for tracks
that are also on this disk: recordings/raveform_labels.json, not in git."""
import hashlib
import json
from pathlib import Path

import numpy as np
from scipy import signal

EARLY, LATE = 1, 8      # beats around a label in which an event counts
DROP_AFTER = 20         # beats without a kick; its return after fewer is not called a drop
GAP = 6                 # beats; shorter gaps need not be found


def load_labels(path):
    return json.loads(Path(path).read_text()) if Path(path).exists() else []


def held_back(label):
    """Tracks that the tuning never saw, chosen by the first artist."""
    artist = label["title"].split(" - ")[0].split(",")[0].split(" & ")[0].strip().lower()
    return int(hashlib.md5(artist.encode()).hexdigest(), 16) % 5 < 2


def events(lines, rate):
    """Event lines -> rows of X and D: time, beats without a kick; C: time, count, known."""
    found = {"X": [], "D": [], "C": []}
    for text in lines:
        kind, *rest = text.split() or [""]
        if kind in found:
            found[kind].append([int(rest[0]) / rate, *map(int, rest[1:])])
    return {k: np.array(v, float).reshape(-1, 3 if k == "C" else 2) for k, v in found.items()}


def beat_times(label, seconds):
    first, beat = label["sections"][0]["start"] + label["offset"], 60 / label["bpm"]
    return first % beat + np.arange(int(seconds / beat) - 1) * beat


def kick_levels(x, beats, beat, rate):
    """How much of the usual kick is in each beat, 0 to about 1. Like song_structure.cpp by
    strength and shape of the bass, but on the file, on the true beats and knowing all of it."""
    bass = signal.sosfilt(signal.butter(4, [30, 110], "band", fs=rate, output="sos"), x)
    parts = 16
    power = np.r_[0, np.cumsum(bass ** 2)]
    at = ((beats[:, None] - 0.2 * beat + np.arange(parts + 1) * beat / parts) * rate).astype(int)
    course = np.sqrt(np.diff(power[np.clip(at, 0, len(x))], axis=1) / (beat * rate / parts))
    rise = np.maximum(0, np.diff(course, axis=1, prepend=course[:, :1])).sum(axis=1)
    strength = np.sqrt(rise * np.sqrt((course ** 2).mean(axis=1)))
    strength /= np.percentile(strength, 80)
    shape = course - course.mean(axis=1, keepdims=True)
    usual = np.median(shape[strength > 0.85], axis=0)
    share = shape @ usual / (usual @ usual)
    return np.minimum(strength, 1.2) ** 0.7 * np.clip(share, 0.01, 1.2) ** 0.3


def compare(label, found, beats, levels, shift=0.0, seconds=np.inf):
    """beats, levels: all beats of the file and how much kick is in them.
    shift: time of the file's zero in the sound that was heard."""
    beat, parts = 60 / label["bpm"], label["sections"]
    at = np.array([p["start"] for p in parts]) + label["offset"] + shift
    names = [p["name"] for p in parts]
    end = min(at[-1], seconds) - LATE * beat
    drops = [t for t, a, b in zip(at[1:], names, names[1:])
             if 0 < t < end and b == "drop" and a == "breakdown"]
    gone, back, count = found["X"], found["D"], found["C"]

    # Is there a kick? From the file, so a bad recording cannot spoil it.
    there, missing = levels > 0.5, levels < 0.35
    beats = beats + shift
    begin = max(0, at[0]) + 16 * beat           # the usual kick has to be learned first
    inside = (beats > begin) & (beats < end)
    beats, there, missing = beats[inside], there[inside], missing[inside]
    edges = np.flatnonzero(np.diff(np.r_[False, missing, False].astype(int)))
    gaps = [(beats[a], beats[b - 1]) for a, b in zip(edges[::2], edges[1::2]) if b - a >= GAP]
    state = np.zeros(len(beats), bool)          # reported as missing, looked at late in the beat
    for t, _ in gone:
        ends = back[back[:, 0] > t, 0]
        state |= (beats + 0.6 * beat > t) & (beats + 0.6 * beat < (ends[0] if len(ends) else end))
    found_gap = [bool(state[(beats >= a) & (beats <= b)].any()) for a, b in gaps]
    wrong = [t for t, n in gone if begin < t < end and
             there[(beats > t - (n - 0.3) * beat) & (beats < t)].mean() > 0.5]

    long = back[back[:, 1] >= DROP_AFTER]
    delays, false = [], []
    for t in drops:
        near = [(h - t) / beat for h in long[:, 0] if -EARLY * beat <= h - t <= LATE * beat]
        delays.append(min(near, key=abs) if near else None)
    for t, n in long:
        gap = there[(beats > t - n * beat) & (beats < t - beat)]
        if len(gap) and gap.mean() > 0.5:
            false.append(t)

    part = np.searchsorted(at - beat / 4, count[:, 0], side="right") - 1
    inside = (part >= 0) & (count[:, 0] < end)
    count, part = count[inside], part[inside]
    true = np.round((count[:, 0] - at[part]) / beat).astype(int) % 32 + 1
    steps = count[1:, 1] != count[:-1, 1] % 32 + 1      # the count did not just go on
    return {"gaps": found_gap, "wrong": wrong, "drops": delays, "false_drops": false,
            "known": count[:, 2] == 1, "right": count[:, 1] == true, "jumps": int(steps.sum()),
            "minutes": (end - max(0, at[0])) / 60}


def line(results):
    gaps = [v for r in results for v in r["gaps"]]
    drops = [v for r in results for v in r["drops"]]
    hits = [v for v in drops if v is not None]
    known = np.concatenate([r["known"] for r in results])
    right = np.concatenate([r["right"] for r in results])
    share = 100 * known.mean() if len(known) else 0
    return (f"{sum(gaps):5}/{len(gaps):<4}{sum(len(r['wrong']) for r in results):6}"
            f"{len(hits):7}/{len(drops):<3}" + (f"{np.median(hits):+5.1f}" if hits else "     ") +
            f"{sum(len(r['false_drops']) for r in results):7}"
            f"{share:9.0f}%{100 * right[known].mean() if known.any() else 0:7.0f}%"
            f"{sum(r['jumps'] for r in results):7}{sum(r['minutes'] for r in results):6.0f}")


HEADER = (f"{'':44}{'no kick':>10}{'false':>6}{'drops':>11}{'late':>5}{'false':>7}{'1 known':>10}"
          f"{'right':>8}{'jumps':>7}{'min':>6}")
