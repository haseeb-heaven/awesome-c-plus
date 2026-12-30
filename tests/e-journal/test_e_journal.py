"""End-to-end tests for e-journal — Modern C+ port of the Goose journal app.

Headless (SDL_VIDEO_DRIVER=dummy):
  * --selftest covers the model, tag normalisation, search, UTC dates,
    atomic JSON save/load, corrupt-JSON rejection and the undo editor
  * --script drives real clicks/typing through the UI loop
  * --shot writes real PNG frames checked for theme colours/layout
"""
import json
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "e-journal")
BIN = os.path.join(PROJ, "bin", "e-journal")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=180, cwd=None):
    ensure_built()
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy")
    return subprocess.run([BIN] + args, capture_output=True, text=True,
                          timeout=timeout, cwd=cwd or ROOT, env=env)


def read_png_header(path):
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h = struct.unpack(">II", data[16:24])
    return w, h


def png_rgb(path):
    import zlib
    with open(path, "rb") as fh:
        data = fh.read()
    pos = 8
    w = h = ctype = 0
    idat = b""
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, bitd, ctype = struct.unpack(">IIBB", body[:10])
        elif typ == b"IDAT":
            idat += body
        elif typ == b"IEND":
            break
        pos += 12 + ln
    raw = zlib.decompress(idat)
    bpp = 3 if ctype == 2 else 4
    stride = w * bpp
    out = bytearray(w * h * 3)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        if ft == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 255
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 255
        elif ft == 3:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 255
        elif ft == 4:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        for x in range(w):
            out[(y * w + x) * 3:(y * w + x) * 3 + 3] = line[x * bpp:x * bpp + 3]
        prev = line
    return w, h, bytes(out)


def state_from_output(out):
    states = [json.loads(l[6:]) for l in out.splitlines() if l.startswith("STATE ")]
    if not states:
        raise AssertionError("no STATE line in:\n" + out)
    return states


# ---- 1020x660 layout constants mirrored from main.cp ----
PAD_X, PAD_Y, GAP = 12.0, 10.0, 8.0
WIN_W = 1020 - 2 * PAD_X
TOP_Y = PAD_Y
TOP_H = 34.0
RATIOS = [0.18, 0.095, 0.095, 0.075, 0.085, 0.085, 0.085, 0.095, 0.205]


def top_x(i):
    return PAD_X + sum(RATIOS[:i]) * WIN_W


def top_center(i, shrink=True):
    w = RATIOS[i] * WIN_W - (GAP if shrink else 0.0)
    return (top_x(i) + w / 2.0, TOP_Y + TOP_H / 2.0)


JOURNAL_BTN = top_center(1)
SETTINGS_BTN = top_center(2)
THEME_BTN = {name: top_center(4 + i) for i, name in enumerate(["Warm", "Dark", "Slate", "Forest"])}
NEW_ENTRY = top_center(8, shrink=False)

PANE_Y = TOP_Y + TOP_H + GAP
CONTENT_H = (660 - 2 * PAD_Y) - (PANE_Y - PAD_Y)
PANE_H = CONTENT_H - 24.0 - GAP - 6.0
LEFT_W = (WIN_W - GAP) * 0.35
RIGHT_X = PAD_X + LEFT_W + GAP
RIGHT_W = (WIN_W - GAP) - LEFT_W
SX, SW = PAD_X + 10.0, LEFT_W - 20.0
EX, EW = RIGHT_X + 10.0, RIGHT_W - 20.0

SEARCH_FIELD = (SX + 40, PANE_Y + 10 + 22 + 15)
PILL_W = (SW - 2 * GAP) / 3.0


def pill_center(idx):
    row, col = divmod(idx, 3)
    return (SX + col * (PILL_W + GAP) + PILL_W / 2.0, PANE_Y + 10 + 22 + 30 + GAP + row * (26 + GAP) + 13)


ENTRY_TOP = PANE_Y + 10 + 22 + 30 + GAP + 2 * (26 + GAP) + 2 + 20


def entry_center(i):
    return (SX + SW / 2.0, ENTRY_TOP + i * (42 + GAP) + 21)


