#!/usr/bin/env python3
"""End-to-end tests for ctmux — a terminal multiplexer in Modern C+.

Every test drives the real binary.  Session lifecycle tests use the CLI
control commands; attach/detach, copy mode and key bindings are exercised
through a real pseudo-terminal (pty.fork + raw terminal).

Run: python3 -m unittest tests/ctmux/test_ctmux.py -v
"""
import fcntl
import os
import pty
import re
import select
import shutil
import signal
import struct
import subprocess
import tempfile
import termios
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "ctmux")
BIN = os.path.join(PROJ, "bin", "ctmux")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class CtmuxBase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="ctmux-test-")
        self.env = dict(os.environ)
        self.env["CTMUX_TMPDIR"] = self.tmp
        self.env["CTMUX_SHELL"] = "/bin/sh"
        self.env.pop("CTMUX_PREFIX", None)
        self.env.pop("CTMUX_HISTORY", None)
        self.ptys = []

    def tearDown(self):
        self.cmd("kill-server", check=False)
        for pid, fd in self.ptys:
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
            try:
                os.close(fd)
            except OSError:
                pass
        time.sleep(0.1)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def cmd(self, *args, check=True, timeout=15):
        p = subprocess.run([BIN, *args], capture_output=True, text=True,
                           env=self.env, timeout=timeout)
        if check and p.returncode != 0:
            self.fail(f"ctmux {' '.join(args)} failed ({p.returncode}): {p.stdout} {p.stderr}")
        return p

    def wait_for(self, fn, timeout=5.0, interval=0.05, msg="condition"):
        end = time.time() + timeout
        last = None
        while time.time() < end:
            last = fn()
            if last:
                return last
            time.sleep(interval)
        self.fail(f"timed out waiting for {msg}; last={last!r}")

    def capture_screen(self, session, width=80, height=24):
        return self.cmd("capture-screen", "-t", session, "--width", str(width),
                        "--height", str(height)).stdout

    def capture_pane(self, session, history=False):
        args = ["capture-pane", "-t", session]
        if history:
            args.append("-p")
        return self.cmd(*args).stdout

    def pane_contains(self, session, needle, timeout=5.0, history=False):
        def check():
            return needle in self.capture_pane(session, history=history)
        return self.wait_for(check, timeout=timeout,
                             msg=f"pane of {session} to contain {needle!r}")

    def spawn_attach(self, session, width=100, height=30):
        """Fork ctmux attach in a fresh pty of the given size."""
        pid, fd = pty.fork()
        if pid == 0:
            os.execve(BIN, [BIN, "attach", "-t", session], self.env)
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", height, width, 0, 0))
        self.ptys.append((pid, fd))
        return pid, fd

    def send(self, fd, data, seconds=0.3):
        """Write input to the pty and drain the reply like a real terminal would."""
        os.write(fd, data)
        return self.read_pty(fd, seconds)

    def active_pane(self, session):
        for line in self.cmd("list-panes", "-t", session).stdout.splitlines():
            if " active " in line:
                return int(line.split()[1])
        return -1

    @staticmethod
    def read_pty(fd, seconds=0.3):
        out = b""
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk
        return out.decode("utf-8", "replace")

    def read_until(self, fd, needle, timeout=6.0):
        buf = ""
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                buf += chunk.decode("utf-8", "replace")
                if needle in buf:
                    # drain the rest of the frame so the client never blocks on a full pty
                    while True:
                        r2, _, _ = select.select([fd], [], [], 0.08)
                        if not r2:
                            break
                        try:
                            rest = os.read(fd, 65536)
                        except OSError:
                            break
                        if not rest:
                            break
                        buf += rest.decode("utf-8", "replace")
                        if len(rest) == 0:
                            break
                    return buf
        self.fail(f"pty never showed {needle!r}; buffer tail: {buf[-600:]!r}")

    @staticmethod
    def wait_exit(pid, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            wpid, status = os.waitpid(pid, os.WNOHANG)
            if wpid == pid:
                return os.waitstatus_to_exitcode(status)
            time.sleep(0.05)
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
        return None

    @staticmethod
    def strip_ansi(text):
        return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07]*\x07|\x1b[=>]", "", text)


