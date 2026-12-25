#!/usr/bin/env python3
"""Benchmark doom-cplus: deterministic engine throughput, binary size and RSS.

Runs the release binary's own proof/autoplay path (`--proof`) against the
shareware doom1.wad and reports tics/second, binary size and peak RSS, plus a
real-time check of the SDL3 host under dummy video/audio drivers.
"""
import json
import os
import platform
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "doom-cplus")
BIN = os.path.join(PROJ, "bin", "doom-cplus")
WAD_MD5 = "f0cefca49926d00903cf57551d901abe"
PROOF_RE = re.compile(r"tics=(\d+) frames=(\d+) map=(\d+) mode=(\d+).*audio_peak=([0-9.]+) audio_frames=(\d+) ms=([0-9.]+) tps=([0-9.]+)")


def md5(path):
    import hashlib
    h = hashlib.md5()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def find_wad():
    for c in [os.environ.get("DOOM_WAD"), os.path.join(PROJ, "doom1.wad"),
              os.path.join(ROOT, "doom1.wad"), os.path.expanduser("~/.capy/work/doom1.wad")]:
        if c and os.path.isfile(c) and md5(c) == WAD_MD5:
            return c
    return None


def rss_kb(cmd, env=None):
    """Peak RSS (KB) of a child via /usr/bin/time -l (macOS) or -v (Linux)."""
    e = dict(os.environ)
    e.update(env or {})
    if platform.system() == "Darwin":
        out = subprocess.run(["/usr/bin/time", "-l"] + cmd, capture_output=True, text=True, env=e).stderr
        m = re.search(r"(\d+)\s+maximum resident set size", out)
        return int(m.group(1)) // 1024 if m else None
    else:
        out = subprocess.run(["/usr/bin/time", "-v"] + cmd, capture_output=True, text=True, env=e).stderr
        m = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", out)
    return int(m.group(1)) if m else None


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True)
    wad = find_wad()
    if not wad:
        print("bench: doom1.wad not found (set DOOM_WAD); cannot run the engine benchmark", file=sys.stderr)
        sys.exit(3)
    env = {"DOOM_WAD": wad}
    rows = []
    for steps, level in ((300, 1), (1000, 1), (1000, 1), (300, 5), (300, 8)):
        r = subprocess.run([BIN, "--proof", "--steps", str(steps), "--level", str(level)],
                           capture_output=True, text=True, env={**os.environ, **env}, check=True)
        m = PROOF_RE.search(r.stdout.strip().splitlines()[-1])
        d = {"level": level, "tics": int(m.group(1)), "ms": float(m.group(7)), "tps": float(m.group(8)),
             "audio_peak": float(m.group(5))}
        rows.append(d)
        print(f"map={level} tics={steps:5d}  {d['ms']:.1f} ms  {d['tps']:.1f} tics/s")
    bin_size = os.path.getsize(BIN)
    proof_rss = rss_kb([BIN, "--proof", "--steps", "1000"], env)
    sdl_env = {**env, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
    host_rss = rss_kb([BIN, "--frames", "70"], sdl_env)
    print(f"binary size: {bin_size} bytes ({bin_size / 1024:.1f} KiB)")
    print(f"peak RSS proof run: {proof_rss} KiB; SDL host run: {host_rss} KiB")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "wad_md5": WAD_MD5, "binary_bytes": bin_size,
                      "proof_rss_kib": proof_rss, "sdl_host_rss_kib": host_rss,
                      "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
