#!/usr/bin/env python3
"""Benchmark tic-tac-toe: Impossible-minimax AI games + 920x660 software renderer.

Runs the release binary's headless `--bench N` mode, which plays N games of
perfect minimax (O) against a seeded random player (X) and then renders 300
frames of the animated 920x660 framebuffer. Both timings are CPU `clock()`
inside the binary, so process start-up is not counted.
"""
import json
import os
import platform
import re
import subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "apps", "tic-tac-toe", "bin", "tic-tac-toe")


def parse(line):
    out = {}
    for tok in line.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "tic-tac-toe", "build.sh")], check=True)
    rows = []
    for n in (10, 50, 200):
        r = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True)
        line = [l for l in r.stdout.splitlines() if l.startswith("TIC_TAC_TOE bench")][-1]
        d = parse(line)
        rows.append({
            "games": int(d["games"]),
            "moves": int(d["moves"]),
            "ai_ms": float(d["ai_ms"]),
            "per_game_us": float(d["per_game_us"]),
            "render_frames": int(d["render_frames"]),
            "render_ms": float(d["render_ms"]),
            "fps": float(d["fps"]),
        })
        print(f"games={d['games']:>3}  ai={d['ai_ms']:>7} ms  per_game={d['per_game_us']:>7} us  "
              f"render={d['render_ms']:>7} ms ({d['fps']:>6} fps)")
    selftest = subprocess.run([BIN, "--selftest"], capture_output=True, text=True, check=True).stdout
    m = re.search(r"minimax games=(\d+) o_wins=(\d+) draws=(\d+) player_wins=(\d+) nodes=(\d+)", selftest)
    proof = None
    if m:
        proof = {"games": int(m.group(1)), "o_wins": int(m.group(2)), "draws": int(m.group(3)),
                 "player_wins": int(m.group(4)), "nodes": int(m.group(5))}
    print(json.dumps({
        "machine": platform.machine(),
        "system": platform.system(),
        "render": "920x660 software framebuffer (SDF rounded panels, animated strokes, minimax AI)",
        "rows": rows,
        "minimax_exhaustive_proof": proof,
    }, indent=2))


if __name__ == "__main__":
    main()
