"""End-to-end tests for formula-cplus — the C+ port of Formula Blood.

The game is a 3D grand prix: five circuits whose outlines spell B L O O D,
20 cars from 10 teams, per-tyre physics, AI rivals, pit stops, a five-round
championship and time trials, rendered by a software 3D chase-camera renderer.
"""
import json
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "formula-cplus")
BIN = os.path.join(PROJ, "bin", "formula-cplus")

TRACKS = [
    ("BASTION", "B", 3650),
    ("LIONHEART", "L", 5800),
    ("OBSIDIAN BAY", "O", 4950),
    ("OLDWOOD", "O", 6900),
    ("DOMINION", "D", 5600),
]


def run(args, timeout=240, env=None):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, env=env)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class FormulaBloodTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_proves_the_game(self):
        """The selftest proves circuits, 20-car laps, positions, wear, pit stop, championship and renderer."""
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        self.assertIn("five distinct circuit layouts", out)
        self.assertIn("20 cars finished 2 laps", out)
        self.assertIn("positions 1..20 unique=1", out)
        self.assertIn("20 cars finished 2 laps: finished=20/20", out)
        self.assertIn("PASS determinism", out)
        self.assertIn("PASS tyre wear", out)
        self.assertIn("PASS pit stop", out)
        self.assertIn("PASS championship: 5 rounds, 505 points awarded", out)
        self.assertIn("PASS render BASTION", out)
        self.assertIn("PASS render DOMINION", out)
        self.assertIn("five rendered frames all differ", out)

    def test_five_circuit_layouts_b_and_deterministic_frames(self):
        hashes = {}
        for cid, (name, letter, length) in enumerate(TRACKS):
            a = jline(run(["--frames", "20", "--warmup", "150", "--circuit", str(cid)]))
            b = jline(run(["--frames", "20", "--warmup", "150", "--circuit", str(cid)]))
            self.assertEqual(a["mode"], "frames")
            self.assertEqual(a["circuit"], name)
            self.assertEqual(a["letter"], letter)
            self.assertEqual(int(a["length"]), length)
            self.assertEqual(a["cars"], 20)
            self.assertGreater(a["colors"], 100)
            self.assertEqual(a["hash"], b["hash"], "frames must be deterministic")
            hashes[cid] = a["hash"]
        self.assertEqual(len(set(hashes.values())), 5, "every circuit renders differently")

    def test_auto_race_reports_20_cars_on_every_circuit(self):
        lengths = set()
        for cid, (name, letter, length) in enumerate(TRACKS):
            d = jline(run(["--auto", "race", "--circuit", str(cid), "--laps", "1"]))
            self.assertEqual(d["mode"], "race")
            self.assertEqual(d["circuit"], name)
            self.assertEqual(d["letter"], letter)
            self.assertEqual(int(d["length"]), length)
            self.assertEqual(d["laps"], 1)
            self.assertEqual(len(d["cars"]), 20)
            self.assertEqual([c["pos"] for c in d["cars"]], list(range(1, 21)))
            self.assertTrue(all(c["total"] > 0 for c in d["cars"]))
            self.assertTrue(all(20.0 < c["best"] < 150.0 for c in d["cars"]))
            totals = [c["total"] for c in d["cars"]]
            self.assertEqual(totals, sorted(totals), "cars ordered by finish time")
            teams = {c["team"] for c in d["cars"]}
            self.assertEqual(len(teams), 10, "ten teams on the grid")
            lengths.add(int(d["length"]))
        self.assertEqual(lengths, {3650, 5800, 4950, 6900, 5600})

    def test_auto_race_is_deterministic(self):
        a = jline(run(["--auto", "race", "--circuit", "1", "--laps", "1", "--seed", "1234"]))
        b = jline(run(["--auto", "race", "--circuit", "1", "--laps", "1", "--seed", "1234"]))
        self.assertEqual(a["cars"], b["cars"])
        self.assertEqual(a["time"], b["time"])

    def test_championship_five_rounds(self):
        d = jline(run(["--championship"]))
        self.assertEqual(d["mode"], "championship")
        self.assertEqual(d["rounds"], 5)
        self.assertEqual(len(d["standings"]), 20)
        self.assertEqual([s["pos"] for s in d["standings"]], list(range(1, 21)))
        pts = [s["points"] for s in d["standings"]]
        self.assertEqual(sum(pts), 505, "5 rounds x 101 points")
        self.assertEqual(pts, sorted(pts, reverse=True))
        self.assertEqual(d["champion"], d["standings"][0]["driver"])
        self.assertEqual(d["standings"][0]["points"], max(pts))

    def test_ppm_frame_and_garage_screen(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "f.ppm")
            d = jline(run(["--frames", "2", "--warmup", "60", "--ppm", out, "--circuit", "4"]))
            self.assertEqual(d["circuit"], "DOMINION")
            with open(out, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 540\n255\n"))
            self.assertEqual(len(data), len(b"P6\n960 540\n255\n") + 960 * 540 * 3)
            self.assertGreater(len(set(data[16::311])), 24)

            g = jline(run(["--frames", "2", "--screen", "garage", "--circuit", "2", "--ppm", out]))
            self.assertEqual(g["screen"], "garage")
            self.assertNotEqual(g["hash"], d["hash"])
            with open(out, "rb") as fh:
                data2 = fh.read()
            self.assertTrue(data2.startswith(b"P6\n960 540\n255\n"))

    def test_garage_showroom_and_title(self):
        """Garage: a 3D showroom behind the original menu layout; each circuit draws its own card."""
        hashes = set()
        for cid in range(5):
            g = jline(run(["--frames", "2", "--screen", "garage", "--circuit", str(cid)]))
            self.assertEqual(g["screen"], "garage")
            self.assertEqual(g["circuit"], TRACKS[cid][0])
            self.assertGreater(g["colors"], 150, "showroom + menu must be a rich frame")
            hashes.add(g["hash"])
        self.assertEqual(len(hashes), 5, "every circuit card renders differently")
        t = jline(run(["--frames", "2", "--screen", "title", "--circuit", "0"]))
        self.assertEqual(t["screen"], "title")
        self.assertGreater(t["colors"], 80)
        self.assertNotIn(t["hash"], hashes)

    def test_wasm_build_is_present(self):
        """The browser build ships the same game: web/wasm/formula.wasm and the page bundle."""
        wasm = os.path.join(ROOT, "web", "wasm", "formula.wasm")
        self.assertTrue(os.path.exists(wasm))
        self.assertGreater(os.path.getsize(wasm), 200000)
        with open(os.path.join(ROOT, "web", "wasm", "bundle.js")) as fh:
            bundle = fh.read()
        self.assertIn('"formula"', bundle)
        with open(os.path.join(PROJ, "src", "showroom.hp")) as fh:
            show = fh.read()
        self.assertIn("showroom_build", show)
        with open(os.path.join(PROJ, "wasm", "formula_wasm.cp")) as fh:
            wrap = fh.read()
        self.assertIn("start_req", wrap)

    def test_bench(self):
        d = jline(run(["--bench", "60", "--circuit", "2"]))
        self.assertEqual(d["mode"], "bench")
        self.assertEqual(d["cars"], 20)
        self.assertEqual(d["circuit"], "OBSIDIAN BAY")
        self.assertGreater(d["fps"], 20.0)
        self.assertGreater(d["ms_per_frame"], 0.0)
        self.assertGreater(d["physics_ms"], 0.0)
        self.assertGreater(d["render_ms"], 0.0)

    def test_modern_cplus_only(self):
        """Default compiler mode: no --legacy-c, SDL3 stage, C+ classes with drop()."""
        with open(os.path.join(PROJ, "build.sh")) as fh:
            build = fh.read()
        self.assertIn("c+", build)
        self.assertNotIn("--legacy-c", build)
        with open(os.path.join(PROJ, "src", "main.cp")) as fh:
            main = fh.read()
        self.assertIn('#include "stage.hp"', main)
        self.assertIn('#include "ui.hp"', main)
        self.assertIn("Stage ui = Stage(", main)
        self.assertIn("Audio snd = Audio()", main)
        self.assertNotIn("mac_window", main)
        self.assertTrue(os.path.exists(os.path.join(PROJ, "src", "stage.hp")))
        self.assertTrue(os.path.exists(os.path.join(PROJ, "src", "audio.hp")))
        self.assertFalse(os.path.exists(os.path.join(PROJ, "src", "mac_window.m")))
        # the port is the original's five circuits and teams
        with open(os.path.join(PROJ, "src", "race.hp")) as fh:
            race = fh.read()
        for team in ["BLOOD", "ANOMALY", "OPENCODE", "KESTREL", "OSTARA", "ONYX", "TEMPEST", "GLACIER", "EMBER", "SIROCCO"]:
            self.assertIn(team, race)
        with open(os.path.join(PROJ, "src", "track.hp")) as fh:
            track = fh.read()
        for name in ["BASTION", "LIONHEART", "OBSIDIAN BAY", "OLDWOOD", "DOMINION"]:
            self.assertIn(name, track)

    def test_windowed_mode_dummy_video(self):
        """Exercise the SDL3 Stage present/input loop headlessly with the dummy video driver."""
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "win.ppm")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy")
            r = subprocess.run([BIN] + ["--seconds", "0.3", "--shot", shot, "--mute"], capture_output=True,
                               text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertEqual(d["mode"], "window")
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 540\n255\n"))
            self.assertGreater(len(data), 100000)


if __name__ == "__main__":
    unittest.main()
