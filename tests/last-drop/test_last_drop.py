"""End-to-end tests for last-drop — a Modern C+ port of rohit's "Last Drop".

Covers the slingshot pull/release, the heartbeat beat ring, drying out and blood
on kill, the spilling/merging blood flood heightfield, the surge bar and the
full-pull tsunami, the three bosses in order (THE SPINE, THE NEEDLE, THE HEART),
the procedural soundtrack/SFX, headless determinism, the SDL3 window Stage and
the WebAssembly build.
"""
import json
import os
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "last-drop")
BIN = os.path.join(PROJ, "bin", "last-drop")
WASM = os.path.join(ROOT, "web", "wasm", "last-drop.wasm")
WAV_FRAMES = 22050 * 16
PPM_HEADER = b"P6\n960 600\n255\n"


def run(args, timeout=180):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class LastDropTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"], timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        for tag in [
            "PASS original tables ported",
            "PASS slingshot:",
            "PASS beat ring:",
            "PASS dry-out:",
            "PASS blood on kill:",
            "PASS flood spills and merges",
            "PASS surge bar:",
            "PASS three bosses in order: THE SPINE",
            "PASS the heart dies -> YOU ARE THE FLOOD",
            "PASS bot plays the loop",
            "PASS 3D render deterministic",
            "PASS soundtrack generated",
            "PASS soundtrack wav",
            "PASS sfx palette generated",
        ]:
            self.assertIn(tag, out, out)
        self.assertIn("0 failures", out)

    def test_frames_summary_and_determinism(self):
        runs = [jline(run(["--frames", "120"])) for _ in range(3)]
        a, b, c = runs
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(b["hash"], c["hash"])
        self.assertEqual(a["state_hash"], b["state_hash"])
        self.assertEqual(b["state_hash"], c["state_hash"])
        self.assertEqual(a["frames"], 120)
        self.assertEqual(a["stage"], 0)
        self.assertEqual(a["state"], 1)
        # the drop is always drying out: blood is below the 100 it starts with
        self.assertLess(a["vol"], 100.0)
        self.assertGreater(a["vol"], 0.0)
        # the drop is holding a pull (the bot charges it every frame)
        self.assertGreater(a["pull"], 0.0)
        self.assertLessEqual(a["pull"], 1.0)

    def test_blood_on_kill_raises_the_flood(self):
        f400 = jline(run(["--frames", "400"]))
        self.assertGreater(f400["kills"], 0)
        self.assertGreater(f400["litres"], 10.0)
        self.assertGreater(f400["flood_max"], 0.005)
        self.assertGreater(f400["flood_total"], 0.1)
        self.assertGreater(f400["time"], 6.0)

    def test_bot_plays_the_whole_game_to_the_heart(self):
        """The deterministic bot pulls, releases on the beat and clears all 7 stages."""
        d = jline(run(["--frames", "5200"], timeout=300))
        self.assertEqual(d["stage"], 6)
        self.assertEqual(d["boss_kind"], 6)
        self.assertEqual(d["state"], 3)
        self.assertGreater(d["kills"], 100)
        self.assertGreater(d["litres"], 10000.0)
        self.assertGreater(d["time"], 60.0)
        self.assertGreater(d["flood_max"], 0.1)

    def test_soundtrack_wav_and_ppm_generated(self):
        with tempfile.TemporaryDirectory() as td:
            wav = os.path.join(td, "run.wav")
            ppm = os.path.join(td, "frame.ppm")
            jline(run(["--frames", "150", "--audio", wav, "--ppm", ppm]))
            data = open(wav, "rb").read()
            self.assertEqual(data[:4], b"RIFF")
            self.assertEqual(data[8:12], b"WAVE")
            fmt, ch, sr, _, align, bits = struct.unpack("<HHIIHH", data[20:36])
            self.assertEqual((fmt, ch, sr, align, bits), (1, 2, 22050, 4, 16))
            dsize = struct.unpack("<I", data[40:44])[0]
            self.assertEqual(dsize, WAV_FRAMES * 4)
            self.assertEqual(len(data), 44 + dsize)
            pcm = struct.unpack("<%dh" % (WAV_FRAMES * 2), data[44:])
            self.assertGreater(max(pcm), 2000)
            self.assertLess(min(pcm), -2000)
            self.assertGreater(len(set(pcm[::97])), 500)
            q = WAV_FRAMES * 2 // 4
            first = sum(abs(x) for x in pcm[:q:53]) / len(pcm[:q:53])
            last = sum(abs(x) for x in pcm[3 * q::53]) / len(pcm[3 * q::53])
            self.assertGreater(last, first * 1.1)
            img = open(ppm, "rb").read()
            self.assertTrue(img.startswith(PPM_HEADER))
            self.assertEqual(len(img), len(PPM_HEADER) + 960 * 600 * 3)
            # the frame is a real 3D render: many distinct colours, not one flat fill
            pixels = img[len(PPM_HEADER):]
            colours = set(pixels[i:i + 3] for i in range(0, len(pixels), 3 * 997))
            self.assertGreater(len(colours), 50)

    def test_bench(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["mode"], "bench")
        self.assertGreater(d["fps"], 45.0)

    def test_core_is_modern_cplus_and_ports_the_original(self):
        """The window/input layer is the SDL3 Stage class; the core is platform-free Modern C+."""
        src_dir = os.path.join(PROJ, "src")
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.m")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "stage.hp")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "core.hp")))
        main_src = open(os.path.join(src_dir, "main.cp")).read()
        core_src = open(os.path.join(src_dir, "core.hp")).read()
        self.assertIn('#include "stage.hp"', main_src)
        self.assertIn('#include "stdlib/audio.hp"', main_src)
        self.assertNotIn("mac_window", main_src)
        self.assertIn("Stage ui = Stage(", main_src)
        self.assertIn("audio_device", main_src)
        self.assertNotIn("SDL", core_src[:6000])
        self.assertIn("class Game", core_src)
        self.assertIn("void drop(void)", core_src)
        # the original's ported values and mechanics are really in the core
        for needle in ["STAGE_BEAT", "STAGE_BUDGET", "STAGE_ALIVE", "STAGE_INTV",
                       "PERFECT_WINDOW", "RELEASE_COST", "TSUNAMI_TIME", "THE SPINE",
                       "THE NEEDLE", "THE HEART", "pool_spill", "pool_step", "ld_score",
                       "0.016667f * g->beat_period"]:
            self.assertIn(needle, core_src, needle)
        script = open(os.path.join(PROJ, "build.sh")).read()
        self.assertNotIn("--legacy-c", script)

    def test_windowed_mode_dummy_video(self):
        """Exercise the SDL3 Stage present/input loop headlessly with the dummy video driver."""
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "win.ppm")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy")
            r = subprocess.run([BIN, "--auto", "default", "--seconds", "0.3", "--shot", shot],
                               capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertEqual(d["mode"], "window")
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(PPM_HEADER))
            self.assertGreater(len(data), 100000)

    def test_wasm_builds_and_runs(self):
        """The same core lowers to WebAssembly and plays in Node."""
        if not (os.path.exists(WASM) and shutil.which("node")):
            self.skipTest("wasm module or node not available")
        js = r"""
const fs = require('fs');
const bytes = fs.readFileSync(process.argv[1]);
WebAssembly.instantiate(bytes, {env: {}}).then(({instance}) => {
  const e = instance.exports;
  const n = e.cp_init();
  if (n !== 960 * 600) throw new Error('pixel count ' + n);
  const h0 = e.cp_hash() >>> 0;
  // pull the drop back and let go: the slingshot fires and the frame changes
  for (let i = 0; i < 24; i++) { e.cp_drag(0, -0.9, 1); e.cp_frame(1 / 60, 0, 0); }
  e.cp_drag(0, 0, 0);
  e.cp_frame(1 / 60, 0, 0);
  for (let i = 0; i < 120; i++) e.cp_frame(1 / 60, 0, 0);
  const h1 = e.cp_hash() >>> 0;
  if (h1 === h0) throw new Error('frame hash did not change');
  if (!e.cp_fb()) throw new Error('no framebuffer');
  const stats = {slice: e.cp_slice ? 1 : 0, stage: e.cp_stage(), blood: e.cp_blood(),
                 flood: e.cp_flood(), kills: e.cp_kills(), state: e.cp_state()};
  console.log(JSON.stringify({pixels: n, h0, h1, stats}));
});
"""
        r = subprocess.run(["node", "-e", js, WASM], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        d = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(d["pixels"], 576000)
        self.assertNotEqual(d["h0"], d["h1"])
        self.assertGreaterEqual(d["stats"]["stage"], 1)
        self.assertLessEqual(d["stats"]["stage"], 7)
        self.assertGreater(d["stats"]["blood"], 0)
        self.assertGreater(os.path.getsize(WASM), 20000)


if __name__ == "__main__":
    unittest.main()
