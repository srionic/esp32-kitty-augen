# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pyserial"]
# ///
"""Tests the beat detector, on the desktop and with the microphones of the display.

Without a board:
    uv run tools/mic_test/mic_test.py selftest              synthetic techno, 100-140 BPM
    uv run tools/mic_test/mic_test.py file TRACK...         real tracks
        --speeds 0.8,1,1.1      also play them slower and faster, like a turntable
    uv run tools/mic_test/mic_test.py labels                missing kick, drops, count 1-32
        --conditions clean,cat      on the labelled tracks of this disk

With a board running mic_test.ino on USB:
    uv run tools/mic_test/mic_test.py play [TRACK...]       play here, record there, compare
        --start 60 --seconds 45 --label in-head
    uv run tools/mic_test/mic_test.py record --seconds 60 --bpm 128 --label booth
    uv run tools/mic_test/mic_test.py check recordings/X.wav --bpm 128      again, offline

`play` without tracks uses synthetic ones at 100, 110, 120, 130 and 140 BPM.
Recordings go to tools/mic_test/recordings/ and stay out of git.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from scipy import signal
from scipy.io import wavfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "host"))
import labels  # noqa: E402
import techno  # noqa: E402

RATE = 16000
HOP = 128
BIN = HERE / "build" / "beat_host"
RECORDINGS = HERE / "recordings"
LABELS = RECORDINGS / "raveform_labels.json"
SETTLE_S = 8            # time the detector gets to lock before it is judged
TOLERANCE_S = 0.035     # a beat this far off still looks on time


# --- Detector on the desktop -------------------------------------------------
def build():
    BIN.parent.mkdir(exist_ok=True)
    root = HERE.parent.parent       # the detection is part of the eyes
    sources = [HERE / "host/beat_host.cpp", root / "beat_detector.cpp", root / "song_structure.cpp"]
    needs = sources + [root / "beat_detector.h", root / "song_structure.h", HERE / "packet.h"]
    if not BIN.exists() or BIN.stat().st_mtime < max(p.stat().st_mtime for p in needs):
        subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-o", BIN, *sources],
                       check=True)


def raw16(x):
    return (np.clip(x, -1, 1) * 32767).astype("<i2").tobytes()


def parse(lines):
    """Event lines -> beats (s), kicks (s), status rows (s, locked, bpm, confidence, bands...)."""
    beats, kicks, status = [], [], []
    for text in lines:
        kind, *rest = text.split()
        if kind == "B":
            beats.append(int(rest[0]) / RATE)
        elif kind == "K":
            kicks.append(int(rest[0]) / RATE)
        elif kind == "S":
            status.append([int(rest[0]) / RATE, *map(float, rest[1:8])])
    return np.array(beats), np.array(kicks), np.array(status).reshape(-1, 8)


def detect_lines(x, gain_db=0.0):
    out = subprocess.run([BIN, str(gain_db)], input=raw16(x), capture_output=True, check=True)
    return out.stdout.decode().splitlines()


def detect(x, gain_db=0.0):
    return parse(detect_lines(x, gain_db))


# --- Reference grid ----------------------------------------------------------
def find_grid(x, expected=None):
    """BPM and offset (s) of a track with constant tempo, measured over its whole length.

    Has nothing in common with the detector: it sees everything at once, not just the
    past, and a wrong tempo cannot hide in it over some minutes."""
    band = signal.sosfiltfilt(signal.butter(3, [40, 200], "band", fs=RATE, output="sos"), x)
    env = signal.sosfiltfilt(signal.butter(2, 25, fs=RATE, output="sos"), np.abs(band))[::16]
    env = np.maximum(env, 1e-3 * env.max())
    rise = np.maximum(0, np.diff(np.log(env))) * env[1:]
    rise -= rise.mean()
    size = max(2 ** 21, 2 ** int(np.ceil(np.log2(len(rise)))))
    spectrum, hz = np.abs(np.fft.rfft(rise, size)), np.fft.rfftfreq(size, 1e-3)
    low, high = (expected * 0.98, expected * 1.02) if expected else (92, 152)
    bpms = np.arange(low, high, 0.005)
    score = sum(np.interp(bpms / 60 * h, hz, spectrum) for h in (1, 2, 4))
    rough = bpms[score.argmax()]

    best = (-np.inf, rough, 0.0)
    t = np.arange(len(rise)) * 1e-3
    for bpm in np.arange(rough - 0.03, rough + 0.03, 0.002):
        beat = 60 / bpm
        bins = int(beat * 1000 / 2)
        folded = np.bincount((t % beat / beat * bins).astype(int) % bins, rise, bins)
        folded = np.convolve(np.tile(folded, 3), np.ones(5), "same")[bins:2 * bins]
        if folded.max() > best[0]:
            best = (folded.max(), bpm, folded.argmax() / bins * beat)
    return best[1], best[2]


def delay_of(recording, source):
    """Seconds by which the recording lags behind the source (negative: it starts later)."""
    def outline(x):
        band = signal.sosfiltfilt(signal.butter(2, [60, 3000], "band", fs=RATE, output="sos"), x)
        env = signal.sosfiltfilt(signal.butter(2, 60, fs=RATE, output="sos"), np.abs(band))[::16]
        env = np.log(np.maximum(env, 1e-2 * env.max()))
        return env - env.mean()
    a, b = outline(recording), outline(source)
    match = signal.correlate(a, b)
    lags = signal.correlation_lags(len(a), len(b))
    near = abs(lags) < 10000        # playing starts a second before the recording
    return lags[near][match[near].argmax()] / 1000


def with_kick(x, truth):
    """The true beats on which there is a kick, not just a grid running through a break."""
    band = signal.sosfiltfilt(signal.butter(3, [35, 130], "band", fs=RATE, output="sos"), x)
    env = np.sqrt(np.convolve(band ** 2, np.ones(320) / 320, "same"))
    at = (truth * RATE).astype(int)
    inside = (at > 800) & (at < len(env) - 1600)
    rise = np.zeros(len(at))
    rise[inside] = [env[i:i + 800].max() - env[i - 640:i - 240].mean() for i in at[inside]]
    return truth[rise > 0.35 * np.percentile(rise, 95)]


def judge(beats, kicks, status, truth, bpm):
    """Compares events with the true beats. Breaks without a kick do not count, but false
    kicks in them do."""
    r = {}
    good = (status[:, 1] == 1) & (abs(status[:, 2] - bpm) < 0.01 * bpm)
    r["lock_s"] = status[good, 0][0] if good.any() else np.inf
    late = status[status[:, 0] > SETTLE_S]
    r["locked"] = 100 * np.mean(late[:, 1] == 1)
    right = late[late[:, 1] == 1, 2]
    r["bpm_err"] = np.percentile(abs(right - bpm), 95) if len(right) else np.inf
    truth = truth[(truth > SETTLE_S) & (truth < status[-1, 0] - 0.2)]
    if len(beats) and len(truth):
        off = np.array([beats[np.argmin(abs(beats - t))] - t for t in truth])
        r["on_time"] = 100 * np.mean(abs(off) < TOLERANCE_S)
        near = off[abs(off) < 0.1]
        r["offset_ms"] = 1000 * np.median(near) if len(near) else np.nan
    else:
        r["on_time"], r["offset_ms"] = 0.0, np.nan
    kicks = kicks[kicks > SETTLE_S]
    delay = np.array([next((k - t for k in kicks if -0.03 < k - t < 0.12), np.nan) for t in truth])
    heard = ~np.isnan(delay)
    r["kicks"] = 100 * np.mean(heard) if len(truth) else 0.0
    r["false_kicks"] = 100 * (1 - heard.sum() / len(kicks)) if len(kicks) else 0.0
    r["kick_ms"] = 1000 * np.nanmedian(delay) if heard.any() else np.nan
    r["ok"] = r["lock_s"] < SETTLE_S and r["bpm_err"] < 0.6 and r["on_time"] >= 95
    return r


HEADER = (f"{'':44}{'lock':>6}{'locked':>8}{'BPM err':>9}{'on time':>9}{'offset':>8}"
          f"{'kicks':>7}{'false':>7}{'delay':>7}")


def row(name, r):
    return (f"{name[:43]:44}{r['lock_s']:5.1f}s{r['locked']:7.0f}%{r['bpm_err']:9.2f}"
            f"{r['on_time']:8.0f}%{r['offset_ms']:6.0f}ms{r['kicks']:6.0f}%"
            f"{r['false_kicks']:6.0f}%{r['kick_ms']:5.0f}ms  {'ok' if r['ok'] else 'WEAK'}")


# --- Sound files -------------------------------------------------------------
def load(path, speed=1.0, start=None, seconds=None, rate=RATE):
    cut = [*(["-ss", str(start)] if start else []), *(["-t", str(seconds)] if seconds else [])]
    # Changing the rate moves the pitch as well, like a turntable, and keeps the kick sharp.
    filters = ["-af", f"aresample=48000,asetrate={round(48000 * speed)}"]
    out = subprocess.run(["ffmpeg", "-v", "error", *cut, "-i", str(path), "-ac", "1", *filters,
                          "-ar", str(rate), "-f", "s16le", "-"], capture_output=True, check=True)
    return np.frombuffer(out.stdout, "<i2") / 32768


def tag_bpm(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format_tags", "-of",
                          "default=nw=1", str(path)], capture_output=True, text=True).stdout
    found = re.search(r"bpm\D{0,3}(\d+(?:\.\d+)?)", out, re.I)
    return float(found[1]) if found else None


# --- Commands without a board ------------------------------------------------
def cmd_selftest(args):
    failed = 0
    print(HEADER)
    for style in techno.STYLES:
        for condition in techno.CONDITIONS:
            results = []
            for bpm in (100, 107, 114, 120.5, 126, 133, 140):
                x, _, beats = techno.track(style, bpm, 40)
                results.append(judge(*detect(techno.spoil(x, condition)), beats, bpm))
            worst = {k: (max if k in ("lock_s", "bpm_err", "false_kicks", "kick_ms", "offset_ms")
                         else min)(r[k] for r in results) for k in results[0]}
            print(row(f"{style}, {condition} (worst of 7 tempos)", worst))
            failed += not worst["ok"]
    for kind in techno.NO_MUSIC:
        _, kicks, status = detect(techno.no_music(kind, 60))
        locked = 100 * np.mean(status[:, 1])
        print(f"{'no music: ' + kind:44}locked {locked:.0f}% (should be 0)   {len(kicks)} kicks/min")
        failed += locked > 0

    # Music off: the count has to end and must not start again in the noise. Then a new track.
    for noise in (1e-5, 1e-3):
        x = 0.5 * np.concatenate([techno.track("plain", 130, 40)[0], np.zeros(40 * RATE),
                                  techno.track("plain", 122, 40)[0]])
        x += noise * np.random.default_rng(4).standard_normal(len(x))
        lines = detect_lines(x)
        counts = np.array([int(line.split()[1]) / RATE for line in lines if line[0] == "C"])
        status = parse(lines)[2]
        ended = counts[counts < 80].max() - 40
        again = counts[counts > 80].min() - 80 if (counts > 80).any() else np.inf
        good = ended < 5 and again < SETTLE_S and abs(status[-1, 2] - 122) < 0.6
        print(f"{f'music off, noise {20 * np.log10(noise):.0f} dB':44}count ends after {ended:.1f} s, "
              f"new track after {again:.1f} s  {'ok' if good else 'BROKEN'}")
        failed += not good

    # Sound -> packets as on the board -> Link, with garbage in between.
    x = techno.track("plain", 125, 10)[0]
    stream = subprocess.run([BIN, "packets"], input=raw16(x), capture_output=True, check=True).stdout
    link = Link(None)
    cut = 5000
    link.feed(b"boot text\xa5\x5a" + stream[:cut] + b"\xa5\x5aA\x00\x02noise" + stream[cut:])
    sound = link.sound()
    same = np.array_equal(sound[:, 0], np.frombuffer(raw16(x), "<i2")[:len(sound)])
    whole = len(sound) == len(x) // HOP * HOP
    print(f"{'USB stream':44}{'ok' if same and whole and link.lines else 'BROKEN'}")
    failed += not (same and whole)
    return failed


def cmd_file(args):
    weak = 0
    print(HEADER)
    for path in args.tracks:
        tag = tag_bpm(path)
        for speed in args.speeds:
            x = load(path, speed)
            bpm, offset = find_grid(x, tag * speed if tag else None)
            truth = with_kick(x, np.arange(offset, len(x) / RATE, 60 / bpm))
            for condition in args.conditions:
                r = judge(*detect(techno.spoil(x, condition)), truth, bpm)
                print(row(f"{Path(path).stem[:24]:24} {bpm:6.1f} {condition}", r), flush=True)
                weak += not r["ok"]
    return 0 if args.no_fail else weak


def label_job(job):
    label, conditions = job
    x = load(label["path"])
    beats = labels.beat_times(label, len(x) / RATE)
    levels = labels.kick_levels(x, beats, 60 / label["bpm"], RATE)
    return [labels.compare(label, labels.events(detect_lines(techno.spoil(x, c)), RATE), beats, levels)
            for c in conditions]


def cmd_labels(args):
    found = [t for t in labels.load_labels(LABELS) if os.path.exists(t["path"])]
    if not found:
        sys.exit(f"No labelled tracks, {LABELS} is missing.")
    with ProcessPoolExecutor(6) as pool:
        results = list(pool.map(label_job, [(t, args.conditions) for t in found]))
    print(labels.HEADER)
    for i, condition in enumerate(args.conditions):
        if args.tracks:
            for t, r in zip(found, results):
                print(f"{t['title'][:33]:34}{condition:10}{labels.line([r[i]])}")
        for name, held in (("used for tuning", False), ("held back", True)):
            some = [r[i] for t, r in zip(found, results) if labels.held_back(t) == held]
            print(f"{f'{len(some)} tracks {name}, {condition}':44}{labels.line(some)}")
    return 0


# --- Board -------------------------------------------------------------------
class Link:
    """Takes the USB stream of the board apart, see packet.h."""

    def __init__(self, port):
        self.port, self.data, self.blocks, self.lines = port, bytearray(), {}, []
        self.last = b""

    def length(self):
        return (max(self.blocks) - min(self.blocks)) / RATE if self.blocks else 0

    def feed(self, data):
        self.data += data
        while True:
            at = self.data.find(b"\xa5\x5a")
            if at < 0:
                del self.data[:-1]
                return
            del self.data[:at]
            if len(self.data) < 7:
                return
            kind, length = self.data[2:3], int.from_bytes(self.data[3:5], "little")
            if kind not in (b"A", b"T") or length > 600:
                del self.data[:2]
                continue
            if len(self.data) < length + 7:
                return
            payload = bytes(self.data[5:5 + length])
            if sum(payload) & 0xFFFF != int.from_bytes(self.data[5 + length:7 + length], "little"):
                del self.data[:2]       # not a frame after all: look for the next one
                continue
            del self.data[:length + 7]
            if kind == b"T":
                self.lines.append(payload.decode(errors="replace"))
            else:
                first = int.from_bytes(payload[:4], "little")
                self.blocks[first] = np.frombuffer(payload[4:], "<i2").reshape(-1, 2)

    def sound(self):
        """Stereo recording. Blocks that got lost stay silent, so the time stays right."""
        if not self.blocks:
            return np.zeros((0, 2), np.int16)
        first, last = min(self.blocks), max(self.blocks)
        out = np.zeros((last - first + HOP, 2), np.int16)
        for at, block in self.blocks.items():
            out[at - first:at - first + len(block)] = block
        return out

    @classmethod
    def open(cls, name):
        import serial
        from serial.tools import list_ports
        if not name:
            found = [p.device for p in list_ports.comports() if p.vid == 0x303A]
            if not found:
                sys.exit("No board found. Plug it in and close every serial monitor.")
            name = found[0]
            if len(found) > 1:
                print(f"{len(found)} boards found, using {name} (choose with --port)")
        port = serial.Serial()
        port.port, port.baudrate, port.timeout = name, 115200, 0.05
        port.dtr = port.rts = False         # otherwise opening may restart the board
        port.open()
        link = cls(port)
        end = time.time() + 8
        while not link.blocks:
            if time.time() > end:
                sys.exit(f"{name} does not send sound. Is mic_test.ino on the board? "
                         "Its display shows what is wrong.")
            port.write(b"s")                # start streaming; repeated if it is on already
            wait = time.time() + 0.5
            while time.time() < wait and not link.blocks:
                link.feed(port.read(4096))
        return link

    def record(self, seconds):
        self.port.write(b"r")               # forget the previous track
        self.port.reset_input_buffer()
        self.data.clear()
        # The board still holds blocks from before, seconds old. Let them pass.
        end = time.time() + 0.5
        while time.time() < end:
            self.feed(self.port.read(8192))
        self.blocks, self.lines = {}, []
        end = time.time() + seconds - 0.5
        heard = time.time()
        while time.time() < end:
            data = self.port.read(8192)
            self.feed(data)
            if self.blocks and data:
                heard = time.time()
                boot = re.search(rb"boot, reset reason (\d+)", self.last + data)
                if boot:
                    sys.exit(f"The board restarted after {self.length():.0f} s, "
                             f"reset reason {int(boot[1])} (see setup() in mic_test.ino).")
                self.last = data[-40:]
            if time.time() - heard > 3:
                sys.exit(f"The board stopped sending after {self.length():.0f} s. Cable?")
        return self.sound()

    def close(self):
        self.port.write(b"x")               # stop streaming
        self.port.close()


def report(path, bpm=None, source=None):
    """Everything there is to know about one recording. Returns whether it was good."""
    _, stereo = wavfile.read(path)
    x = stereo / 32768
    first, lines = 0, []
    events = Path(path).with_suffix(".txt")
    if events.exists():
        head, *lines = events.read_text().splitlines()
        first = int(head.split()[1])
    fields = [line.split() for line in lines if line.startswith("S ")]
    gains = [float(f[9]) for f in fields if len(f) > 15]
    print(f"\n== {Path(path).name}   {len(x) / RATE:.0f} s")

    peak, clipped = np.max(np.abs(x), axis=0), np.mean(np.abs(stereo.astype(int)) >= 32700, axis=0)
    rms = np.sqrt(np.mean(x ** 2, axis=0))
    for c, name in enumerate(("mic 1", "mic 2")):
        db = 20 * np.log10(np.maximum((rms[c], peak[c]), 1e-6))
        # A microphone that is itself overloaded flattens the waves below full scale.
        flat = np.mean(np.abs(x[:, c]) > 0.97 * peak[c])
        note = "  CLIPPED: less gain" if clipped[c] > 1e-3 else \
               "  waves cut off below full scale: microphone overloaded?" if flat > 3e-3 else \
               "  SILENT: microphone dead?" if db[0] < -85 else ""
        print(f"   {name}: average {db[0]:6.1f} dBFS, peak {db[1]:6.1f} dBFS, "
              f"clipped {100 * clipped[c]:.2f}%{note}")
    if gains:
        lost = int(fields[-1][12]) - int(fields[0][12])
        slowest = max(int(f[15]) for f in fields) / 1000
        print(f"   gain {min(gains):g} to {max(gains):g} dB, blocks lost on the board: {lost}, "
              f"slowest hop {slowest:.1f} of 8 ms")

    mono = x.mean(axis=1)
    edges = (31, 63, 125, 250, 500, 1000, 2000, 4000, 7900)

    def bands(y):
        hz, power = signal.welch(y, RATE, nperseg=4096)
        return np.array([10 * np.log10(power[(hz >= a) & (hz < b)].sum() + 1e-14)
                         for a, b in zip(edges, edges[1:])])
    level = bands(mono)
    print("   Hz    " + "".join(f"{a:>5}-{b:<5}" for a, b in zip(edges, edges[1:])))
    print("   heard " + "".join(f"{v:8.0f}   " for v in level) + "dB")
    if source is not None:
        path_db = level - bands(source)
        print("   path  " + "".join(f"{v:+8.0f}   " for v in path_db - path_db[4])
              + "dB   speaker + room + head + microphone, 500 Hz = 0")

    # The true beats: from the source if it is known, a bad recording cannot spoil them then.
    reference = mono if source is None else source
    true_bpm, offset = find_grid(reference, bpm)
    truth = with_kick(reference, np.arange(offset, len(reference) / RATE, 60 / true_bpm))
    if source is None:
        print(f"   {true_bpm:.2f} BPM, measured in the recording itself"
              + (f", expected {bpm:g}" if bpm else ""))
    else:
        truth = truth + delay_of(mono, source)
        print(f"   {true_bpm:.2f} BPM, beats taken from the played file")
    print(HEADER)
    ok = False
    if fields:
        beats, kicks, status = parse(lines)
        status[:, 0] -= first / RATE
        live = judge(beats - first / RATE, kicks - first / RATE, status, truth, true_bpm)
        print(row("on the board", live))
        ok = live["ok"]
    for name, y in (("offline, both", mono), ("offline, mic 1", x[:, 0]), ("offline, mic 2", x[:, 1])):
        r = judge(*detect(y, np.median(gains) if gains else 0), truth, true_bpm)
        print(row(name, r))
        ok = ok or (not fields and r["ok"])
    return ok


def save(link, sound, label):
    RECORDINGS.mkdir(exist_ok=True)
    label = re.sub(r"[^\w.-]+", "_", label)
    path = RECORDINGS / f"{time.strftime('%Y%m%d-%H%M%S')}_{label}.wav"
    if not link.blocks:
        sys.exit("The board stopped sending sound.")
    wavfile.write(path, RATE, sound)
    path.with_suffix(".txt").write_text("\n".join([f"first {min(link.blocks)}", *link.lines]) + "\n")
    lost = 1 - len(link.blocks) * HOP / len(sound)
    if lost > 0.001:
        print(f"   {100 * lost:.1f}% of the sound got lost on USB")
    return path


def cmd_record(args):
    link = Link.open(args.port)
    print(f"Recording {args.seconds} s ...")
    path = save(link, link.record(args.seconds), args.label or "record")
    link.close()
    return 0 if report(path, args.bpm) else 1


def report_song(path, label, start, source):
    """Missing kicks, drops and count of a recorded track that has labels."""
    _, stereo = wavfile.read(path)
    head, *lines = Path(path).with_suffix(".txt").read_text().splitlines()
    first = int(head.split()[1]) / RATE
    heard = labels.events(lines, RATE)
    for rows in heard.values():
        rows[:, 0] -= first
    whole = load(label["path"])
    beats = labels.beat_times(label, len(whole) / RATE)
    levels = labels.kick_levels(whole, beats, 60 / label["bpm"], RATE)
    r = labels.compare(label, heard, beats, levels,
                       delay_of(stereo.mean(axis=1) / 32768, source) - start, len(stereo) / RATE)
    print(labels.HEADER)
    print(f"{'on the board':44}{labels.line([r])}")


def cmd_play(args):
    known = {os.path.realpath(t["path"]): t for t in labels.load_labels(LABELS)}
    if args.labelled:
        args.tracks += [t["path"] for t in known.values()
                        if labels.held_back(t) and os.path.exists(t["path"])][:args.labelled]
    if args.tracks:
        jobs = [(Path(t).stem, tag_bpm(t), load(t, start=args.start, seconds=args.seconds, rate=44100))
                for t in args.tracks]
    else:
        jobs = [(f"synthetic {style} {bpm}", bpm, techno.track(style, bpm, args.seconds, 44100)[0])
                for style, bpm in zip(("plain", "rolling", "rumble", "acid", "break"),
                                      (100, 110, 120, 130, 140))]
    link, good = Link.open(args.port), []
    for i, (name, bpm, x) in enumerate(jobs):
        print(f"\nPlaying {name} ({bpm or '?'} BPM), {args.seconds} s ...")
        with tempfile.NamedTemporaryFile(suffix=".wav") as wav:
            wavfile.write(wav.name, 44100, (np.clip(x, -1, 1) * 32767).astype(np.int16))
            player = subprocess.Popen(["afplay", wav.name])
            try:
                time.sleep(1)               # Bluetooth speakers take a moment
                sound = link.record(args.seconds - 1.5)
            finally:
                player.terminate()
                player.wait()
        path = save(link, sound, f"{args.label + '_' if args.label else ''}{name}")
        source = signal.resample_poly(x, 160, 441)
        good.append(report(path, bpm, source))
        label = known.get(os.path.realpath(args.tracks[i])) if args.tracks else None
        if label:
            report_song(path, label, args.start, source)
        time.sleep(1)
    link.close()
    print(f"\n{sum(good)} of {len(good)} good")
    return len(good) - sum(good)


def cmd_check(args):
    return sum(not report(path, args.bpm) for path in args.recordings)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    sub = p.add_subparsers(dest="command", required=True)
    sub.add_parser("selftest")
    c = sub.add_parser("file")
    c.add_argument("tracks", nargs="+")
    c.add_argument("--speeds", type=lambda s: [float(v) for v in s.split(",")], default=[1.0])
    c.add_argument("--conditions", type=lambda s: s.split(","), default=["clean"],
                   help=",".join(techno.CONDITIONS))
    c.add_argument("--no-fail", action="store_true")
    c = sub.add_parser("labels")
    c.add_argument("--conditions", type=lambda s: s.split(","), default=["clean", "cat"],
                   help=",".join((*techno.CONDITIONS, "cat")))
    c.add_argument("--tracks", action="store_true", help="also every single track")
    c = sub.add_parser("play")
    c.add_argument("tracks", nargs="*")
    c.add_argument("--start", type=float, default=60)
    c.add_argument("--seconds", type=float, default=45)
    c.add_argument("--labelled", type=int, default=0, metavar="N",
                   help="add N labelled tracks and compare breaks, drops and count")
    c.add_argument("--label", default="")
    c.add_argument("--port")
    c = sub.add_parser("record")
    c.add_argument("--seconds", type=float, default=60)
    c.add_argument("--bpm", type=float)
    c.add_argument("--label", default="")
    c.add_argument("--port")
    c = sub.add_parser("check")
    c.add_argument("recordings", nargs="+")
    c.add_argument("--bpm", type=float)
    args = p.parse_args()
    build()
    sys.exit(1 if globals()[f"cmd_{args.command}"](args) else 0)


if __name__ == "__main__":
    main()
