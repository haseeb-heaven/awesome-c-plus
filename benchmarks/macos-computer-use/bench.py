#!/usr/bin/env python3
"""Benchmarks for macos-computer-use, measured with the release binary.

Measures on this machine:
  * binary size
  * cold start (`version`, `permissions --json`)
  * window enumeration latency
  * clipboard get/set round-trip vs pbpaste
  * full-display screenshot vs /usr/sbin/screencapture -x
  * keystroke typing throughput into a scratch TextEdit document

Usage:
    python3 benchmarks/macos-computer-use/bench.py
    python3 benchmarks/macos-computer-use/bench.py --write
"""
import json
import os
import pathlib
import platform
import statistics
import struct
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CANDIDATES = [
    ROOT / "dist" / "macos-computer-use" / "macos-computer-use-macos-arm64",
    ROOT / "ai-agents" / "macos-computer-use" / "bin" / "macos-computer-use",
]
MCU = next((p for p in CANDIDATES if p.exists()), None)


def timed(cmd, repeat):
    ts = []
    out = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, capture_output=True, text=True)
        ts.append(time.perf_counter() - t0)
        out = r
    ts.sort()
    return {
        "min": ts[0] * 1000,
        "median": statistics.median(ts) * 1000,
        "mean": statistics.mean(ts) * 1000,
        "p95": ts[max(0, int(len(ts) * 0.95) - 1)] * 1000,
        "rc": out.returncode,
    }


def png_dims(path):
    d = pathlib.Path(path).read_bytes()
    return struct.unpack(">II", d[16:24]), len(d)


def main():
    if MCU is None:
        print("macos-computer-use binary not found; run its build.sh first", file=sys.stderr)
        return 1
    tmp = tempfile.TemporaryDirectory()
    td = pathlib.Path(tmp.name)
    mcu = str(MCU)
    size = MCU.stat().st_size

    version = timed([mcu, "version"], 30)
    perms = timed([mcu, "permissions", "--json"], 30)
    windows = timed([mcu, "windows", "--json", "--limit", "50"], 20)

    marker = "bench-clipboard-payload-\u2713"
    clip_rt = []
    for _ in range(15):
        t0 = time.perf_counter()
        subprocess.run([mcu, "clipboard", "set", marker], capture_output=True, check=True)
        r = subprocess.run([mcu, "clipboard", "get"], capture_output=True, text=True, check=True)
        clip_rt.append(time.perf_counter() - t0)
        assert r.stdout.strip() == marker
    clip_rt.sort()
    pbpaste = timed(["/usr/bin/pbpaste"], 15)

    shots = []
    shot_sizes = []
    for i in range(5):
        out = td / f"full-{i}.png"
        t0 = time.perf_counter()
        r = subprocess.run([mcu, "screenshot", str(out)], capture_output=True, text=True)
        shots.append(time.perf_counter() - t0)
        if r.returncode == 0:
            _, nbytes = png_dims(out)
            shot_sizes.append(nbytes)
    base_shots = []
    for i in range(5):
        out = td / f"base-{i}.png"
        t0 = time.perf_counter()
        subprocess.run(["/usr/sbin/screencapture", "-x", str(out)], capture_output=True)
        base_shots.append(time.perf_counter() - t0)
    w, h = png_dims(td / "full-0.png")[0] if shot_sizes else (0, 0)

    # Typing throughput into a scratch TextEdit document.
    typing = None
    if r_perms := json.loads(subprocess.run([mcu, "permissions", "--json"], capture_output=True, text=True).stdout):
        if r_perms.get("accessibility") and r_perms.get("screen_recording"):
            scratch = td / "bench-scratch.txt"
            scratch.write_text("bench start\n", encoding="utf-8")
            subprocess.run(["open", "-a", "TextEdit", str(scratch)], capture_output=True)
            target = None
            deadline = time.time() + 10
            while time.time() < deadline and target is None:
                time.sleep(0.4)
                try:
                    wins = json.loads(subprocess.run([mcu, "windows", "--json", "--limit", "100"], capture_output=True, text=True, check=True).stdout)
                except Exception:
                    continue
                for win in wins:
                    if win["app"] == "TextEdit" and scratch.name in win["title"]:
                        target = win
                        break
            if target:
                subprocess.run([mcu, "activate", "TextEdit"], capture_output=True)
                time.sleep(0.6)
                cx = int(target["x"] + target["w"] / 2)
                cy = int(target["y"] + target["h"] / 2)
                subprocess.run([mcu, "click", str(cx), str(cy)], capture_output=True)
                time.sleep(0.3)
                subprocess.run([mcu, "key", "cmd+down"], capture_output=True)
                subprocess.run([mcu, "key", "return"], capture_output=True)
                payload = "the quick brown fox jumps over the lazy dog 0123456789 " * 2
                t0 = time.perf_counter()
                subprocess.run([mcu, "type", payload], capture_output=True)
                typing = (len(payload), time.perf_counter() - t0)
                subprocess.run([mcu, "key", "cmd+s"], capture_output=True)
                time.sleep(0.4)
                subprocess.run([mcu, "key", "cmd+w"], capture_output=True)

    rows = [
        ("Binary size", f"{size:,} B ({size/1024:.1f} KiB)", "—"),
        ("Cold start `version` (median of 30)", f"{version['median']:.2f} ms", f"python3 -c pass: {timed([sys.executable, '-c', 'pass'], 20)['median']:.2f} ms"),
        ("Cold start `permissions --json` (median of 30)", f"{perms['median']:.2f} ms", "—"),
        ("`windows --json` (median of 20)", f"{windows['median']:.2f} ms", "—"),
        ("Clipboard set+get round-trip (median of 15)", f"{statistics.median(clip_rt)*1000:.2f} ms", f"pbpaste: {pbpaste['median']:.2f} ms"),
        ("Full-display screenshot ({w}x{h}, median of 5)".replace("{w}", str(w)).replace("{h}", str(h)), f"{statistics.median(shots)*1000:.0f} ms · {statistics.median(shot_sizes)/1e6:.1f} MB PNG", f"screencapture -x: {statistics.median(base_shots)*1000:.0f} ms"),
    ]
    if typing:
        n, secs = typing
        rows.append(("Type {n} chars into TextEdit (CGEvent unicode)".replace("{n}", str(n)), f"{secs*1000:.0f} ms ({n/secs:.0f} chars/s)", "—"))

    md = ["| Operation | macos-computer-use (C+ release) | Baseline |", "| --- | ---: | ---: |"]
    for a, b, c in rows:
        md.append(f"| {a} | {b} | {c} |")
    body = "\n".join(md) + "\n"
    info = (
        f"Measured with `python3 benchmarks/macos-computer-use/bench.py` on "
        f"{platform.system()} {platform.machine()} ({platform.release()}), Python {platform.python_version()}."
    )
    print(body)
    print(info)
    if "--write" in sys.argv:
        doc = (
            "# macos-computer-use benchmark results\n\n"
            "Binary: `dist/macos-computer-use/macos-computer-use-macos-arm64` (release build).\n\n"
            + body
            + "\n" + info + "\n\n"
            "Notes:\n\n"
            "- Timings are wall time of the full CLI process (spawn + framework load + work + exit).\n"
            "- Clipboard and screenshot baselines are the macOS stock tools `pbpaste` and `screencapture -x`.\n"
            "- Typing time includes the shim's 1.5 ms pacing delay between CGEvent keystrokes.\n"
        )
        (HERE / "results.md").write_text(doc)
        print("wrote", HERE / "results.md")
    tmp.cleanup()
    return 0


if __name__ == "__main__":
    sys.exit(main())
