#!/usr/bin/env python3
"""End-to-end tests for macos-computer-use (ai-agents/macos-computer-use).

Drives the real release binary against a non-destructive target: a scratch
TextEdit document opened from a temp file. Verifies window listing, screen and
window screenshots, clipboard round-trip, mouse move/click, unicode typing,
key combos, scroll and the permission error paths.

    python3 tests/macos-computer-use/test_macos_computer_use.py -v
"""
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CANDIDATES = [
    ROOT / "ai-agents" / "macos-computer-use" / "bin" / "macos-computer-use",
    ROOT / "dist" / "macos-computer-use" / "macos-computer-use-macos-arm64",
]
MCU = next((p for p in CANDIDATES if p.exists()), CANDIDATES[0])


def png_size(path):
    data = pathlib.Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h = struct.unpack(">II", data[16:24])
    return w, h


def run(args, env=None, check=False, timeout=20):
    e = dict(os.environ)
    if env:
        e.update(env)
    r = subprocess.run([str(MCU)] + args, capture_output=True, text=True, env=e, timeout=timeout)
    if check and r.returncode != 0:
        raise AssertionError(f"{args} failed rc={r.returncode}\nstdout={r.stdout}\nstderr={r.stderr}")
    return r


def windows_json():
    r = run(["windows", "--json", "--limit", "100"], check=True)
    return json.loads(r.stdout)


class MacosComputerUseTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.scratch = pathlib.Path(cls.tmp.name) / "mcu-e2e-scratch.txt"
        cls.scratch.write_text("initial line\n", encoding="utf-8")
        perms = json.loads(run(["permissions", "--json"]).stdout)
        cls.perms = perms
        cls.launched = False
        if perms.get("accessibility") and perms.get("screen_recording"):
            subprocess.run(["open", "-a", "TextEdit", str(cls.scratch)], check=False)
            cls.launched = True
            deadline = time.time() + 15
            wins = []
            while time.time() < deadline:
                wins = [w for w in windows_json() if w["app"] == "TextEdit" and cls.scratch.name in w["title"]]
                if wins:
                    break
                # Activating brings the app's Space forward; OnScreenOnly may hide it otherwise.
                run(["activate", "TextEdit"])
                time.sleep(0.5)
            if wins:
                run(["activate", str(wins[0]["pid"])])
            time.sleep(0.6)

    @classmethod
    def tearDownClass(cls):
        if cls.launched and cls.perms.get("accessibility"):
            # Close the scratch document window (already saved) without touching the file.
            try:
                wins = [w for w in windows_json() if w["app"] == "TextEdit" and cls.scratch.name in w["title"]]
                if wins:
                    run(["activate", str(wins[0]["pid"])])
                    run(["key", "cmd+w"])
                    time.sleep(0.3)
            except Exception:
                pass
        cls.tmp.cleanup()

    def require_perms(self):
        if not (self.perms.get("accessibility") and self.perms.get("screen_recording")):
            self.skipTest(f"permissions missing: {self.perms}")

    def textedit_window(self):
        # A window on another Space reports negative x until its app/Space is
        # activated; keep activating until the window is on the active display.
        def find():
            return [w for w in windows_json() if w["app"] == "TextEdit" and self.scratch.name in w["title"]]
        wins = []
        for _ in range(12):
            wins = find()
            if wins and wins[0]["x"] >= 0:
                return wins[0]
            target = str(wins[0]["pid"]) if wins else "TextEdit"
            run(["activate", target])
            time.sleep(0.5)
        self.assertTrue(wins, "TextEdit scratch window not found")
        self.assertGreaterEqual(wins[0]["x"], 0, "TextEdit window is on another Space and cannot be clicked")
        return wins[0]

    def activate_scratch(self):
        win = self.textedit_window()
        run(["activate", str(win["pid"])], check=True)
        time.sleep(0.4)
        return self.textedit_window()

    # -- basics ---------------------------------------------------------
    def test_version_and_help(self):
        r = run(["version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("macos-computer-use", r.stdout)
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for token in ["windows", "screenshot", "click", "type", "key", "scroll", "clipboard"]:
            self.assertIn(token, r.stdout)

    def test_usage_errors(self):
        self.assertEqual(run([]).returncode, 2)
        self.assertEqual(run(["bogus-command"]).returncode, 2)
        r = run(["click", "10"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("usage", r.stderr)
        r = run(["screenshot"])
        self.assertEqual(r.returncode, 2)

    def test_version_flag(self):
        r = run(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("0.1.0", r.stdout)

    # -- permissions -----------------------------------------------------
    def test_permissions_json_shape(self):
        r = run(["permissions", "--json"])
        p = json.loads(r.stdout)
        self.assertEqual(set(p.keys()), {"accessibility", "screen_recording"})
        self.assertIsInstance(p["accessibility"], bool)
        self.assertEqual(r.returncode, 0 if all(p.values()) else 1)
        text = run(["permissions"]).stdout
        self.assertIn("accessibility:", text)
        self.assertIn("screen-recording:", text)

    def test_forced_missing_permissions_error_paths(self):
        env = {"MCU_FORCE_NO_PERMISSIONS": "1"}
        r = run(["permissions", "--json"], env=env)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(json.loads(r.stdout), {"accessibility": False, "screen_recording": False})
        r = run(["screenshot", str(pathlib.Path(self.tmp.name) / "nope.png")], env=env)
        self.assertEqual(r.returncode, 3)
        self.assertIn("screen recording permission is missing", r.stderr)
        self.assertIn("Privacy & Security", r.stderr)
        r = run(["click", "5", "5"], env=env)
        self.assertEqual(r.returncode, 4)
        self.assertIn("accessibility permission is missing", r.stderr)
        r = run(["type", "hi"], env=env)
        self.assertEqual(r.returncode, 4)
        r = run(["windows"], env=env)
        self.assertEqual(r.returncode, 3)

    # -- windows ---------------------------------------------------------
    def test_windows_text_and_json(self):
        self.require_perms()
        r = run(["windows", "--limit", "50"], check=True)
        self.assertIn("TextEdit", r.stdout)
        self.assertIn("id", r.stdout.splitlines()[0])
        wins = windows_json()
        self.assertGreater(len(wins), 0)
        for w in wins:
            self.assertTrue({"id", "pid", "app", "title", "x", "y", "w", "h"} <= set(w.keys()))
            self.assertGreater(w["w"], 0)
            self.assertGreater(w["h"], 0)
        self.assertIn("Menubar", r.stdout)

    def test_windows_limit_option(self):
        self.require_perms()
        wins = json.loads(run(["windows", "--json", "--limit", "1"], check=True).stdout)
        self.assertEqual(len(wins), 1)

    # -- screenshots -----------------------------------------------------
    def test_screenshot_full_display(self):
        self.require_perms()
        out = pathlib.Path(self.tmp.name) / "full.png"
        r = run(["screenshot", str(out)], check=True)
        self.assertIn("saved", r.stdout)
        w, h = png_size(out)
        self.assertGreaterEqual(w, 1000)
        self.assertGreaterEqual(h, 600)

    def test_screenshot_window(self):
        self.require_perms()
        win = self.textedit_window()
        out = pathlib.Path(self.tmp.name) / "window.png"
        run(["screenshot", str(out), "--window", str(win["id"])], check=True)
        w, h = png_size(out)
        self.assertGreater(w, 100)
        self.assertGreater(h, 80)

    # -- clipboard -------------------------------------------------------
    def test_clipboard_roundtrip(self):
        marker = "mcu-clipboard \u2713 " + str(os.getpid())
        run(["clipboard", "set", marker], check=True)
        r = run(["clipboard", "get"], check=True)
        self.assertEqual(r.stdout.rstrip("\n"), marker)
        pb = subprocess.run(["pbpaste"], capture_output=True, text=True)
        self.assertEqual(pb.stdout.strip(), marker)

    # -- pointer + input -------------------------------------------------
    def test_move_and_scroll_commands(self):
        self.require_perms()
        r = run(["move", "400", "400"], check=True)
        self.assertIn("moved to 400,400", r.stdout)
        r = run(["scroll", "2", "--at", "400", "400"], check=True)
        self.assertIn("scrolled 2 lines", r.stdout)
        r = run(["scroll", "-2"])
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_key_unknown_name_fails(self):
        self.require_perms()
        r = run(["key", "definitely-not-a-key"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("unknown key", r.stderr)

    def test_click_type_key_and_save_end_to_end(self):
        self.require_perms()
        win = self.activate_scratch()
        cx = int(win["x"] + win["w"] / 2)
        cy = int(win["y"] + win["h"] / 2)
        # Click into the document body.
        r = run(["click", str(cx), str(cy)], check=True)
        self.assertIn("clicked", r.stdout)
        time.sleep(0.3)
        # Move to end of document, add a new line, type two markers.
        run(["key", "cmd+down"], check=True)
        run(["key", "return"], check=True)
        marker1 = f"mcu-e2e-marker-one-{os.getpid()}"
        marker2 = "mcu-e2e-marker-two unicode \u2713"
        r = run(["type", marker1], check=True)
        self.assertIn(f"typed {len(marker1)} chars", r.stdout)
        run(["key", "return"], check=True)
        run(["type", marker2], check=True)
        time.sleep(0.4)
        run(["key", "cmd+s"], check=True)
        deadline = time.time() + 5
        text = ""
        while time.time() < deadline:
            text = self.scratch.read_text(encoding="utf-8")
            if marker1.lower() in text.lower() and "two unicode" in text.lower() and "\u2713" in text:
                break
            time.sleep(0.25)
        self.assertIn("initial line", text.lower())
        # TextEdit auto-capitalizes line starts, so compare case-insensitively.
        self.assertIn(marker1.lower(), text.lower())
        self.assertIn("two unicode", text.lower())
        self.assertIn("\u2713", text)

    def test_activate_known_app(self):
        self.require_perms()
        win = self.textedit_window()
        r = run(["activate", str(win["pid"])], check=True)
        self.assertIn("activated", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
