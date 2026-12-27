#!/usr/bin/env python3
"""End-to-end tests for macos-computer-use (apps/macos-computer-use).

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
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop
if sys.platform != "darwin":
    raise unittest.SkipTest("macos-computer-use is macOS-only")

ROOT = pathlib.Path(__file__).resolve().parents[2]
CANDIDATES = [
    ROOT / "apps" / "macos-computer-use" / "bin" / "macos-computer-use",
    ROOT / "apps" / "macos-computer-use" / "dist" / "macos-computer-use-macos-arm64",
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
        skip_if_locked(self)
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
        skip_if_locked(self)
        self.require_perms()
        wins = json.loads(run(["windows", "--json", "--limit", "1"], check=True).stdout)
        self.assertEqual(len(wins), 1)

    # -- screenshots -----------------------------------------------------
    def test_screenshot_full_display(self):
        skip_if_locked(self)
        self.require_perms()
        out = pathlib.Path(self.tmp.name) / "full.png"
        r = run(["screenshot", str(out)], check=True)
        self.assertIn("saved", r.stdout)
        w, h = png_size(out)
        self.assertGreaterEqual(w, 1000)
        self.assertGreaterEqual(h, 600)

    def test_screenshot_window(self):
        skip_if_locked(self)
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
        skip_if_locked(self)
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
        skip_if_locked(self)
        if os.environ.get("CI") == "true":
            self.skipTest("input injection needs Accessibility permission granted to the runner")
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
        skip_if_locked(self)
        self.require_perms()
        win = self.textedit_window()
        r = run(["activate", str(win["pid"])], check=True)
        self.assertIn("activated", r.stdout)


class ComputerUseAgentToolTests(unittest.TestCase):
    """The agent tool surface modelled on robzilla1738/blood-computer-use."""

    def run_cu(self, args, stdin=None, timeout=30):
        return subprocess.run([str(MCU)] + args, input=stdin, text=True, capture_output=True, timeout=timeout)

    def test_tools_json_full_and_read_modes(self):
        r = self.run_cu(["tools", "--mode", "full"])
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertIn("guide", data)
        names = [t["name"] for t in data["tools"]]
        self.assertEqual(names, ["windows", "open", "view", "act", "look", "script"])
        for t in data["tools"]:
            self.assertEqual(t["inputSchema"]["type"], "object")
            self.assertIn("readOnlyHint", t["annotations"])
        r = self.run_cu(["tools", "--mode", "read"])
        names_read = [t["name"] for t in json.loads(r.stdout)["tools"]]
        self.assertEqual(names_read, ["windows", "view", "look"])

    def test_call_windows_and_find(self):
        r = self.run_cu(["call", "windows"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue("w" in r.stdout or "No windows" in r.stdout)
        r = self.run_cu(["call", "windows", '{"find": "Safari"}'])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("apps:", r.stdout)
        self.assertIn("Safari.app", r.stdout)

    def test_call_script_and_read_mode_blocks_mutations(self):
        r = self.run_cu(["call", "script", '{"code": "return 6 * 7"}'])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("42", r.stdout)
        r = self.run_cu(["call", "script", '{"code": "return 1"}', "--mode", "read"])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("mode read", r.stderr)

    def test_run_jsonl_roundtrip(self):
        lines = '{"tool": "windows"}\n{"tool": "view", "given": {"window": "no-such-window-xyz"}}\n'
        r = self.run_cu(["run", "--mode", "full"], stdin=lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        answers = [json.loads(l) for l in r.stdout.splitlines() if l.strip()]
        self.assertEqual(len(answers), 2)
        self.assertFalse(answers[0]["refused"])
        self.assertIn("text", answers[0])
        self.assertTrue(answers[1]["refused"])

    def test_mcp_initialize_list_and_call(self):
        msgs = "\n".join([
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}),
            json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
            json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}),
            json.dumps({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                        "params": {"name": "script", "arguments": {"code": "return 3 * 14"}}}),
        ]) + "\n"
        r = self.run_cu(["mcp", "--mode", "full"], stdin=msgs)
        self.assertEqual(r.returncode, 0, r.stderr)
        answers = [json.loads(l) for l in r.stdout.splitlines() if l.strip()]
        self.assertEqual(len(answers), 3)
        self.assertEqual(answers[0]["result"]["serverInfo"]["name"], "macos-computer-use")
        names = [t["name"] for t in answers[1]["result"]["tools"]]
        self.assertIn("act", names)
        self.assertIn("42", answers[2]["result"]["content"][0]["text"])
        self.assertFalse(answers[2]["result"]["isError"])

    def test_view_returns_refs_when_accessibility_is_granted(self):
        perms = self.run_cu(["permissions", "--json"])
        state = json.loads(perms.stdout)
        if not state.get("accessibility"):
            self.skipTest("accessibility permission not granted to this terminal")
        r = self.run_cu(["view", "--window", "Finder"])
        if r.returncode != 0:
            self.skipTest("Finder is not exposing an accessibility tree in this session")
        self.assertIn("[ref=e1]", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
