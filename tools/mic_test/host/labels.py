"""Compares breaks, drops and the count of song_structure.cpp with labelled tracks.

The labels come from Raveform (https://mir-aidj.github.io/raveform/, CC BY 4.0) for tracks
that are also on this disk: recordings/raveform_labels.json, not in git."""
import hashlib
import json
from pathlib import Path

import numpy as np

EARLY, LATE = 1, 8      # beats around a label in which an event counts


def load_labels(path):
    return json.loads(Path(path).read_text()) if Path(path).exists() else []


def held_back(label):
    """Tracks that the tuning never saw, chosen by the first artist."""
    artist = label["title"].split(" - ")[0].split(",")[0].split(" & ")[0].strip().lower()
    return int(hashlib.md5(artist.encode()).hexdigest(), 16) % 5 < 2


def events(lines, rate):
    """Event lines -> {"X": break times, "D": drop times, "C": rows of time, count, known}."""
    found = {"X": [], "D": [], "C": []}
    for text in lines:
        kind, *rest = text.split() or [""]
        if kind in found:
            found[kind].append([int(rest[0]) / rate, *map(int, rest[1:])])
    return {"X": np.array([e[0] for e in found["X"]]), "D": np.array([e[0] for e in found["D"]]),
            "C": np.array(found["C"]).reshape(-1, 3)}


def compare(label, found, shift=0.0, seconds=np.inf):
    """shift: time of the label's zero in the sound that was heard."""
    beat, parts = 60 / label["bpm"], label["sections"]
    at = np.array([p["start"] for p in parts]) + label["offset"] + shift
    names = [p["name"] for p in parts]
    end = min(at[-1], seconds)
    pairs = [(t, a, b) for t, a, b in zip(at[1:], names, names[1:]) if 0 < t < end - LATE * beat]
    drops = [t for t, a, b in pairs if b == "drop" and a == "breakdown"]
    soft = [t for t, a, b in pairs if b == "drop" and a in ("buildup", "intro", "cooldown")]
    breaks = [t for t, a, b in pairs if b == "breakdown" and a != "breakdown"]
    others = [t for t, a, b in pairs if a == "breakdown" and b != "breakdown"]

    def delays(truth, heard):
        out = []
        for t in truth:
            near = [(h - t) / beat for h in heard if -EARLY * beat <= h - t <= LATE * beat]
            out.append(min(near, key=abs) if near else None)
        return out

    def false(heard, truth):
        return [h for h in heard if h < end and
                not any(-EARLY * beat <= h - t <= LATE * beat for t in truth)]

    count = found["C"]
    part = np.searchsorted(at - beat / 4, count[:, 0], side="right") - 1
    inside = (part >= 0) & (count[:, 0] < end)
    count, part = count[inside], part[inside]
    true = np.round((count[:, 0] - at[part]) / beat).astype(int) % 32 + 1
    steps = count[1:, 1] != count[:-1, 1] % 32 + 1      # the count did not just go on
    return {"drops": delays(drops, found["D"]), "soft": delays(soft, found["D"]),
            "breaks": delays(breaks, found["X"]),
            "false_drops": false(found["D"], drops + soft + others),
            "false_breaks": false(found["X"], breaks),
            "known": count[:, 2] == 1, "right": count[:, 1] == true,
            "jumps": int(steps.sum()),
            "minutes": (end - max(0, at[0])) / 60}


def line(results):
    def share(key):
        values = [v for r in results for v in r[key]]
        hits = [v for v in values if v is not None]
        return f"{len(hits):3}/{len(values):<3}" + (f" +{np.median(hits):.1f}" if hits else "     ")
    known = np.concatenate([r["known"] for r in results])
    right = np.concatenate([r["right"] for r in results])
    return (f"{share('drops'):>13}{sum(len(r['false_drops']) for r in results):7}"
            f"{share('soft'):>15}{share('breaks'):>15}{sum(len(r['false_breaks']) for r in results):7}"
            f"{100 * known.mean():9.0f}%{100 * right[known].mean() if known.any() else 0:8.0f}%"
            f"{sum(r['jumps'] for r in results):8}"
            f"{sum(r['minutes'] for r in results):7.0f}")


HEADER = (f"{'':44}{'drops':>13}{'false':>7}{'without break':>15}{'breaks':>15}{'false':>7}"
          f"{'1 known':>10}{'right':>9}{'jumps':>8}{'min':>7}")
