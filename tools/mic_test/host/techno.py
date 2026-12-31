"""Synthetic techno with exactly known beats, and the ways a microphone can spoil it."""
import numpy as np
from scipy import signal

STYLES = ("plain", "rolling", "rumble", "acid", "break")
CONDITIONS = ("clean", "overload", "nosub", "club", "quiet")


def _add(out, at, sound, gain=1.0):
    i = int(round(at))
    if i >= len(out):
        return
    n = min(len(sound), len(out) - i)
    out[i:i + n] += gain * sound[:n]


def _kick(rate, tail=0.09):
    t = np.arange(int(0.4 * rate)) / rate
    hz = 48 + 170 * np.exp(-t / 0.022)
    body = np.sin(2 * np.pi * np.cumsum(hz) / rate) * np.exp(-t / tail)
    return np.tanh(2.2 * body) + 0.25 * np.exp(-t / 0.002) * np.sin(2 * np.pi * 2500 * t)


def _hat(rate, rng, length):
    t = np.arange(int(length * 5 * rate)) / rate
    noise = rng.standard_normal(len(t))
    return signal.sosfilt(signal.butter(4, 6000 / (rate / 2), "high", output="sos"),
                          noise) * np.exp(-t / length)


def _clap(rate, rng):
    t = np.arange(int(0.25 * rate)) / rate
    noise = signal.sosfilt(signal.butter(2, [900 / (rate / 2), 3500 / (rate / 2)], "band",
                                         output="sos"), rng.standard_normal(len(t)))
    return noise * np.exp(-t / 0.06)


def _bass(rate, hz, length):
    t = np.arange(int(length * rate)) / rate
    saw = signal.sawtooth(2 * np.pi * hz * t)
    saw = signal.sosfilt(signal.butter(2, 350 / (rate / 2), output="sos"), saw)
    return saw * np.minimum(1, t / 0.004) * np.minimum(1, (length - t) / 0.01)


def _acid(rate, hz, length, cutoff):
    t = np.arange(int(length * rate)) / rate
    b, a = signal.iirpeak(cutoff / (rate / 2), 6)
    saw = signal.sawtooth(2 * np.pi * hz * t)
    low = signal.sosfilt(signal.butter(2, cutoff / (rate / 2), output="sos"), saw)
    return (low + 2.5 * signal.lfilter(b, a, saw)) * np.exp(-t / (length * 0.6))


def track(style, bpm, seconds, rate=16000, seed=1):
    """Returns (samples -1..1, times of all beats, times of all kicks)."""
    rng = np.random.default_rng(seed)
    n = int(seconds * rate)
    beat = 60 / bpm
    kicks, drums, rest = np.zeros(n), np.zeros(n), np.zeros(n)
    beats = np.arange(0.5, seconds - 0.1, beat)     # half a second of silence first
    kick, clap = _kick(rate), _clap(rate, rng)
    closed, opened = _hat(rate, rng, 0.02), _hat(rate, rng, 0.07)
    pause = (seconds * 0.45, seconds * 0.45 + 16 * beat)    # break: four bars, no kick
    kick_times = []

    for i, at in enumerate(beats):
        in_pause = style == "break" and pause[0] <= at < pause[1]
        if not in_pause:
            _add(kicks, at * rate, kick, rng.uniform(0.92, 1))
            kick_times.append(at)
        _add(drums, (at + beat / 2) * rate, opened, 0.20)
        if i % 2 and not in_pause:
            _add(drums, at * rate, clap, 0.35)
        for q in range(4):
            step = (at + q * beat / 4) * rate
            if style in ("acid", "rolling", "break"):
                _add(drums, step, closed, 0.10)
            if style == "rolling" and q:
                _add(rest, step, _bass(rate, 55, beat / 4 * 0.8), 0.55)
            if style == "acid":
                hz = 55 * 2 ** (rng.choice([0, 0, 3, 7, 12]) / 12)
                sweep = 500 + 900 * (0.5 + 0.5 * np.sin(2 * np.pi * i / 32))
                _add(rest, step, _acid(rate, hz, beat / 4 * 0.9, sweep), 0.25)
            if style == "break":
                _add(rest, step, _bass(rate, 110 * 2 ** (rng.choice([0, 3, 7]) / 12),
                                       beat / 4), 0.18)

    if style == "rumble":       # the kick through a long dark reverb, filling the gaps
        t = np.arange(int(1.2 * rate)) / rate
        tail = rng.standard_normal(len(t)) * np.exp(-t / 0.35) * np.minimum(1, t / 0.05)
        wet = signal.fftconvolve(kicks, tail)[:n]
        wet = signal.sosfilt(signal.butter(4, 110 / (rate / 2), output="sos"), wet)
        rest += 0.6 * wet / np.max(np.abs(wet))
    # Sidechain: everything ducks under the kick, as in nearly every techno track.
    duck = np.ones(n)
    for at in kick_times:
        i = int(at * rate)
        m = min(int(0.18 * rate), n - i)
        duck[i:i + m] = np.linspace(0.3, 1, int(0.18 * rate))[:m]
    mix = kicks + drums + rest * duck
    return 0.9 * mix / np.max(np.abs(mix)), beats, np.array(kick_times)


