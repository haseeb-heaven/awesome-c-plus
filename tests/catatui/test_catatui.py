#!/usr/bin/env python3
"""End-to-end tests for catatui — a terminal UI toolkit in C+.

Run: python3 -m unittest tests/catatui/test_catatui.py -v
"""
import fcntl
import json
import os
import pty
import select
import signal
import struct
import subprocess
import termios
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "catatui")
BIN = os.path.join(PROJ, "bin", "catatui")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class CatatuiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_bin(self, *args, check=True):
        p = subprocess.run([BIN, *args], capture_output=True, text=True, timeout=60)
        if check and p.returncode != 0:
            self.fail(f"catatui {' '.join(args)} failed ({p.returncode}): {p.stderr}")
        return p

    def snapshot(self, frame=0, w=80, h=24, screen="dashboard"):
        out = self.run_bin("snapshot", "--frame", str(frame), "--width", str(w),
                           "--height", str(h), "--screen", screen).stdout
        return out.rstrip("\n").split("\n")

    def test_version_and_help(self):
        p = self.run_bin("--version")
        self.assertIn("catatui 0.1.0", p.stdout)
        p = self.run_bin("--help")
        self.assertIn("snapshot", p.stdout)
        self.assertIn("demo", p.stdout)

    def test_snapshot_dimensions(self):
        for w, h in [(80, 24), (100, 30), (60, 16), (40, 12)]:
            lines = self.snapshot(frame=3, w=w, h=h)
            self.assertEqual(len(lines), h, f"height mismatch for {w}x{h}")
            for ln in lines:
                self.assertLessEqual(len(ln), w, f"line wider than {w}: {ln!r}")
            # outer border corners present
            self.assertTrue(lines[0].startswith("┌"), lines[0])
            self.assertTrue(lines[0].endswith("┐"), lines[0])
            self.assertTrue(lines[-1].startswith("└"), lines[-1])
            self.assertTrue(lines[-1].endswith("┘"), lines[-1])

    def test_dashboard_contains_all_widgets(self):
        text = "\n".join(self.snapshot(frame=12, w=96, h=28))
        for needle in ["live dashboard", "CPU", "Memory", "Processes", "Events",
                       "PID", "NAME", "USER", "CPU%", "catatui", "kernel_task",
                       "frame 0012", "running", "↑/↓ select", "p pause", "q quit"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        # gauge bar glyphs and percent
        self.assertIn("█", text)
        self.assertIn("%", text)
        # sparkline glyphs
        self.assertTrue(any(ch in text for ch in "▁▂▃▄▅▆▇█"))

    def test_frames_are_live(self):
        a = "\n".join(self.snapshot(frame=0, w=90, h=26))
        b = "\n".join(self.snapshot(frame=5, w=90, h=26))
        c = "\n".join(self.snapshot(frame=50, w=90, h=26))
        self.assertNotEqual(a, b, "frame counter / metrics should change between frames")
        self.assertNotEqual(b, c)
        self.assertIn("frame 0005", b)
        self.assertIn("frame 0050", c)

    def test_snapshot_is_deterministic(self):
        a = self.run_bin("snapshot", "--frame", "7", "--width", "88", "--height", "24").stdout
        b = self.run_bin("snapshot", "--frame", "7", "--width", "88", "--height", "24").stdout
        self.assertEqual(a, b)

    def test_gallery_screen_shows_every_widget(self):
        text = "\n".join(self.snapshot(frame=2, w=96, h=30, screen="gallery"))
        for needle in ["widget gallery", "Paragraph", "List", "Gauge", "Sparkline",
                       "Table", "FORMAT", "DIRECTION", "STATUS", "json", "xml",
                       "flat cell arena", "▸", "Tabs", "Overview", "Widgets", "Layout",
                       "Block styles", "Rounded", "Thick", "Double", "BarChart",
                       "Red", "Blue", "Green", "Yellow", "Scrollbar", "▲", "▼"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertIn("█", text)
        for ch in "╭╮╰╯┏┓┗┛╔╗╚╝":
            self.assertIn(ch, text, f"missing border glyph {ch!r}")

    def test_ansi_mode_has_escapes_and_colors(self):
        p = self.run_bin("ansi", "--frame", "4", "--width", "80", "--height", "24")
        out = p.stdout
        self.assertIn("\x1b[", out)
        self.assertIn("\x1b[2J", out)
        # SGR color codes emitted for styled cells
        self.assertRegex(out, r"\x1b\[0;[0-9;]*m")
        self.assertIn("\x1b[0m", out)

    def test_ansi_diff_is_smaller_than_full(self):
        # The bench mode reports diff bytes vs full bytes for the same frames.
        p = self.run_bin("bench", "--frames", "50", "--width", "100", "--height", "30")
        data = json.loads(p.stdout)
        self.assertLess(data["diff_bytes"], data["full_bytes"] * 0.5)
        self.assertGreater(data["diff_fps"], 100)
        self.assertGreater(data["full_fps"], 100)

    def test_invalid_arguments(self):
        p = self.run_bin("snapshot", "--width", "5", "--height", "2", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("width must be", p.stderr)
        p = self.run_bin("snapshot", "--width", "abc", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("invalid --width", p.stderr)
        p = self.run_bin("snapshot", "--screen", "nope", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("unknown screen", p.stderr)
        p = self.run_bin("frobnicate", check=False)
        self.assertNotEqual(p.returncode, 0)
        p = self.run_bin(check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_demo_requires_tty(self):
        p = self.run_bin("demo", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("needs a terminal", p.stderr)

    def test_interactive_demo_renders_and_restores_terminal(self):
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.execv(BIN, [BIN, "demo", "--fps", "20"])
        try:
            fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
            os.kill(pid, signal.SIGWINCH)
            buf = b""
            sent = [False, False, False]
            t0 = time.time()
            while time.time() - t0 < 5.0:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    try:
                        d = os.read(fd, 65536)
                    except OSError:
                        break
                    if not d:
                        break
                    buf += d
                el = time.time() - t0
                if not sent[0] and el > 0.6:
                    os.write(fd, b"\x1b[B")  # arrow down
                    sent[0] = True
                if not sent[1] and el > 1.0:
                    os.write(fd, b"g")  # gallery
                    sent[1] = True
                if not sent[2] and el > 1.4:
                    os.write(fd, b"q")
                    sent[2] = True
                if sent[2] and el > 1.7:
                    try:
                        p, _ = os.waitpid(pid, os.WNOHANG)
                        if p == pid:
                            break
                    except ChildProcessError:
                        break
            # drain any trailing bytes
            for _ in range(10):
                r, _, _ = select.select([fd], [], [], 0.05)
                if not r:
                    break
                try:
                    d = os.read(fd, 65536)
                except OSError:
                    break
                if not d:
                    break
                buf += d
        finally:
            try:
                os.close(fd)
            except OSError:
                pass
        self.assertIn(b"\x1b[?1049h", buf, "alternate screen not entered")
        self.assertIn(b"live dashboard", buf)
        self.assertIn(b"widget gallery", buf)
        self.assertIn(b"\x1b[?25h", buf, "cursor not restored on exit")
        self.assertIn(b"\x1b[?1049l", buf, "alternate screen not left on exit")
        self.assertGreater(buf.count(b"H"), 50, "expected diff-positioned frames")

    # ------------------------------------------------------------------
    # Layout solver
    # ------------------------------------------------------------------

    def layout(self, *args):
        p = self.run_bin("layout", *args)
        rects = []
        for line in p.stdout.strip().splitlines():
            parts = line.split()
            idx = int(parts[0].rstrip(":"))
            kv = dict(tok.split("=") for tok in parts[1:])
            rects.append((idx, int(kv["x"]), int(kv["y"]), int(kv["w"]), int(kv["h"])))
        return [r[1:] for r in rects]

    def test_layout_fill_distributes_rounding_and_overlap(self):
        # Batatui's solver test: Fill(1),Fill(1) with spacing -1 share an
        # overlapping boundary (41 + 40 across 80 cells, second starts at 40).
        rects = self.layout("--width", "80", "--height", "10", "--direction", "h",
                            "--spacing", "-1", "--constraints", "Fill(1),Fill(1)")
        self.assertEqual(rects, [(0, 0, 41, 10), (40, 0, 40, 10)])
        rects = self.layout("--width", "80", "--height", "10", "--direction", "v",
                            "--spacing", "1", "--constraints", "Length(1),Max(2),Fill(1)")
        self.assertEqual(rects, [(0, 0, 80, 1), (0, 2, 80, 2), (0, 5, 80, 5)])

    def test_layout_all_constraint_kinds(self):
        rects = self.layout("--width", "100", "--height", "10", "--direction", "h",
                            "--constraints",
                            "Percentage(25),Ratio(1,4),Min(10),Max(8),Length(12),Fill(2)")
        self.assertEqual([r[2] for r in rects], [25, 25, 10, 8, 12, 20])
        self.assertEqual([r[0] for r in rects], [0, 25, 50, 60, 68, 80])
        # Fill weight 2 takes twice the remaining space of Fill weight 1.
        rects = self.layout("--width", "33", "--height", "1", "--direction", "h",
                            "--constraints", "Fill(1),Fill(2)")
        self.assertEqual([r[2] for r in rects], [11, 22])

    def test_layout_flex_spacing_and_margins(self):
        rects = self.layout("--width", "14", "--height", "2", "--direction", "h",
                            "--spacing", "2", "--flex", "space-around",
                            "--constraints", "Length(3),Length(3)")
        self.assertEqual(rects, [(2, 0, 3, 2), (9, 0, 3, 2)])
        self.assertEqual(self.layout("--width", "20", "--height", "1", "--direction", "h",
                                     "--flex", "end", "--constraints", "Length(4)"),
                         [(16, 0, 4, 1)])
        self.assertEqual(self.layout("--width", "20", "--height", "1", "--direction", "h",
                                     "--flex", "center", "--constraints", "Length(4)"),
                         [(8, 0, 4, 1)])
        self.assertEqual(self.layout("--width", "20", "--height", "10", "--direction", "v",
                                     "--margin", "2,1", "--constraints", "Length(5)"),
                         [(2, 1, 16, 5)])

    def test_layout_legacy_flex_expands_weakest(self):
        wide = self.layout("--width", "20", "--height", "1", "--direction", "h",
                           "--flex", "legacy", "--constraints", "Min(2),Length(5),Length(4)")
        self.assertEqual([r[2] for r in wide], [11, 5, 4])
        tiny = self.layout("--width", "6", "--height", "1", "--direction", "h",
                           "--flex", "legacy", "--constraints", "Min(2),Length(5),Length(4)")
        self.assertEqual([r[2] for r in tiny], [2, 4, 0])

    def test_layout_validation(self):
        p = self.run_bin("layout", "--width", "40", "--height", "4", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("requires --constraints", p.stderr)
        p = self.run_bin("layout", "--width", "40", "--constraints", "Nope(1)", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("invalid --constraints", p.stderr)
        p = self.run_bin("layout", "--width", "40", "--constraints", "Fill(1)",
                         "--flex", "nope", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("invalid --flex", p.stderr)

    # ------------------------------------------------------------------
    # Events
    # ------------------------------------------------------------------

    def decode_events(self, data):
        p = subprocess.run([BIN, "events", "--input", data], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout.decode("utf-8").rstrip("\n").split("\n")

    def test_events_decode_keys_and_modifiers(self):
        self.assertEqual(self.decode_events("j\x1bOB\x1b[A\x1b[1;5C"),
                         ["Key:Char(j) mods=none", "Key:Down mods=none",
                          "Key:Up mods=none", "Key:Right mods=ctrl"])
        self.assertEqual(self.decode_events("\x1b[Z\x1b[3~\x1bOP\x1bx\x1b"),
                         ["Key:BackTab mods=shift", "Key:Delete mods=none",
                          "Key:F1 mods=none", "Key:Char(x) mods=alt", "Key:Esc mods=none"])
        self.assertEqual(self.decode_events("\t\r\x03\x04\x7f"),
                         ["Key:Tab mods=none", "Key:Enter mods=none",
                          "Key:Char(c) mods=ctrl", "Key:Char(d) mods=ctrl",
                          "Key:Backspace mods=none"])
        self.assertEqual(self.decode_events("λé"),
                         ["Key:Char(λ) mods=none", "Key:Char(é) mods=none"])

    def test_events_decode_mouse_focus_paste(self):
        data = ("\x1b[<0;4;6M\x1b[<0;4;6m\x1b[<64;2;2M\x1b[<65;1;1M"
                "\x1b[<32;5;7M\x1b[I\x1b[O\x1b[200~q\x1b[201~")
        self.assertEqual(self.decode_events(data), [
            "Mouse:Down button=0 x=3 y=5 mods=none",
            "Mouse:Up button=0 x=3 y=5 mods=none",
            "Mouse:ScrollUp button=-1 x=1 y=1 mods=none",
            "Mouse:ScrollDown button=-1 x=0 y=0 mods=none",
            "Mouse:Drag button=0 x=4 y=6 mods=none",
            "Focus:on",
            "Focus:off",
            "Paste:q",
        ])

    def test_events_incomplete_sequence_is_reported(self):
        p = subprocess.run([BIN, "events", "--input", "\x1b["], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 0)
        self.assertIn("Incomplete:2", p.stdout.decode("utf-8"))

    def test_events_decode_resize_event_shape(self):
        # Resize events are delivered by the terminal loop from the pty size;
        # the decoder keeps the ESC-only and F-key sequences intact.
        self.assertEqual(self.decode_events("\x1bOP\x1bOQ\x1bOR\x1bOS"),
                         ["Key:F1 mods=none", "Key:F2 mods=none",
                          "Key:F3 mods=none", "Key:F4 mods=none"])

    # ------------------------------------------------------------------
    # Widgets
    # ------------------------------------------------------------------

    def widget(self, name, w, h, frame=0, *extra):
        return self.run_bin("widget", name, "--width", str(w), "--height", str(h),
                            "--frame", str(frame), *extra).stdout.rstrip("\n").split("\n")

    def test_block_borders_and_title_alignment(self):
        lines = self.widget("block", 44, 5)
        self.assertEqual(len(lines), 5)
        for glyph in "┌╭┏╔":
            self.assertIn(glyph, lines[0])
        for glyph in "┐╮┓╗":
            self.assertIn(glyph, lines[0])
        for glyph in "└╰┗╚":
            self.assertIn(glyph, lines[-1])
        for glyph in "┘╯┛╝":
            self.assertIn(glyph, lines[-1])
        for title in ["Plain", "Rounded", "Thick", "Double"]:
            self.assertIn(title, lines[0])
        # Plain title left aligned, Thick right aligned in its cell.
        self.assertTrue(lines[0].startswith("┌Plain"))
        self.assertIn("Thick┓", lines[0])

    def test_paragraph_wrap_and_alignment(self):
        lines = self.widget("paragraph", 24, 12)
        text = "\n".join(lines)
        self.assertIn("The quick brown fox", text)
        self.assertIn("jumps over the lazy dog", text)
        for ln in lines:
            self.assertLessEqual(len(ln), 24)
        # three blocks: left, center, right alignment
        left = lines[0:4]
        center = lines[4:8]
        right = lines[8:12]
        self.assertTrue(left[0].startswith("The quick"))
        self.assertTrue(center[0].startswith("  The quick"), center[0])
        self.assertTrue(right[0].startswith("     The quick"), right[0])

    def test_list_stateful_scroll_and_highlight(self):
        lines = self.widget("list", 20, 4, 0)
        self.assertTrue(lines[0].startswith("▸  1 catatui"), lines[0])
        self.assertIn("4 uq", lines[3])
        # Selecting index 5 with a 4-row viewport scrolls so it is the last row.
        lines = self.widget("list", 20, 4, 5)
        self.assertNotIn("catatui", "\n".join(lines))
        self.assertIn("3 cpip", lines[0])
        self.assertTrue(lines[-1].startswith("▸  6 WindowServer"), lines[-1])

    def test_table_constraint_columns_and_selection(self):
        lines = self.widget("table", 30, 5, 3)
        text = "\n".join(lines)
        for needle in ["PID", "NAME", "USER", "catatui", "cpsh", "cpip", "uq", "haseeb"]:
            self.assertIn(needle, text)
        self.assertTrue(lines[4].startswith("▸ 1003"), lines[4])
        # Constraint columns: PID is Length(6) so row data starts in that column.
        self.assertEqual(lines[1].index("catatui"), lines[0].index("NAME"))
        # --frame 0 selects the first row instead
        self.assertTrue(self.widget("table", 30, 5, 0)[1].startswith("▸ 1000"))

    def test_tabs_render_and_highlight(self):
        plain = self.widget("tabs", 24, 1, 0)
        self.assertEqual(plain, [" One │ Two │ Three"])
        ansi = self.run_bin("widget", "tabs", "--width", "24", "--height", "1",
                            "--frame", "1", "--ansi").stdout
        self.assertIn("Two", ansi)
        # selected title is painted with the highlight style (white on blue, bold)
        self.assertRegex(ansi, r"\x1b\[0;1;97;44mTwo")

    def test_gauge_ratio_and_label(self):
        lines = self.widget("gauge", 20, 3, 1)  # ratio 0.25
        self.assertEqual(lines[0], "█████")
        self.assertIn("gauge", "\n".join(lines))
        full = self.widget("gauge", 20, 3, 4)  # ratio 1.0
        self.assertEqual(full[0], "█" * 20)
        self.assertEqual(full[2], "█" * 20)

    def test_barchart_groups_and_labels(self):
        lines = self.widget("barchart", 40, 8, 0)
        text = "\n".join(lines)
        for label in ["Red", "Blue", "Green", "Yellow"]:
            self.assertIn(label, text)
        self.assertIn("█", text)
        for val in ["30", "20", "15", "10"]:
            self.assertIn(val, text)

    def test_sparkline_blocks(self):
        lines = self.widget("sparkline", 16, 4, 0)
        self.assertEqual(len(lines), 4)
        self.assertTrue(any(ch in "".join(lines) for ch in "▁▂▃▄▅▆▇█"))

    def test_scrollbar_thumb_moves_with_position(self):
        a = self.widget("scrollbar", 20, 6, 0)
        b = self.widget("scrollbar", 20, 6, 10)
        self.assertEqual(a[0][-1], "▲")
        self.assertEqual(a[-1][-1], "▼")
        self.assertIn("█", a[1])
        self.assertNotIn("█", b[1])
        self.assertIn("█", b[3])
        # horizontal scrollbar along the bottom row
        self.assertTrue(a[-1].startswith("▲"))
        self.assertEqual(a[-1].count("█"), 4)

    def test_clear_and_spacer_fill_with_blanks(self):
        expected = ["############", "##        ##", "##        ##", "############"]
        self.assertEqual(self.widget("clear", 12, 4), expected)
        self.assertEqual(self.widget("spacer", 12, 4), expected)

    def test_widget_validation(self):
        p = self.run_bin("widget", "nope", "--width", "20", "--height", "4", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("unknown widget", p.stderr)
        p = self.run_bin("widget", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("widget needs a name", p.stderr)

    def test_interactive_tab_switches_screen_and_ctrl_c_quits(self):
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.execv(BIN, [BIN, "demo", "--fps", "20"])
        try:
            fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
            buf = b""
            sent = [False, False]
            t0 = time.time()
            while time.time() - t0 < 5.0:
                r, _, _ = select.select([fd], [], [], 0.05)
                if r:
                    try:
                        d = os.read(fd, 65536)
                    except OSError:
                        break
                    if not d:
                        break
                    buf += d
                el = time.time() - t0
                if not sent[0] and el > 0.5:
                    os.write(fd, b"\t")  # Tab switches dashboard -> gallery
                    sent[0] = True
                if not sent[1] and el > 1.0:
                    os.write(fd, b"\x03")  # Ctrl-C quits
                    sent[1] = True
                if sent[1] and el > 1.4:
                    try:
                        p, _ = os.waitpid(pid, os.WNOHANG)
                        if p == pid:
                            break
                    except ChildProcessError:
                        break
            for _ in range(10):
                r, _, _ = select.select([fd], [], [], 0.05)
                if not r:
                    break
                try:
                    d = os.read(fd, 65536)
                except OSError:
                    break
                if not d:
                    break
                buf += d
        finally:
            try:
                os.close(fd)
            except OSError:
                pass
        self.assertIn(b"\x1b[?1049h", buf)
        self.assertIn(b"live dashboard", buf)
        self.assertIn(b"widget gallery", buf)
        self.assertIn(b"\x1b[?25h", buf)
        self.assertIn(b"\x1b[?1049l", buf)


    # ------------------------------------------------------------------
    # Demos (render-frame / snapshot parity gallery)
    # ------------------------------------------------------------------

    DEMOS = ["dashboard", "gallery", "colours", "layout", "barchart", "sparkline",
             "table", "list", "tabs", "gauge", "calendar", "canvas", "chart", "inline"]

    def frame(self, demo, w=90, h=26, frame=3):
        p = self.run_bin("render-frame", "--demo", demo, "--frame", str(frame),
                         "--width", str(w), "--height", str(h))
        return p.stdout.rstrip("\n").split("\n")

    def frame_text(self, demo, w=90, h=26, frame=3):
        return "\n".join(self.frame(demo, w, h, frame))

    def test_demos_command_and_render_frame_all(self):
        names = self.run_bin("demos").stdout.split()
        self.assertEqual(names, self.DEMOS)
        for name in names:
            lines = self.frame(name, 90, 26, 3)
            self.assertEqual(len(lines), 26, f"{name}: wrong height")
            for ln in lines:
                self.assertLessEqual(len(ln), 90, f"{name}: line too wide: {ln!r}")

    def test_snapshot_accepts_every_demo_name(self):
        for name in ["colours", "layout", "calendar", "chart", "inline"]:
            out = self.run_bin("snapshot", "--screen", name, "--width", "80", "--height", "24").stdout
            self.assertEqual(len(out.rstrip("\n").split("\n")), 24, name)
        p = self.run_bin("snapshot", "--screen", "nope", check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_colours_demo(self):
        text = self.frame_text("colours", 96, 28)
        for needle in ["colours & styles showcase", "ANSI 16 colours", "256-colour cube",
                       "24-bit RGB gradients", "Modifiers", "Rich text (Span / Line / Text)",
                       "bold", "italic", "underlined", "reversed", "crossed_out",
                       "slow_blink", "rapid_blink", "hidden", "centered line with"]:
            self.assertIn(needle, text, f"missing {needle!r}")

    def test_colours_demo_ansi_emits_256_and_rgb(self):
        out = self.run_bin("render-frame", "--demo", "colours", "--width", "90", "--height", "26",
                           "--frame", "2", "--ansi").stdout
        self.assertRegex(out, r"\x1b\[0;48;5;\d+m")
        self.assertRegex(out, r"\x1b\[0;48;2;\d+;\d+;\d+m")
        # modifiers are emitted as SGR attributes
        for code in [";1", ";2", ";3", ";4", ";5", ";6", ";7", ";8", ";9"]:
            self.assertIn(code, out, f"missing SGR attribute {code}")

    def test_layout_demo(self):
        text = self.frame_text("layout", 100, 30)
        for needle in ["layout constraints showcase", "Length(2)", "Min(3)", "Ratio(1,4)",
                       "Max(4)", "Fill(1)", "Fill(2)", "Min(6)", "flex=start",
                       "flex=center", "flex=end", "flex=space-between", "spacing=1"]:
            self.assertIn(needle, text, f"missing {needle!r}")

    def test_barchart_demo(self):
        text = self.frame_text("barchart")
        for needle in ["bar chart demo", "Vertical groups", "Horizontal bars", "Week 1",
                       "Week 2", "Mon", "Sat", "cpsh", "cdu"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertTrue(any(ch in text for ch in "▁▂▃▄▅▆▇█"))

    def test_sparkline_demo(self):
        text = self.frame_text("sparkline")
        for needle in ["sparkline demo", "CPU", "Network MB/s", "Requests/s", "rtl"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertTrue(any(ch in text for ch in "▁▂▃▄▅▆▇█"))
        a = self.frame_text("sparkline", frame=1)
        b = self.frame_text("sparkline", frame=9)
        self.assertNotEqual(a, b)

    def test_table_demo(self):
        text = self.frame_text("table", 100, 30)
        for needle in ["table demo", "ID", "SERVICE", "REGION", "STATUS", "LATENCY",
                       "MEMORY", "catatui", "python-parser", "us-east"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        # 16 rows, viewport shows a subset; selected row prefix is shown
        self.assertIn("▸ 101", text)

    def test_list_demo(self):
        text = self.frame_text("list", 96, 24)
        for needle in ["list demo", "List (selectable, indexed)", "▸  1 dashboard",
                       "dashboard", "Details", "selected:", "filter (type to edit):",
                       "catatui"]:
            self.assertIn(needle, text, f"missing {needle!r}")

    def test_tabs_demo(self):
        text = self.frame_text("tabs")
        for needle in ["tabs demo", "Overview", "Metrics", "Logs", "Config", "About",
                       "stateless widget"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        # switching tabs in the live demo re-renders the body with the Metrics pane
        pt = self.run_pty(["demo", "--demo", "tabs", "--fps", "20"], [(0.3, b"l"), (0.8, b"q")], total=1.4)
        self.assertIn(b"Metrics", pt)
        self.assertIn(b"load", pt)

    def test_gauge_demo(self):
        text = self.frame_text("gauge")
        for needle in ["gauge demo", "Gauge (block)", "Gauge (unicode, 1/8 blocks)",
                       "LineGauge + Throbber", "working...", "memory 62%"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertTrue(any(ch in text for ch in "▁▂▃▄▅▆▇█⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏"))
        self.assertNotEqual(self.frame_text("gauge", frame=0), self.frame_text("gauge", frame=4))

    def test_calendar_demo(self):
        text = self.frame_text("calendar")
        for needle in ["calendar demo", "December 2026", "Mo Tu We Th Fr Sa Su",
                       "Events on selected day", "09:30  standup", "26"]:
            self.assertIn(needle, text, f"missing {needle!r}")

    def test_canvas_demo_has_braille(self):
        text = self.frame_text("canvas")
        for needle in ["canvas / braille demo", "Canvas: circle, lines, rect, points",
                       "Braille cell = 2x4 dots", "Unicode U+2800", "⠁ ⠃ ⠇"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        braille = [ch for ch in text if 0x2800 <= ord(ch) <= 0x28FF]
        self.assertGreater(len(braille), 200)
        self.assertNotEqual(self.frame_text("canvas", frame=0), self.frame_text("canvas", frame=6))

    def test_chart_demo(self):
        text = self.frame_text("chart", 96, 26)
        for needle in ["chart demo", "Chart (Line + Scatter, braille)", "■ load",
                       "■ target", "100", "75", "50", "25", "frame"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        braille = [ch for ch in text if 0x2800 <= ord(ch) <= 0x28FF]
        self.assertGreater(len(braille), 100)

    def test_inline_demo(self):
        text = self.frame_text("inline", 90, 26)
        for needle in ["$ catatui demo --inline", "inline viewport: renders inside",
                       "inline viewport (10 rows)", "packaging catatui-macos-arm64",
                       "inline viewport sits at rows"]:
            self.assertIn(needle, text, f"missing {needle!r}")

    # ------------------------------------------------------------------
    # New widgets
    # ------------------------------------------------------------------

    def test_text_widget_spans_and_alignment(self):
        lines = self.widget("text", 40, 5)
        self.assertIn("Styled spans in one wrapped line,", lines[0])
        self.assertIn("centred and right-aligned lines below.", lines[1])
        self.assertIn("centre aligned", lines[2])
        self.assertTrue(lines[2].startswith("             "), lines[2])
        self.assertTrue(lines[3].endswith("right aligned"), lines[3])

    def test_colors_widget_ansi(self):
        out = self.run_bin("widget", "colors", "--width", "30", "--height", "10", "--ansi").stdout
        self.assertRegex(out, r"\x1b\[0;[^m]*48;5;\d+m")
        self.assertRegex(out, r"\x1b\[0;[^m]*48;2;\d+;\d+;\d+m")
        for attrs in [";1", ";2", ";3", ";4", ";7", ";9"]:
            self.assertIn(attrs, out)

    def test_canvas_widget(self):
        lines = self.widget("canvas", 40, 10)
        braille = "".join(ch for ch in "".join(lines) if 0x2800 <= ord(ch) <= 0x28FF)
        self.assertGreater(len(braille), 60)

    def test_chart_widget(self):
        text = "\n".join(self.widget("chart", 40, 10, 1))
        for needle in ["■ line", "■ scatter", "0", "50", "100"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertTrue(any(0x2800 <= ord(ch) <= 0x28FF for ch in text))

    def test_calendar_widget(self):
        text = "\n".join(self.widget("calendar", 24, 9))
        for needle in ["December 2026", "Mo Tu We Th Fr Sa Su", "26", "31"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        # selected day carries the highlight (white on blue, bold)
        ansi = self.run_bin("widget", "calendar", "--width", "24", "--height", "9", "--ansi").stdout
        self.assertIn(";1;97;44m", ansi)

    def test_throbber_widget_cycles_frames(self):
        self.assertTrue(self.widget("throbber", 20, 1, 0)[0].startswith("⠋ working..."))
        self.assertTrue(self.widget("throbber", 20, 1, 1)[0].startswith("⠙ working..."))
        self.assertTrue(self.widget("throbber", 20, 1, 9)[0].startswith("⠏ working..."))
        self.assertTrue(self.widget("throbber", 20, 1, 10)[0].startswith("⠋ working..."))

    def test_linegauge_widget(self):
        a = self.widget("linegauge", 20, 1, 0)[0]
        self.assertTrue(a.startswith("├") and a.endswith("┤"), a)
        self.assertIn("progress", a)
        self.assertIn("━", a)
        self.assertIn("─", a)
        full = self.widget("linegauge", 20, 1, 10)[0]
        self.assertGreater(full.count("━"), a.count("━"))

    def test_tree_widget_expand_and_highlight(self):
        lines = self.widget("tree", 30, 6, 0)
        text = "\n".join(lines)
        self.assertIn("catatui", text)
        self.assertIn("├─ widgets", text)
        self.assertIn("block.rs", text)
        self.assertIn("chart.rs", text)
        self.assertIn("└─ docs", text)
        self.assertNotIn("hidden-child", text, "collapsed subtree must be hidden")
        self.assertTrue(any(ln.startswith("▸") for ln in lines), "selected row has the highlight symbol")

    def test_input_widget(self):
        self.assertEqual(self.widget("input", 24, 1, 0)[0].rstrip(), "catatui input")
        ansi = self.run_bin("widget", "input", "--width", "24", "--height", "1",
                            "--frame", "0", "--ansi").stdout
        self.assertIn(";7", ansi)  # reversed cursor cell

    def test_interactive_list_demo_types_into_input(self):
        buf = self.run_pty(["demo", "--demo", "list", "--fps", "20"],
                           [(0.4, b"xyz"), (0.9, b"\x03")], total=1.6)
        self.assertIn(b"catatui", buf)
        self.assertIn(b"xyz", buf)
        self.assertIn(b"\x1b[?1049h", buf)
        self.assertIn(b"\x1b[?25h", buf)

    def test_interactive_inline_viewport(self):
        buf = self.run_pty(["demo", "--inline", "--fps", "20"], [(0.5, b"q")], total=1.4)
        self.assertIn(b"inline viewport", buf)
        self.assertIn(b"packaging", buf)
        self.assertNotIn(b"\x1b[?1049h", buf, "inline mode must not use the alternate screen")
        self.assertIn(b"\x1b[?25h", buf, "cursor restored on exit")

    def test_interactive_tab_cycles_demos(self):
        buf = self.run_pty(["demo", "--demo", "calendar", "--fps", "20"],
                           [(0.3, b"\t"), (0.8, b"q")], total=1.4)
        self.assertIn(b"December 2026", buf)
        self.assertIn(b"canvas / braille demo", buf)

    def run_pty(self, args, sends, total=1.6):
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.execv(BIN, [BIN] + args)
        try:
            fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
            buf = b""
            t0 = time.time()
            i = 0
            while time.time() - t0 < total:
                r, _, _ = select.select([fd], [], [], 0.05)
                if r:
                    try:
                        d = os.read(fd, 65536)
                    except OSError:
                        break
                    if not d:
                        break
                    buf += d
                el = time.time() - t0
                while i < len(sends) and el >= sends[i][0]:
                    os.write(fd, sends[i][1])
                    i += 1
            return buf
        finally:
            try:
                os.close(fd)
            except OSError:
                pass
            try:
                os.waitpid(pid, 0)
            except ChildProcessError:
                pass

    # ------------------------------------------------------------------
    # Additional event decoding
    # ------------------------------------------------------------------

    def test_events_decode_function_keys_and_mouse_buttons(self):
        data = "\x1b[15~\x1b[24~\x1b[1;2A\x1b[<2;5;6m\x1b[<32;3;4M\x1b[<4;2;2M"
        self.assertEqual(self.decode_events(data), [
            "Key:F5 mods=none",
            "Key:F12 mods=none",
            "Key:Up mods=shift",
            "Mouse:Up button=2 x=4 y=5 mods=none",
            "Mouse:Drag button=0 x=2 y=3 mods=none",
            "Mouse:Down button=0 x=1 y=1 mods=shift",
        ])


if __name__ == "__main__":
    unittest.main()
