#!/usr/bin/env python3
"""Measure the frame rate of eyes over WiFi, without a USB cable.

    python3 tools/measure_fps.py [--side right] [--seconds 20] [--still] EYE ...

Shows every eye on both displays and prints what render_perf.cpp measures there, every 5 seconds.
Both boards have to be switched on and in the home network. With firmware from
./flash_ota.sh --profile the lines also tell where the time goes.

The demo of the music runs meanwhile (beat, break and drop, 15 seconds); --still: without it.
"""
import argparse
import re
import socket
import sys
import time

PORT = 4210

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("eyes", nargs="+", metavar="EYE")
parser.add_argument("--side", choices=["left", "right"], default="left")
parser.add_argument("--seconds", type=int, default=20)
parser.add_argument("--still", action="store_true")
args = parser.parse_args()

host = f"kitty-{args.side}.local"
address = socket.gethostbyname(host)
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)


def command(text: str) -> None:
    """Packets may get lost, so ask until there is an answer."""
    sock.settimeout(1)
    for _ in range(8):
        sock.sendto(text.encode(), (address, PORT))
        until = time.time() + 1
        while time.time() < until:
            try:
                answer = sock.recv(512).decode()
            except socket.timeout:
                break
            if answer.startswith(f"ok {text}"):
                return
            if answer.startswith("unknown"):
                sys.exit(f"{host}: {answer.split(' wifi=')[0]}")
    sys.exit(f"{host} does not answer. Is it switched on, with firmware that has perf_remote.cpp?")


command("demo off" if args.still else "demo on")
summary, signal = [], ""
for eye in args.eyes:
    command(f"eye {eye}")
    lines, until = [], time.time() + args.seconds + 1
    while time.time() < until:
        sock.settimeout(max(0.01, until - time.time()))
        try:
            line = sock.recv(512).decode()
        except socket.timeout:
            break
        if line.startswith("FPS=") and f" eye={eye} " in line:
            print(line, flush=True)
            lines.append({k: float(v) for k, v in re.findall(r"(\w+)=(-?[\d.]+)", line)})
    if lines:
        def mean(key):
            return sum(l[key] for l in lines) / len(lines)
        signal = f"WiFi {mean('wifi'):.0f} dBm, other board " + (f"{mean('peer'):.0f} dBm" if mean("peer") else "not heard")
        summary.append(f"{eye:18} {mean('FPS'):5.1f} FPS (lowest {min(l['FPS'] for l in lines):.1f}), slowest frame "
                       f"{max(l['slowest'] for l in lines):.1f} ms, "
                       f"free RAM {min(l['ram_low'] for l in lines) / 1024:.1f} KB at the lowest")
    else:
        summary.append(f"{eye:18} nothing received")
if not args.still:
    command("demo off")
print("\n" + "\n".join(summary))
if signal:
    print(signal)