def spoil(x, condition, rate=16000, seed=2):
    """What the microphone in the cat head might make of it."""
    rng = np.random.default_rng(seed)
    if condition == "clean":
        return 0.3 * x
    if condition == "overload":     # 18 dB too loud, hard clipping
        return np.clip(8 * x, -1, 1)
    if condition == "nosub":        # hardly any bass and muffled: small closed housing
        x = signal.sosfilt(signal.butter(4, 110 / (rate / 2), "high", output="sos"), x)
        return 0.3 * signal.sosfilt(signal.butter(2, 1500 / (rate / 2), output="sos"), x)
    if condition == "club":         # reverberant room and a loud crowd
        t = np.arange(int(1.5 * rate)) / rate
        room = rng.standard_normal(len(t)) * np.exp(-t / 0.18)
        wet = signal.fftconvolve(x, room)[:len(x)]
        crowd = signal.sosfilt(signal.butter(2, [250 / (rate / 2), 3000 / (rate / 2)], "band",
                                             output="sos"), rng.standard_normal(len(x)))
        slow = np.interp(np.arange(len(x)), np.arange(0, len(x) + rate, rate // 3),
                         rng.uniform(0.3, 1, len(np.arange(0, len(x) + rate, rate // 3))))
        mix = x + 0.7 * wet / np.std(wet) * np.std(x) + 0.5 * crowd * slow / np.std(crowd) * np.std(x)
        return 0.4 * mix / np.max(np.abs(mix))
    if condition == "cat":          # speaker, cat head and microphone as measured 2026-12-30
        path = signal.firwin2(2047, [0, 20, 47, 94, 187, 375, 750, 1500, 3000, 6000, rate / 2],
                              10 ** (np.array([-20, -8, -2.2, 10.6, 9.8, 4.6, 0, -6, -9, -7.8, -9]) / 20),
                              fs=rate)
        t = np.arange(rate // 2) / rate
        room = rng.standard_normal(len(t)) * np.exp(-t / 0.07)
        room *= 0.35 / np.sqrt(np.sum(room ** 2))
        room[0] = 1
        y = signal.oaconvolve(signal.oaconvolve(x, path, "same"), room)[:len(x)]
        return y * 0.008 / np.std(y) + 6e-5 * rng.standard_normal(len(x))
    if condition == "quiet":        # 50 dB below full scale, with microphone noise
        return 0.003 * x + 0.0001 * rng.standard_normal(len(x))
    raise ValueError(condition)


def no_music(kind, seconds, rate=16000, seed=3):
    """Things on which the detector must not find a beat."""
    rng = np.random.default_rng(seed)
    n = int(seconds * rate)
    noise = rng.standard_normal(n)
    if kind == "silence":
        return 0.0001 * noise
    if kind == "noise":
        return 0.05 * noise
    if kind == "talking":           # syllables of irregular length, voice around 120 Hz
        out, at = np.zeros(n), 0.0
        while at < seconds:
            length = rng.uniform(0.08, 0.3)
            t = np.arange(int(length * rate)) / rate
            voice = signal.sawtooth(2 * np.pi * rng.uniform(100, 180) * t)
            _add(out, at * rate, voice * np.sin(np.pi * t / length), rng.uniform(0.05, 0.3))
            at += length + rng.choice([rng.uniform(0.02, 0.1), rng.uniform(0.3, 0.9)], p=[0.8, 0.2])
        return out
    if kind == "rumbling":          # wind, handling noise, irregular thumps
        out = 0.3 * signal.sosfilt(signal.butter(2, 80 / (rate / 2), output="sos"), noise)
        for at in np.cumsum(rng.exponential(0.9, int(seconds))):
            _add(out, at * rate, _kick(rate), rng.uniform(0.1, 0.6))
        return out
    raise ValueError(kind)


NO_MUSIC = ("silence", "noise", "talking", "rumbling")