class CtmuxCliTests(CtmuxBase):
    def test_version_help_and_keybindings(self):
        p = self.cmd("--version")
        self.assertIn("ctmux 1.0.0", p.stdout)
        p = self.cmd("--help")
        for needle in ["new-session", "attach", "ls", "split-window", "send-keys",
                       "capture-pane", "copy mode", "CTMUX_TMPDIR"]:
            self.assertIn(needle, p.stdout)
        p = self.cmd("keybindings")
        self.assertIn("split pane left / right", p.stdout)
        self.assertIn("detach", p.stdout)

    def test_selftest_passes(self):
        p = self.cmd("--selftest")
        self.assertIn("selftest: 36/36 passed", p.stdout)
        self.assertNotIn("FAIL", p.stdout)

    def test_session_lifecycle_and_listing(self):
        out = self.cmd("new-session", "-d", "-s", "alpha").stdout.strip()
        self.assertEqual(out, "alpha")
        ls = self.cmd("ls").stdout
        self.assertIn("session alpha", ls)
        self.assertIn("windows=1", ls)
        self.assertIn("panes=1", ls)
        self.assertIn("attached=0", ls)
        win = self.cmd("list-windows", "-t", "alpha").stdout
        self.assertIn("window 0 active", win)
        self.assertIn("panes=1", win)
        panes = self.cmd("list-panes", "-t", "alpha").stdout
        self.assertIn("pane 0", panes)
        self.assertIn("alive=1", panes)
        self.assertIn("pid=", panes)
        pid = int(re.search(r"pid=(\d+)", panes).group(1))
        os.kill(pid, 0)  # the pane's shell is a live process
        # duplicate + invalid names are rejected
        dup = self.cmd("new-session", "-d", "-s", "alpha", check=False)
        self.assertNotEqual(dup.returncode, 0)
        self.assertIn("duplicate session", dup.stderr)
        bad = self.cmd("new-session", "-d", "-s", "bad name!", check=False)
        self.assertEqual(bad.returncode, 2)
        self.assertIn("invalid session name", bad.stderr)
        # kill-session removes the server and its socket
        self.cmd("kill-session", "-t", "alpha")
        self.wait_for(lambda: "no sessions" in self.cmd("ls").stdout, msg="session to disappear")
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "alpha.sock")))

    def test_send_keys_runs_commands_and_capture(self):
        self.cmd("new-session", "-d", "-s", "work")
        self.cmd("send-keys", "-t", "work", "echo", "CTMUX_HELLO", "Enter")
        out = self.pane_contains("work", "CTMUX_HELLO")
        # the command echoed once and its output appeared on the next line
        self.wait_for(lambda: self.capture_pane("work").count("CTMUX_HELLO") >= 2,
                      msg="command output in the pane")
        self.cmd("send-keys", "-t", "work", "printf", "'A%03dB\\n'", "42", "Enter")
        self.pane_contains("work", "A042B")
        # key names: C-c interrupts a blocked command, then the shell answers
        self.cmd("send-keys", "-t", "work", "sleep", "100", "Enter")
        time.sleep(0.3)
        self.cmd("send-keys", "-t", "work", "C-c")
        self.cmd("send-keys", "-t", "work", "echo", "AFTER_INTERRUPT", "Enter")
        self.pane_contains("work", "AFTER_INTERRUPT")
        # capture-pane -p prepends scrollback
        self.cmd("send-keys", "-t", "work", "seq", "1", "60", "Enter")
        self.wait_for(lambda: "\n1\n2\n3\n" in self.capture_pane("work", history=True),
                      msg="seq output in the scrollback")
        hist = self.capture_pane("work", history=True)
        self.assertIn("\n1\n2\n3\n", hist)
        hist = self.capture_pane("work", history=True).splitlines()
        self.assertGreater(len(hist), 24, "scrollback should hold more than one screen")
        self.assertTrue(out is not None)

    def test_split_panes_and_layout(self):
        self.cmd("new-session", "-d", "-s", "split")
        self.cmd("split-window", "-t", "split", "-v")
        panes = self.cmd("list-panes", "-t", "split").stdout
        self.assertEqual(panes.count("pane "), 2)
        self.assertIn("pane 1", panes)
        # the new pane is active: commands go into it
        self.cmd("send-keys", "-t", "split", "echo", "RIGHT_PANE", "Enter")
        self.pane_contains("split", "RIGHT_PANE")
        screen = self.capture_screen("split", width=80, height=20)
        lines = screen.splitlines()
        self.assertEqual(len(lines), 20)
        self.assertIn("┌", screen)
        self.assertIn("│", screen)
        self.assertIn("RIGHT_PANE", screen)
        self.assertIn("0:sh", lines[-1])
        # left / right borders: two boxes on the same row
        self.assertGreaterEqual(lines[0].count("┌"), 2)
        # horizontal split adds a third pane stacked below
        self.cmd("split-window", "-t", "split", "-h")
        panes = self.cmd("list-panes", "-t", "split").stdout
        self.assertEqual(panes.count("pane "), 3)
        self.cmd("next-pane", "-t", "split")
        self.cmd("kill-pane", "-t", "split")
        self.wait_for(lambda: self.cmd("list-panes", "-t", "split").stdout.count("pane ") == 2,
                      msg="one pane to be killed")
        self.cmd("kill-pane", "-t", "split")
        self.wait_for(lambda: self.cmd("list-panes", "-t", "split").stdout.count("pane ") == 1,
                      msg="second pane to be killed")
        self.assertIn("active", self.cmd("list-panes", "-t", "split").stdout)

    def test_windows_create_switch_rename_kill(self):
        self.cmd("new-session", "-d", "-s", "wins")
        self.cmd("new-window", "-t", "wins")
        wins = self.cmd("list-windows", "-t", "wins").stdout
        self.assertEqual(wins.count("window "), 2)
        self.assertIn("window 1 active", wins)
        self.cmd("rename-window", "-t", "wins", "editor")
        self.assertIn("name=editor", self.cmd("list-windows", "-t", "wins").stdout)
        self.cmd("send-keys", "-t", "wins", "echo", "IN_WINDOW_ONE", "Enter")
        self.pane_contains("wins", "IN_WINDOW_ONE")
        self.cmd("select-window", "-t", "wins", "0")
        self.assertIn("window 0 active", self.cmd("list-windows", "-t", "wins").stdout)
        self.assertNotIn("IN_WINDOW_ONE", self.capture_pane("wins"))
        self.cmd("next-window", "-t", "wins")
        self.pane_contains("wins", "IN_WINDOW_ONE")
        self.cmd("prev-window", "-t", "wins")
        self.assertIn("window 0 active", self.cmd("list-windows", "-t", "wins").stdout)
        self.cmd("kill-window", "-t", "wins")
        self.wait_for(lambda: self.cmd("list-windows", "-t", "wins").stdout.count("window ") == 1,
                      msg="window to be killed")

    def test_rename_session(self):
        self.cmd("new-session", "-d", "-s", "old-name")
        self.cmd("rename-session", "-t", "old-name", "new-name")
        ls = self.cmd("ls").stdout
        self.assertIn("session new-name", ls)
        self.assertNotIn("old-name", ls)
        old = self.cmd("attach", "-t", "old-name", check=False)
        self.assertNotEqual(old.returncode, 0)
        self.assertIn("no session named old-name", old.stderr)

    def test_exit_of_last_shell_ends_session(self):
        self.cmd("new-session", "-d", "-s", "bye")
        self.cmd("send-keys", "-t", "bye", "exit", "Enter")
        self.wait_for(lambda: "no sessions" in self.cmd("ls").stdout, timeout=6,
                      msg="session server to exit with its shell")
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "bye.sock")))

    def test_kill_server_kills_every_session(self):
        self.cmd("new-session", "-d", "-s", "one")
        self.cmd("new-session", "-d", "-s", "two")
        self.assertEqual(self.cmd("ls").stdout.count("session "), 2)
        self.cmd("kill-server")
        self.wait_for(lambda: "no sessions" in self.cmd("ls").stdout, msg="all sessions killed")

    def test_negative_errors(self):
        p = self.cmd("frobnicate", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown command", p.stderr)
        for args in (["attach", "-t", "ghost"], ["send-keys", "-t", "ghost", "x"],
                     ["capture-pane", "-t", "ghost"], ["list-windows", "-t", "ghost"],
                     ["kill-session", "-t", "ghost"], ["split-window", "-t", "ghost"]):
            p = self.cmd(*args, check=False)
            self.assertNotEqual(p.returncode, 0, f"{args} should fail without a session")
        p = self.cmd("--bogus", check=False)
        self.assertNotEqual(p.returncode, 0)
        # sessions are isolated by CTMUX_TMPDIR
        self.cmd("new-session", "-d", "-s", "iso")
        other = dict(self.env)
        other["CTMUX_TMPDIR"] = tempfile.mkdtemp(prefix="ctmux-iso-")
        p = subprocess.run([BIN, "ls"], capture_output=True, text=True, env=other)
        self.assertIn("no sessions", p.stdout)
        shutil.rmtree(other["CTMUX_TMPDIR"], ignore_errors=True)


class CtmuxPtyTests(CtmuxBase):
    def _start_session(self, name="main", width=100, height=30):
        self.cmd("new-session", "-d", "-s", name)
        pid, fd = self.spawn_attach(name, width, height)
        self.read_until(fd, "[ctmux]")
        self.wait_for(lambda: "attached=1" in self.cmd("ls").stdout, msg="client to attach")
        time.sleep(0.2)
        return pid, fd

    def test_attach_renders_frame_and_detach_keeps_session(self):
        pid, fd = self._start_session()
        # attached state is reported by the server
        ls = self.wait_for(lambda: self.cmd("ls").stdout.replace("attached=0", "attached=1")
                           if "attached=1" in self.cmd("ls").stdout else None,
                           msg="session to report attached=1")
        self.assertIn("attached=1", ls)
        # typing goes straight to the pane
        os.write(fd, b"echo PTY_TYPED_MARKER\r")
        out = self.read_until(fd, "PTY_TYPED_MARKER")
        self.assertIn("PTY_TYPED_MARKER", self.strip_ansi(out))
        # a second attach is refused while one client is attached
        other = self.cmd("attach", "-t", "main", check=False)
        self.assertNotEqual(other.returncode, 0)
        self.assertIn("already attached", other.stderr)
        # detach with prefix + d
        os.write(fd, b"\x02d")
        tail = self.read_until(fd, "[detached")
        self.assertIn("detached", tail)
        rc = self.wait_exit(pid)
        self.assertEqual(rc, 0)
        # the session and its shell survive the detach
        self.assertIn("session main", self.cmd("ls").stdout)
        self.assertIn("PTY_TYPED_MARKER", self.capture_pane("main"))
        # reattach: the new client gets a redraw containing the old output
        pid2, fd2 = self.spawn_attach("main", 100, 30)
        out = self.read_until(fd2, "PTY_TYPED_MARKER") + self.read_pty(fd2, 0.4)
        self.assertIn("PTY_TYPED_MARKER", self.strip_ansi(out))
        self.assertIn("[ctmux]", self.strip_ansi(out))
        os.write(fd2, b"\x02d")
        self.read_until(fd2, "[detached")
        self.assertEqual(self.wait_exit(pid2), 0)

    def test_attach_nonexistent_fails(self):
        p = self.cmd("attach", "-t", "nope", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("no session named nope", p.stderr)

    def test_prefix_key_bindings_in_pty(self):
        pid, fd = self._start_session("keys")
        # prefix ? opens the help overlay (server sends the redraw to the client)
        os.write(fd, b"\x02?")
        out = self.strip_ansi(self.read_until(fd, "split pane left / right"))
        self.assertIn("key bindings", out)
        self.send(fd, b"Q", 0.2)  # any key closes the overlay
        # prefix % splits vertically
        self.send(fd, b"\x02%", 0.3)
        self.wait_for(lambda: self.cmd("list-panes", "-t", "keys").stdout.count("pane ") == 2,
                      msg="vertical split from prefix %")
        # prefix " splits horizontally -> 3 panes
        self.send(fd, b'\x02"', 0.3)
        self.wait_for(lambda: self.cmd("list-panes", "-t", "keys").stdout.count("pane ") == 3,
                      msg="horizontal split from prefix \"")
        # prefix c creates a window, prefix n/p switch, prefix 1 selects window 1
        self.send(fd, b"\x02c", 0.3)
        self.wait_for(lambda: self.cmd("list-windows", "-t", "keys").stdout.count("window ") == 2,
                      msg="new window from prefix c")
        self.send(fd, b"\x02p", 0.3)
        self.wait_for(lambda: "window 0 active" in self.cmd("list-windows", "-t", "keys").stdout,
                      msg="previous window from prefix p")
        self.send(fd, b"\x021", 0.3)
        self.wait_for(lambda: "window 1 active" in self.cmd("list-windows", "-t", "keys").stdout,
                      msg="select window from prefix 1")
        # prefix , renames the window through the prompt
        self.send(fd, b"\x02,", 0.15)
        self.send(fd, b"renamed\r", 0.25)
        self.wait_for(lambda: "name=renamed" in self.cmd("list-windows", "-t", "keys").stdout,
                      msg="rename-window prompt")
        # prefix x kills the active pane; killing the last pane closes its window
        self.send(fd, b"\x02x", 0.3)
        self.wait_for(lambda: self.cmd("list-windows", "-t", "keys").stdout.count("window ") == 1,
                      msg="window to close when its last pane is killed")
        # prefix c opens a window and prefix & kills it again
        self.send(fd, b"\x02c", 0.3)
        self.wait_for(lambda: self.cmd("list-windows", "-t", "keys").stdout.count("window ") == 2,
                      msg="new window from prefix c")
        self.send(fd, b"\x02&", 0.3)
        self.wait_for(lambda: self.cmd("list-windows", "-t", "keys").stdout.count("window ") == 1,
                      msg="window to close after prefix &")
        # prefix d detaches
        os.write(fd, b"\x02d")
        self.read_until(fd, "[detached")
        self.assertEqual(self.wait_exit(pid), 0)
        self.assertIn("session keys", self.cmd("ls").stdout)

    def test_prefix_arrows_select_panes(self):
        pid, fd = self._start_session("arrows")
        self.send(fd, b"\x02%", 0.3)
        self.wait_for(lambda: self.cmd("list-panes", "-t", "arrows").stdout.count("pane ") == 2,
                      msg="split for arrow navigation")
        self.assertEqual(self.active_pane("arrows"), 1)
        # left arrow with prefix moves the active pane to pane 0
        self.send(fd, b"\x02\x1b[D", 0.3)
        self.wait_for(lambda: self.active_pane("arrows") == 0,
                      msg="left arrow selects the left pane")
        self.send(fd, b"\x02l", 0.3)
        self.wait_for(lambda: self.active_pane("arrows") == 1,
                      msg="prefix l selects the right pane")
        self.send(fd, b"\x02o", 0.3)
        self.wait_for(lambda: self.active_pane("arrows") == 0,
                      msg="prefix o cycles panes")
        # prefix z zooms (the active pane fills the window), prefix z restores
        self.send(fd, b"\x02z", 0.3)
        self.assertIn("zoomed=1", self.cmd("list-windows", "-t", "arrows").stdout)
        self.send(fd, b"\x02z", 0.3)
        self.assertIn("zoomed=0", self.cmd("list-windows", "-t", "arrows").stdout)
        os.write(fd, b"\x02d")
        self.read_until(fd, "[detached")
        self.assertEqual(self.wait_exit(pid), 0)

    def test_copy_mode_scrollback_search_and_yank(self):
        pid, fd = self._start_session("copy", 100, 20)
        self.send(fd, b"seq 1 80\r", 0.3)
        self.pane_contains("copy", "80")
        self.wait_for(lambda: len(self.capture_pane("copy", history=True).splitlines()) > 40,
                      msg="scrollback to fill")
        # enter copy mode
        self.send(fd, b"\x02[", 0.3)
        self.wait_for(lambda: "[COPY]" in self.capture_screen("copy", 100, 20),
                      msg="copy mode status bar")
        # search backwards for 42
        self.send(fd, b"/42\r", 0.3)
        self.wait_for(lambda: "match: line" in self.capture_screen("copy", 100, 20),
                      msg="search match message")
        # the matched line is now visible and highlighted (reverse video on the row)
        screen = self.capture_screen("copy", width=100, height=20)
        self.assertIn("42", screen)
        self.assertIn("[COPY]", screen)
        # y yanks the selected line to the clipboard via OSC 52 (sent to the client)
        os.write(fd, b"y")
        osc = self.read_until(fd, "\x1b]52;c;")
        m = re.search(r"\x1b\]52;c;([A-Za-z0-9+/=]+)", osc)
        self.assertIsNotNone(m, "OSC 52 clipboard payload missing")
        import base64
        self.assertIn(b"42", base64.b64decode(m.group(1)))
        # n finds the next older match, q leaves copy mode
        self.send(fd, b"n", 0.2)
        self.send(fd, b"q", 0.3)
        self.wait_for(lambda: "[COPY]" not in self.capture_screen("copy", 100, 20),
                      msg="copy mode to close")
        os.write(fd, b"\x02d")
        self.read_until(fd, "[detached")
        self.assertEqual(self.wait_exit(pid), 0)

    def test_resize_propagates_to_panes(self):
        pid, fd = self._start_session("resize", 100, 30)
        before = self.cmd("list-panes", "-t", "resize").stdout
        self.assertRegex(before, r"cols=\d+ rows=\d+")
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 120, 0, 0))
        os.kill(pid, signal.SIGWINCH)
        self.wait_for(lambda: "cols=118" in self.cmd("list-panes", "-t", "resize").stdout,
                      msg="pane width after resize")
        self.assertIn("rows=37", self.cmd("list-panes", "-t", "resize").stdout)
        self.read_pty(fd, 0.3)
        screen = self.capture_screen("resize", width=120, height=40)
        self.assertEqual(len(screen.splitlines()), 40)
        os.write(fd, b"\x02d")
        self.read_until(fd, "[detached")
        self.assertEqual(self.wait_exit(pid), 0)

    def test_new_session_auto_attaches_in_a_terminal(self):
        pid, fd = pty.fork()
        if pid == 0:
            os.execve(BIN, [BIN, "new-session", "-s", "auto"], self.env)
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 90, 0, 0))
        self.ptys.append((pid, fd))
        out = self.strip_ansi(self.read_until(fd, "[ctmux]"))
        self.assertIn("[ctmux]", out)
        self.assertIn("session auto", self.cmd("ls").stdout)
        os.write(fd, b"echo AUTO_ATTACHED\r")
        self.assertIn("AUTO_ATTACHED", self.strip_ansi(self.read_until(fd, "AUTO_ATTACHED")))
        os.write(fd, b"\x02d")
        self.read_until(fd, "[detached")
        self.assertEqual(self.wait_exit(pid), 0)


if __name__ == "__main__":
    unittest.main()
