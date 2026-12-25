"""End-to-end tests for crow-flock (boids + arena-carved spatial hash grid)."""
import json
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "crow-flock")
BIN = os.path.join(PROJ, "bin", "crow-flock")
WASM = os.path.join(PROJ, "bin", "flock.wasm")


def run(args, timeout=180):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN) or not os.path.exists(WASM):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class CrowFlockTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        self.assertIn("PASS grid build: 300 boids placed once", out)
        self.assertIn("PASS grid neighbours == brute force for all 300 boids", out)
        self.assertIn("PASS spatial hash == naive O(N^2) after 20 steps", out)
        self.assertIn("PASS arena reused", out)
        self.assertIn("PASS determinism 1000 boids x 120 steps", out)

    def test_frames_deterministic(self):
        a = jline(run(["--frames", "120", "--boids", "1000"]))
        b = jline(run(["--frames", "120", "--boids", "1000"]))
        self.assertEqual(a["state_hash"], b["state_hash"])
        self.assertEqual(a["frame_hash"], b["frame_hash"])
        self.assertEqual(a["boids"], 1000)
        self.assertEqual(a["arena_allocs"], 4)          # count/start/cursor/items bumps
        self.assertEqual(a["arena_used"], a["arena_peak"])
        self.assertEqual(a["arena_used"], 16008)   # count + start + cursor + items, 8-byte aligned
        self.assertGreater(a["avg_neighbors"], 1.0)
        self.assertTrue(34.0 <= a["avg_speed"] <= 92.0)
        c = jline(run(["--frames", "120", "--boids", "1000", "--seed", "7"]))
        self.assertNotEqual(a["state_hash"], c["state_hash"])
        d = jline(run(["--frames", "120", "--boids", "2048"]))
        self.assertGreater(d["pair_checks_per_frame"], a["pair_checks_per_frame"])

    def test_ppm_frame(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "flock.ppm")
            d = jline(run(["--frames", "40", "--boids", "512", "--ppm", out]))
            with open(out, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertEqual(len(data), len(b"P6\n960 600\n255\n") + 960 * 600 * 3)
            self.assertGreater(len(set(data[16::211])), 20)
            self.assertNotEqual(d["frame_hash"], "00000000")

    def test_bench_grid_vs_naive(self):
        g = jline(run(["--bench", "60", "--boids", "1024"]))
        n = jline(run(["--bench", "4", "--boids", "1024", "--naive"]))
        self.assertEqual(g["algo"], "grid")
        self.assertEqual(n["algo"], "naive")
        self.assertGreater(g["steps_per_sec"], n["steps_per_sec"] * 3.0)
        self.assertGreater(n["pair_checks_per_frame"], g["pair_checks_per_frame"] * 20)

    def test_wasm_matches_native_state(self):
        self.assertTrue(os.path.exists(WASM), "bin/flock.wasm missing")
        node = shutil.which("node")
        if not node:
            self.skipTest("node not installed")
        native = jline(run(["--frames", "120", "--boids", "1000"]))
        js = (
            "const fs=require('fs');const m=new WebAssembly.Module(fs.readFileSync(process.argv[1]));"
            "const e=new WebAssembly.Instance(m,{}).exports;"
            "const n=e.flock_init(1000,0xC0FFEE11);"
            "for(let i=0;i<120;i++)e.flock_step(1/60);"
            "console.log(JSON.stringify({boids:n,hash:(e.flock_hash()>>>0).toString(16),"
            "checks:e.flock_pair_checks(),arena:e.flock_arena_used()}));"
        )
        r = subprocess.run([node, "-e", js, WASM], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        w = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(w["boids"], 1000)
        self.assertEqual(f"{w['hash']:0>8}", native["state_hash"])
        self.assertEqual(w["checks"], native["pair_checks_per_frame"])
        self.assertEqual(w["arena"], native["arena_used"])

    def test_window_stage_uses_sdl3(self):
        """The window/input layer is the Modern C+ SDL3 Stage class, not an AppKit shim."""
        src_dir = os.path.join(PROJ, "src")
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.m")))
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.h")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "stage.hp")))
        src = open(os.path.join(src_dir, "main.cp")).read()
        self.assertIn('#include "stage.hp"', src)
        self.assertNotIn("mac_window", src)
        self.assertIn("Stage ui = Stage(", src)

    def test_windowed_mode_dummy_video(self):
        """Exercise the SDL3 Stage present/input loop headlessly with the dummy video driver."""
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "win.ppm")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy")
            r = subprocess.run([BIN] + ["--auto", "default", "--seconds", "0.2", "--shot", shot], capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertGreater(len(data), 100000)


if __name__ == "__main__":
    unittest.main()