EY0 = PANE_Y + 10
TITLE_FIELD = (EX + EW * 0.12 + (EW * 0.88) / 2.0, EY0 + 16)
TAGS_FIELD = (EX + EW * 0.12 + (EW * 0.88) / 2.0, EY0 + 32 + GAP + 15)
BODY_Y = EY0 + 32 + GAP + 30 + GAP + 22 + GAP
BODY_H = (PANE_Y + PANE_H - 10) - 34 - GAP - BODY_Y
BODY_FIELD = (EX + EW / 2.0, BODY_Y + BODY_H / 2.0)
ACTION_Y = PANE_Y + PANE_H - 10 - 34 + 17
ACT_W = (EW - 3 * GAP) / 4.0
SAVE_BTN = (EX + ACT_W / 2.0, ACTION_Y)
DUP_BTN = (EX + (ACT_W + GAP) + ACT_W / 2.0, ACTION_Y)
DEL_BTN = (EX + 2 * (ACT_W + GAP) + ACT_W / 2.0, ACTION_Y)
CANCEL_BTN = (EX + 3 * (ACT_W + GAP) + ACT_W / 2.0, ACTION_Y)


class EJournalTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_script(self, lines, extra=None, cwd=None):
        with tempfile.TemporaryDirectory() as tmp:
            sp = os.path.join(tmp, "s.cui")
            with open(sp, "w") as f:
                f.write("\n".join(lines) + "\n")
            r = run(["--script", sp] + (extra or []), cwd=cwd)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (22 checks, 22 passed, 0 failed)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)

    def test_help_lists_flags(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ("--selftest", "--demo", "--db", "--theme", "--frames", "--shot", "--script", "--bench"):
            self.assertIn(flag, r.stdout)

    def test_demo_screenshot_theme_colors(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "j.png")
            r = run(["--demo", "--frames", "3", "--shot", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("1020x660", r.stdout)
            w, h = read_png_header(out)
            self.assertEqual((w, h), (1020, 660))
            w2, h2, rgb = png_rgb(out)
            px = lambda x, y: rgb[(y * w2 + x) * 3:(y * w2 + x) * 3 + 3]
            # warm theme: cream background and sidebar panel
            r_, g_, b_ = px(1000, 650)
            self.assertEqual((r_, g_, b_), (246, 241, 231))
            r_, g_, b_ = px(30, 400)
            self.assertTrue(230 <= r_ <= 250 and 215 <= g_ <= 240 and 200 <= b_ <= 230, (r_, g_, b_))
            # accent "+ New Entry" button is rust orange
            r_, g_, b_ = px(int(NEW_ENTRY[0]) - 60, int(NEW_ENTRY[1]))
            self.assertTrue(r_ > 120 and r_ > g_ + 30, (r_, g_, b_))
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 101))
            self.assertGreater(len(colours), 15)

    def test_theme_switch_clicks(self):
        clicks = []
        for name in ["Dark", "Slate", "Forest", "Warm"]:
            x, y = THEME_BTN[name]
            clicks += [f"click {x} {y}", "wait 1", "run state"]
        r = self.run_script(clicks, extra=["--demo"])
        themes = [s["theme"] for s in state_from_output(r.stdout)]
        self.assertEqual(themes, ["dark", "slate", "forest", "warm"])

    def test_theme_switch_changes_pixels(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "dark.png")
            x, y = THEME_BTN["Dark"]
            r = self.run_script([f"click {x} {y}", "wait 1", f"shot {out}"], extra=["--demo"])
            w2, h2, rgb = png_rgb(out)
            r_, g_, b_ = rgb[(650 * w2 + 1000) * 3:(650 * w2 + 1000) * 3 + 3]
            self.assertEqual((r_, g_, b_), (21, 20, 25))

    def test_open_entry_and_filter_search(self):
        lines = [
            f"click {SEARCH_FIELD[0]} {SEARCH_FIELD[1]}", 'type "Cedar"', "wait 2", "run state",
            "key backspace", "key backspace", "key backspace", "key backspace", "key backspace",
            "wait 1", "run state",
        ]
        r = self.run_script(lines, extra=["--demo"])
        states = state_from_output(r.stdout)
        self.assertEqual(states[0]["visible"], 1)
        self.assertEqual(states[1]["visible"], 4)

    def test_tag_pill_filter(self):
        all_x, all_y = pill_center(0)
        goose_x, goose_y = pill_center(2)
        r = self.run_script([
            f"click {goose_x} {goose_y}", "wait 1", "run state",
            f"click {all_x} {all_y}", "wait 1", "run state",
        ], extra=["--demo"])
        states = state_from_output(r.stdout)
        self.assertEqual(states[0]["filter_tag"], "goose")
        self.assertEqual(states[0]["visible"], 1)
        self.assertEqual(states[1]["filter_tag"], "")
        self.assertEqual(states[1]["visible"], 4)

    def test_select_entry_loads_editor(self):
        x, y = entry_center(1)
        r = self.run_script([f"click {x} {y}", "wait 2", "run state"], extra=["--demo"])
        st = state_from_output(r.stdout)[0]
        self.assertEqual(st["selected"], 3)
        self.assertEqual(st["title"], "Ridge Trail & Cedar Creek")
        self.assertFalse(st["dirty"])

    def test_new_entry_save_persists_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "journal.json")
            nr = NEW_ENTRY
            tx, ty = TITLE_FIELD
            gx, gy = TAGS_FIELD
            bx, by = BODY_FIELD
            sx, sy = SAVE_BTN
            lines = [
                f"click {nr[0]} {nr[1]}", "wait 1", "run state",
                f"click {tx} {ty}", 'type "My New Entry"',
                f"click {gx} {gy}", 'type "alpha, beta, alpha"',
                f"click {bx} {by}", 'type "First line"', "key enter", 'type "Second line"',
                "wait 1", "run state",
                f"click {sx} {sy}", "wait 2", "run state",
            ]
            r = self.run_script(lines, extra=["--db", db])
            states = state_from_output(r.stdout)
            self.assertEqual(states[0]["selected"], -1)
            self.assertEqual(states[1]["title"], "My New Entry")
            self.assertTrue(states[1]["dirty"])
            saved = states[2]
            self.assertEqual(saved["entries"], 5)
            self.assertEqual(saved["selected"], 5)
            self.assertFalse(saved["dirty"])
            self.assertEqual(saved["notice"], "Saved to local journal.")
            with open(db) as fh:
                data = json.load(fh)
            self.assertEqual(data["theme"], "warm")
            self.assertEqual(data["next_id"], 6)
            self.assertEqual(len(data["entries"]), 5)
            first = data["entries"][0]
            self.assertEqual(first["id"], 5)
            self.assertEqual(first["title"], "My New Entry")
            self.assertEqual(first["tags"], "alpha, beta")
            self.assertEqual(first["body"], "First line\nSecond line")
            self.assertEqual(first["revision"], 1)
            self.assertGreater(first["created_at"], 1700000000)

    def test_save_requires_title(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "journal.json")
            nr = NEW_ENTRY
            sx, sy = SAVE_BTN
            r = self.run_script([
                f"click {nr[0]} {nr[1]}", "wait 1",
                f"click {sx} {sy}", "wait 2", "run state",
            ], extra=["--db", db])
            st = state_from_output(r.stdout)[0]
            self.assertEqual(st["entries"], 4)
            self.assertEqual(st["notice"], "Add a title before saving this entry.")
            self.assertFalse(os.path.exists(db))

    def test_edit_existing_save_updates_revision(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "journal.json")
            baseline = run(["--demo", "--db", db, "--frames", "1"]).returncode
            self.assertEqual(baseline, 0)
            # create a real db first by launching with an empty path (seeds demo)
            tx, ty = TITLE_FIELD
            sx, sy = SAVE_BTN
            lines = [
                # Clicking a text field places the caret by glyph width, which
                # differs between host fonts; move it to the end so the typing
                # appends deterministically on every platform.
                f"click {tx} {ty}", "key end", "type  Revised", "wait 1", "run state",
                f"click {sx} {sy}", "wait 2", "run state",
            ]
            r = self.run_script(lines, extra=["--db", db])
            states = state_from_output(r.stdout)
            self.assertTrue(states[0]["dirty"])
            self.assertTrue(states[0]["title"].endswith("Revised"))
            self.assertFalse(states[1]["dirty"])
            with open(db) as fh:
                data = json.load(fh)
            e = data["entries"][0]
            self.assertTrue(e["title"].endswith("Revised"))
            self.assertEqual(e["revision"], 4)
            self.assertEqual(e["id"], 4)

    def test_duplicate_and_confirmed_delete(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "journal.json")
            dx, dy = DUP_BTN
            delx, dely = DEL_BTN
            cx, cy = CANCEL_BTN
            r = self.run_script([
                f"click {dx} {dy}", "wait 2", "run state",
                f"click {delx} {dely}", "wait 1", "run state",
                f"click {cx} {cy}", "wait 1", "run state",
                f"click {delx} {dely}", "wait 1",
                f"click {delx} {dely}", "wait 2", "run state",
            ], extra=["--db", db])
            states = state_from_output(r.stdout)
            self.assertEqual(states[0]["entries"], 5)
            self.assertTrue(states[0]["title"].endswith("(Copy)"))
            self.assertEqual(states[1]["entries"], 5)
            self.assertEqual(states[2]["entries"], 5)
            self.assertEqual(states[3]["entries"], 4)
            self.assertEqual(states[3]["notice"], "Entry deleted.")
            with open(db) as fh:
                data = json.load(fh)
            self.assertEqual(len(data["entries"]), 4)

    def test_settings_export_and_import_backup(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "journal.json")
            settings_x, settings_y = SETTINGS_BTN
            journal_x, journal_y = JOURNAL_BTN
            # settings view coordinates
            sx = PAD_X + 12.0
            sw = WIN_W - 24.0
            bw = (sw - 3 * GAP) / 4.0
            theme_forest = (sx + 3 * (bw + GAP) + bw / 2.0, PANE_Y + 12 + 28 + GAP + 24 + GAP + 18)
            exp_y = PANE_Y + 12 + 28 + GAP + 24 + GAP + 36 + GAP + 18
            bw2 = (sw - GAP) / 2.0
            export_btn = (sx + bw2 / 2.0, exp_y)
            import_btn = (sx + bw2 + GAP + bw2 / 2.0, exp_y)
            lines = [
                f"click {settings_x} {settings_y}", "wait 1", "run state",
                f"click {theme_forest[0]} {theme_forest[1]}", "wait 1", "run state",
                f"click {export_btn[0]} {export_btn[1]}", "wait 2", "run state",
            ]
            r = self.run_script(lines, extra=["--db", db], cwd=tmp)
            states = state_from_output(r.stdout)
            self.assertEqual(states[0]["view"], "settings")
            self.assertEqual(states[1]["theme"], "forest")
            self.assertEqual(states[2]["notice"], "Exported backup to e_journal_backup.json")
            backup = os.path.join(tmp, "e_journal_backup.json")
            self.assertTrue(os.path.exists(backup))
            with open(backup) as fh:
                bdata = json.load(fh)
            self.assertEqual(len(bdata["entries"]), 4)
            self.assertEqual(bdata["theme"], "forest")
            # delete one entry then import the backup back
            delx, dely = DEL_BTN
            r = self.run_script([
                f"click {journal_x} {journal_y}", "wait 1",
                f"click {delx} {dely}", "wait 1", f"click {delx} {dely}", "wait 2", "run state",
                f"click {settings_x} {settings_y}", "wait 1",
                f"click {import_btn[0]} {import_btn[1]}", "wait 2", "run state",
            ], extra=["--db", db], cwd=tmp)
            states = state_from_output(r.stdout)
            self.assertEqual(states[0]["entries"], 3)
            self.assertEqual(states[1]["entries"], 4)
            self.assertEqual(states[1]["notice"], "Imported 4 entries from backup.")

    def test_scripted_screenshot_after_new_entry(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "new.png")
            nr = NEW_ENTRY
            tx, ty = TITLE_FIELD
            r = self.run_script([
                f"click {nr[0]} {nr[1]}", "wait 1",
                f"click {tx} {ty}", 'type "Draft Title"', "wait 2", "run state",
                f"shot {out}",
            ], extra=["--demo"])
            self.assertEqual(r.returncode, 0, r.stderr)
            w, h = read_png_header(out)
            self.assertEqual((w, h), (1020, 660))
            st = state_from_output(r.stdout)
            self.assertEqual(st[0]["title"], "Draft Title")
            self.assertTrue(st[0]["dirty"])

    def test_bench_json(self):
        r = run(["--demo", "--bench", "40"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 40)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 1.0)

    def test_dist_binary_exists(self):
        if os.uname().sysname == "Darwin" and os.uname().machine == "arm64":
            self.assertTrue(os.path.exists(os.path.join(PROJ, "dist", "e-journal-macos-arm64")))


if __name__ == "__main__":
    unittest.main()
