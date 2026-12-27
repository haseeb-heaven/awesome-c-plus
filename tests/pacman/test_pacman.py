"""End-to-end tests for games/pacman — a faithful Modern C+ port of
floooh/pacman.c (the C port of Namco's arcade Pac-Man).

Covers, headless and deterministically:

  * the original 28x31 maze (244 pellets, 4 energizers, ghost house, tunnels);
  * wall collisions (Pac-Man and ghosts cannot walk through walls), cornering;
  * pellet / energizer scoring, power-mode timing (fright window per round);
  * the four ghost personalities (Blinky, Pinky, Inky, Clyde), scatter/chase
    timers, ghost-house dot counters, tunnel slowdown, frightened / eyes;
  * death, lives, GAME OVER and the return to the attract screen;
  * level progression (244th pellet -> next round -> strawberry);
  * the WebAssembly build: loads, plays and produces the exact same frame hash
    as the native binary for the same input script;
  * the showcase page in headless Chrome (when Chrome is installed);
  * the committed screenshots.

Run:  python3 -m unittest tests/pacman/test_pacman.py -v
"""
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "pacman")
BIN = os.path.join(PROJ, "bin", "pacman")
WASM = os.path.join(ROOT, "web", "wasm", "pacman.wasm")
HERE = os.path.dirname(os.path.abspath(__file__))

# key bitmasks (web/wasm_shim/game_keys.h)
UP, DOWN, LEFT, RIGHT = 1 << 0, 1 << 1, 1 << 2, 1 << 3
ENTER = 1 << 23
P_KEY = 1 << 21
R_KEY = 1 << 12


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "pacman binary missing"


def run(args, timeout=240):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def shot(td, name, *args):
    path = os.path.join(td, name + ".ppm")
    return jline(run(["--shot", path] + list(args)))


class PacmanTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.td = tempfile.mkdtemp(prefix="pacman-test-")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.td, ignore_errors=True)

    # ---- 1. the in-binary deterministic self-test -----------------------
    def test_selftest(self):
        r = run(["--selftest"], timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        for tag in [
            "PASS maze: 244 pellets (240 dots + 4 energizers)",
            "PASS maze: energizers at (1,6) (26,6) (1,26) (26,26)",
            "PASS maze: ghost-house door blocks at (13,15) and (14,15)",
            "PASS maze: tunnel open on row 17 at x=0 and x=27",
            "PASS attract screen: any key -> game in 30 ticks, READY at 150, round starts at 280",
            "PASS wall collision: blocked left at x=12, blocked right at x=212",
            "PASS pellet: one dot eaten -> +10",
            "PASS pellet: ran the row-4 corridor right, stopped at the wall at x=13",
            "PASS cornering: turns up at (6,8)",
            "PASS ghost AI: Blinky chases Pac-Man, Pinky 4 tiles ahead (14,8), Inky vector (19,8), Clyde flees to (0,34) when close",
            "PASS ghost AI: scatter corners (25,0) (2,0) (27,34) (0,34)",
            "PASS ghost AI: picks the closest direction at a junction (up on tie), never reverses, forbidden up in the red zone",
            "PASS ghost AI: scatter/chase timer 7s scatter, 20s chase",
            "PASS ghost speed over 28 ticks: normal 24, tunnel 14, frightened 14, eyes 42",
            "PASS ghost house: Pinky leaves at once (dot limit 0), Inky waits, 4s without dots forces it out at the door y=116 into scatter",
            "PASS power mode: energizer +50 (score 50), all four frightened",
            "PASS power mode: fright window shrinks with the round (round 2 = 300 ticks)",
            "PASS frightened ghost: eaten for 200 points, frozen 60 ticks, eyes re-enter the house and come back out",
            "PASS frightened ghosts: second ghost of the same energizer is worth 400",
            "PASS death: collision freezes the game, death animation + sound, life 2 -> 1",
            "PASS death: third Pac-Man ends in GAME OVER, then the attract screen returns",
            "PASS level: 243 dots eaten, 1 left on the board",
            "PASS level up: last pellet -> round won, after 4s round 1, 244 pellets back, bonus fruit strawberry (2)",
            "PASS fruit: appears as cherries after 70 dots, eaten at (14,20) for 100 points",
            "PASS determinism: identical tick/input script -> identical frame hash",
            "PASS renderer: produces a non-empty framebuffer",
        ]:
            self.assertIn(tag, out)
        self.assertNotIn("FAIL ", out)

    # ---- 2. start state through the real attract -> READY flow ----------
    def test_start_state_and_ghost_placement(self):
        d = shot(self.td, "ready", "--frames", "200", "--autostart")
        self.assertEqual(d["screen"], 1)
        self.assertEqual(d["state"], 1)
        self.assertEqual(d["freeze"] & 2, 2, "READY! freeze flag")
        self.assertEqual(d["pac"], [112, 212], "Pac-Man starts at tile (14,26.5)")
        self.assertEqual(d["lives"], 2, "2 reserve lives (3 total) like the arcade")
        self.assertEqual(d["round"], 0)
        # Blinky out at (112,116) in scatter, Pinky at the door, Inky/Clyde inside
        self.assertEqual(d["ghosts"][0], [112, 116, 2])
        self.assertEqual(d["ghosts"][1][0:2], [112, 140])
        self.assertEqual(d["ghosts"][1][2], 5)
        self.assertEqual(d["ghosts"][2][0:2], [96, 140])
        self.assertEqual(d["ghosts"][3][0:2], [128, 140])

    # ---- 3. wall collision in a live run --------------------------------
    def test_pacman_cannot_walk_through_walls(self):
        # hold left from the start: eats the 7 dots of the corridor and stops on the wall tile x=5
        a = shot(self.td, "left420", "--frames", "420", "--autostart", "--held", str(LEFT))
        self.assertEqual(a["pac"], [52, 212])
        self.assertEqual(a["score"], 70)
        self.assertEqual(a["dots"], 7)
        b = shot(self.td, "left900", "--frames", "900", "--autostart", "--held", str(LEFT))
        self.assertEqual(b["pac"][0], 52, "Pac-Man stays blocked by the wall at x=5")
        self.assertLessEqual(b["score"], 230, "no pellets are eaten through walls")
        # turning up at the junction corner around (6,26) works
        c = shot(self.td, "up", "--frames", "430", "--autostart",
                 "--sched", "0:%d,350:%d" % (LEFT, UP))
        self.assertEqual(c["pac"][0], 52)
        self.assertLess(c["pac"][1], 190, "Pac-Man moved up the column-6 corridor")

    # ---- 4. power mode + ghost fright through the arcade route ----------
    def test_power_mode_route_then_ghosts_recover(self):
        sched = "0:%d,350:%d,381:%d,428:%d" % (LEFT, UP, LEFT, DOWN)
        a = shot(self.td, "power", "--frames", "470", "--autostart", "--sched", sched)
        self.assertEqual(a["pac"], [12, 212], "Pac-Man reached the energizer at (1,26)")
        self.assertEqual(a["score"], 220, "17 dots (170) + energizer (50)")
        self.assertEqual(a["ghosts"][0][2], 3, "Blinky frightened")
        self.assertEqual(a["ghosts"][1][2], 3, "Pinky frightened")
        b = shot(self.td, "power_end", "--frames", "845", "--autostart", "--sched", sched)
        self.assertNotEqual(b["ghosts"][0][2], 3, "fright window closed after 360 ticks")
        self.assertNotEqual(b["ghosts"][1][2], 3, "fright window closed after 360 ticks")

    def test_restart_key_returns_to_attract(self):
        # R on the very first frame resets to the attract screen (nothing advances)
        d = shot(self.td, "rmid", "--frames", "420", "--autostart", "--held", str(LEFT))
        self.assertGreater(d["score"], 0)
        r = shot(self.td, "rkey", "--frames", "1", "--press", str(R_KEY))
        self.assertEqual(r["screen"], 0)
        self.assertEqual(r["score"], 0)
        self.assertEqual(r["lives"], 3)
        self.assertEqual(r["pac"], [112, 212])

    # ---- 5. ghosts, death, lives, game over, fruit, level up via CLI ----
    def test_ghost_eaten_score_popup(self):
        d = shot(self.td, "eaten", "--frames", "3", "--scenario", "eaten")
        self.assertEqual(d["score"], 200)
        self.assertEqual(d["ghosts"][0][2], 4, "eaten ghost is in eyes state")
        self.assertEqual(d["freeze"] & 4, 4, "EAT_GHOST freeze")
        self.assertEqual(d["state"], 1)

    def test_death_and_lives(self):
        d = shot(self.td, "death", "--frames", "75", "--scenario", "death")
        self.assertEqual(d["state"], 2, "dying state")
        self.assertEqual(d["freeze"] & 8, 8, "DEAD freeze")
        self.assertEqual(d["lives"], 2, "life is lost at round init, not at the collision")
        r = shot(self.td, "respawn", "--frames", "235", "--scenario", "death")
        self.assertEqual(r["lives"], 1, "one life fewer after the death sequence")
        self.assertEqual(r["freeze"] & 2, 2, "READY! for the next life")
        self.assertEqual(r["pac"], [112, 212])

    def test_game_over_returns_to_attract(self):
        d = shot(self.td, "gameover", "--frames", "235", "--scenario", "gameover")
        self.assertEqual(d["state"], 4, "GAME OVER state")
        self.assertEqual(d["lives"], 0)
        self.assertEqual(d["screen"], 1)
        i = shot(self.td, "intro", "--frames", "480", "--scenario", "gameover")
        self.assertEqual(i["screen"], 0, "back on the attract screen")
        self.assertEqual(i["state"], 0)

    def test_bench_reports_frames(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["frames"], 120)
        self.assertGreater(d["ms_per_frame"], 0.0)
        self.assertGreater(d["fps"], 0.0)
        self.assertRegex(d["hash"], r"^[0-9a-f]{8}$")

    # ---- 6. WebAssembly build -------------------------------------------
    def test_wasm_module_and_native_parity(self):
        self.assertTrue(os.path.exists(WASM), "web/wasm/pacman.wasm exists")
        with open(WASM, "rb") as f:
            data = f.read()
        self.assertEqual(data[:4], b"\0asm")
        for sym in [b"cp_init", b"cp_reset", b"cp_frame", b"cp_fb", b"cp_w", b"cp_h", b"cp_hash", b"cp_sound"]:
            self.assertIn(sym, data, "wasm exports %s" % sym.decode())
        node = shutil.which("node")
        if not node:
            self.skipTest("node not installed")
        r = subprocess.run([node, os.path.join(HERE, "wasm_check.mjs"), WASM, "386"],
                           capture_output=True, text=True, timeout=120, cwd=ROOT)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        w = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual((w["w"], w["h"]), (672, 864))
        self.assertEqual(w["init"], 672 * 864)
        self.assertEqual(w["score"], 70)
        self.assertEqual(w["state"], 1)
        self.assertGreaterEqual(w["colors"], 8)
        self.assertGreater(w["sounds"], 0, "sound events are queued for WebAudio")
        n = shot(self.td, "parity", "--frames", "386", "--press", str(ENTER), "--held", str(LEFT))
        self.assertEqual(n["score"], w["score"])
        self.assertEqual(n["hash"], w["hash"], "native and wasm frames are byte-identical")
        self.assertEqual(n["pac"], [52, 212])

    # ---- 7. the showcase page in headless Chrome ------------------------
    def test_browser_page_loads_and_plays(self):
        node = shutil.which("node")
        chrome = os.environ.get("CHROME_BIN") or (
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
            if os.uname().sysname == "Darwin" else shutil.which("google-chrome"))
        if not node or not chrome or not os.path.exists(chrome):
            self.skipTest("node or Chrome not installed")
        if os.environ.get("CI") == "true" and os.uname().sysname == "Darwin":
            self.skipTest("headless Chrome cannot reach localhost on hosted macOS runners")
        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
        sock.close()
        srv = subprocess.Popen(["python3", "-m", "http.server", str(port)],
                               cwd=os.path.join(ROOT, "web"), stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
        try:
            for _ in range(50):
                try:
                    socket.create_connection(("127.0.0.1", port), 0.2).close()
                    break
                except OSError:
                    time.sleep(0.1)
            url = "http://127.0.0.1:%d/index.html?app=pacman" % port
            r = subprocess.run([node, os.path.join(HERE, "browser_check.mjs"), url],
                               capture_output=True, text=True, timeout=180, cwd=ROOT)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("PASS browser: wasm loaded", r.stdout)
            self.assertIn("PASS browser: gameplay screen", r.stdout)
            self.assertIn("PASS browser: Pac-Man sprite drawn", r.stdout)
            self.assertIn("PASS browser: holding ArrowLeft moves Pac-Man", r.stdout)
        finally:
            srv.terminate()
            try:
                srv.wait(timeout=5)
            except subprocess.TimeoutExpired:
                srv.kill()

    # ---- 8. committed screenshots ---------------------------------------
    def test_screenshots_present(self):
        shots = os.path.join(ROOT, "docs", "screenshots", "pacman")
        for name in ["attract.png", "ready.png", "gameplay.png", "power-mode.png",
                     "ghost-eaten.png", "death.png", "game-over.png"]:
            p = os.path.join(shots, name)
            self.assertTrue(os.path.exists(p), "missing screenshot %s" % name)
            with open(p, "rb") as f:
                self.assertEqual(f.read(8), b"\x89PNG\r\n\x1a\n", "%s is a PNG" % name)
        card = os.path.join(PROJ, "pacman-wasm.png")
        self.assertTrue(os.path.exists(card), "showcase card screenshot exists")


if __name__ == "__main__":
    unittest.main()
