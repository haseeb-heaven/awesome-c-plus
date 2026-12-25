#!/usr/bin/env python3
"""End-to-end tests for chtop — a process monitor in Modern C+.

Covers the non-interactive snapshot / JSON / threads / signal modes and the
live interactive TUI driven through a real pseudo-terminal.

Run: python3 -m unittest tests/chtop/test_chtop.py -v
"""
import fcntl
import json
import os
import pty
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import threading
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "chtop")
BIN = os.path.join(PROJ, "bin", "chtop")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class ChtopBase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_bin(self, *args, check=True, timeout=20):
        p = subprocess.run([BIN, *args], capture_output=True, text=True, timeout=timeout)
        if check and p.returncode != 0:
            self.fail(f"chtop {' '.join(args)} failed ({p.returncode}): {p.stdout} {p.stderr}")
        return p

    def snapshot_json(self, *args):
        p = self.run_bin("--json", *args)
        return json.loads(p.stdout)

    def spawn_sleep(self, seconds=30):
        return subprocess.Popen(["sleep", str(seconds)])

    def stop_proc(self, p):
        try:
            p.kill()
        except OSError:
            pass
        try:
            p.wait(timeout=2)
        except Exception:
            pass

    def spawn_tui(self, *args, width=110, height=30):
        pid, fd = pty.fork()
        if pid == 0:
            os.execv(BIN, [BIN, *args])
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", height, width, 0, 0))
        return pid, fd

    @staticmethod
    def read_pty(fd, timeout=0.4):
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
        return buf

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
                    return buf
        self.fail(f"tui never showed {needle!r}; tail={buf[-800:]!r}")

    @staticmethod
    def strip_ansi(text):
        return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07]*\x07|\x1b[=>]", "", text)

    def wait_exit(self, pid, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            wpid, status = os.waitpid(pid, os.WNOHANG)
            if wpid == pid:
                return os.waitstatus_to_exitcode(status)
            time.sleep(0.05)
        try:
            os.kill(pid, signal.SIGKILL)
            os.waitpid(pid, 0)
        except OSError:
            pass
        return None


class ChtopCliTests(ChtopBase):
    def test_version_help_selftest(self):
        self.assertIn("chtop 1.0.0", self.run_bin("--version").stdout)
        p = self.run_bin("--help").stdout
        for needle in ["--snapshot", "--json", "--threads", "--send-signal", "--tree",
                       "libproc", "/proc", "sort"]:
            self.assertIn(needle, p)
        p = self.run_bin("--selftest")
        self.assertIn("selftest: 42/42 passed", p.stdout)
        self.assertNotIn("FAIL", p.stdout)

    def test_snapshot_frame_layout(self):
        p = self.run_bin("--snapshot", "--width", "110", "--height", "28", "--limit", "12")
        lines = p.stdout.splitlines()
        self.assertEqual(len(lines), 28, "snapshot must render the requested height")
        self.assertIn("chtop 1.0.0", lines[0])
        self.assertIn("load", lines[0])
        self.assertIn("cpu", lines[0])
        self.assertIn("mem", lines[0])
        self.assertIn("tasks:", lines[1])
        self.assertIn("sort: cpu", lines[1])
        self.assertIn("PID", lines[2])
        self.assertIn("CPU%", lines[2])
        self.assertIn("COMMAND", lines[2])
        self.assertIn("h Help", lines[-1])
        rows = [l for l in lines[3:-1] if l.strip()]
        self.assertGreater(len(rows), 3)
        # the current test process is visible when filtered to it
        mine = self.run_bin("--snapshot", "--filter", str(os.getpid()), "--width", "100",
                            "--height", "12").stdout
        self.assertIn(str(os.getpid()), mine)

    def test_snapshot_finds_spawned_process(self):
        proc = self.spawn_sleep(30)
        try:
            time.sleep(0.2)
            out = self.run_bin("--snapshot", "--filter", "sleep", "--width", "100",
                               "--height", "20").stdout
            self.assertIn(str(proc.pid), out)
            self.assertIn("sleep", out)
            j = self.snapshot_json("--filter", f"{proc.pid}")
            pids = [p["pid"] for p in j["processes"]]
            self.assertIn(proc.pid, pids)
            entry = [p for p in j["processes"] if p["pid"] == proc.pid][0]
            self.assertGreaterEqual(entry["rss_kb"], 0)
            self.assertGreaterEqual(entry["threads"], 1)
            self.assertEqual(entry["comm"], "sleep")
            self.assertIn(entry["state"], list("RSTZIDU?"))
            self.assertIsInstance(entry["cpu_pct"], (int, float))
        finally:
            self.stop_proc(proc)

    def test_json_schema_and_system_summary(self):
        j = self.snapshot_json("--limit", "30")
        self.assertEqual(j["tool"], "chtop")
        sysinfo = j["system"]
        for key in ["load", "cpu_pct", "ncores", "mem_total_kb", "mem_used_kb",
                    "mem_avail_kb", "uptime_s", "nproc", "nthreads", "nrunning", "nzombie"]:
            self.assertIn(key, sysinfo)
        self.assertEqual(len(sysinfo["load"]), 3)
        self.assertGreater(sysinfo["nproc"], 10)
        self.assertGreater(sysinfo["ncores"], 0)
        self.assertGreater(sysinfo["mem_total_kb"], 0)
        self.assertGreater(sysinfo["mem_used_kb"], 0)
        self.assertLessEqual(sysinfo["mem_used_kb"], sysinfo["mem_total_kb"])
        self.assertGreater(sysinfo["uptime_s"], 0)
        self.assertGreater(sysinfo["nthreads"], 0)
        self.assertEqual(len(j["processes"]), 30)
        for proc in j["processes"]:
            for key in ["pid", "ppid", "user", "comm", "state", "state_label", "cpu_pct",
                        "mem_pct", "rss_kb", "threads", "cpu_ns"]:
                self.assertIn(key, proc)
            self.assertGreater(proc["pid"], 0)
            self.assertGreaterEqual(proc["threads"], 1)
            self.assertIn(proc["state_label"], ["running", "sleeping", "stopped", "zombie",
                                                "idle", "uninterruptible", "other"])
        mine = self.snapshot_json("--filter", str(os.getpid()))
        self.assertIn(os.getpid(), [p["pid"] for p in mine["processes"]])

    def test_sort_orders(self):
        j = self.snapshot_json("--sort", "pid", "--limit", "50")
        pids = [p["pid"] for p in j["processes"]]
        self.assertEqual(pids, sorted(pids), "--sort pid must be ascending by default")
        j = self.snapshot_json("--sort", "mem", "--limit", "50")
        rss = [p["rss_kb"] for p in j["processes"]]
        self.assertEqual(rss, sorted(rss, reverse=True))
        j = self.snapshot_json("--sort", "threads", "--limit", "50")
        thr = [p["threads"] for p in j["processes"]]
        self.assertEqual(thr, sorted(thr, reverse=True))
        j = self.snapshot_json("--sort", "name", "--limit", "50")
        names = [p["comm"].lower() for p in j["processes"]]
        self.assertEqual(names, sorted(names), "--sort name is ascending by default")
        j = self.snapshot_json("--sort", "name", "--reverse", "--limit", "50")
        names = [p["comm"].lower() for p in j["processes"]]
        self.assertEqual(names, sorted(names, reverse=True), "--reverse flips the order")
        # snapshot header reflects the chosen sort key
        out = self.run_bin("--snapshot", "--sort", "mem", "--width", "100",
                           "--height", "10").stdout
        self.assertIn("sort: mem", out)

    def test_filter_and_user(self):
        proc = self.spawn_sleep(30)
        try:
            time.sleep(0.2)
            out = self.run_bin("--snapshot", "--filter", f"{proc.pid}", "--width", "100",
                               "--height", "12").stdout
            self.assertIn(str(proc.pid), out)
            self.assertIn("filter:", out.splitlines()[1])
            none = self.run_bin("--snapshot", "--filter", "zz-no-such-proc-zz", "--width", "100",
                                "--height", "12").stdout
            self.assertIn("no processes match", none)
            user = os.environ.get("USER", "")
            j = self.snapshot_json("--user", user, "--limit", "200")
            self.assertGreater(len(j["processes"]), 0)
            self.assertTrue(all(p["user"] == user for p in j["processes"]))
            none = self.run_bin("--snapshot", "--user", "no-such-user-xyz", "--width", "100",
                                "--height", "10").stdout
            self.assertIn("no processes match", none)
        finally:
            self.stop_proc(proc)

    def test_tree_view(self):
        parent = subprocess.Popen(["/bin/sh", "-c", "sleep 30 & wait"])
        try:
            time.sleep(0.3)
            j = self.snapshot_json("--tree", "--limit", "500")
            by_pid = {p["pid"]: p for p in j["processes"]}
            self.assertIn(parent.pid, by_pid)
            children = [p for p in j["processes"] if p["ppid"] == parent.pid]
            self.assertTrue(children, "sleep child of the sh wrapper not found")
            child = children[0]
            self.assertGreater(child["depth"], by_pid[parent.pid]["depth"])
            order = [p["pid"] for p in j["processes"]]
            self.assertLess(order.index(parent.pid), order.index(child["pid"]))
            # the first row is a root with depth 0
            self.assertEqual(j["processes"][0]["depth"], 0)
            out = self.run_bin("--snapshot", "--tree", "--width", "110", "--height", "12").stdout
            self.assertIn("COMMAND (tree, by pid)", out)
        finally:
            self.stop_proc(parent)

    def test_threads_view(self):
        script = (
            "import threading, time, sys\n"
            "def spin():\n"
            "    while True: time.sleep(0.01)\n"
            "for _ in range(3): threading.Thread(target=spin, daemon=True).start()\n"
            "print('ready', flush=True)\n"
            "time.sleep(30)\n"
        )
        proc = subprocess.Popen([sys.executable, "-c", script], stdout=subprocess.PIPE,
                                text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), "ready")
            out = self.run_bin("--threads", str(proc.pid)).stdout
            self.assertIn(f"Threads of PID {proc.pid}", out)
            self.assertIn("TID", out)
            rows = [l for l in out.splitlines()[2:] if l.strip()]
            self.assertGreaterEqual(len(rows), 4, "python process should expose >= 4 threads")
            j = json.loads(self.run_bin("--threads", str(proc.pid), "--json").stdout)
            self.assertEqual(j["pid"], proc.pid)
            self.assertGreaterEqual(len(j["threads"]), 4)
            for t in j["threads"]:
                self.assertGreater(t["tid"], 0)
                self.assertIn("name", t)
                self.assertIn(t["state"], list("RSTU?S"))
                self.assertGreaterEqual(t["cpu_ns"], 0)
            tids = [t["tid"] for t in j["threads"]]
            self.assertEqual(len(tids), len(set(tids)), "thread ids must be unique")
        finally:
            self.stop_proc(proc)
        p = self.run_bin("--threads", "999999", check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("no such process", p.stderr)

    def test_send_signal(self):
        proc = self.spawn_sleep(30)
        try:
            out = self.run_bin("--send-signal", "TERM", str(proc.pid)).stdout
            self.assertIn("sent SIGTERM", out)
            self.assertIn(f"PID {proc.pid}", out)
            rc = proc.wait(timeout=5)
            self.assertNotEqual(rc, 0)
        finally:
            self.stop_proc(proc)
        proc = self.spawn_sleep(30)
        try:
            j = json.loads(self.run_bin("--send-signal", "KILL", str(proc.pid), "--json").stdout)
            self.assertEqual(j["sent"], "SIGKILL")
            self.assertEqual(j["pid"], proc.pid)
            self.assertTrue(j["ok"])
            proc.wait(timeout=5)
        finally:
            self.stop_proc(proc)
        # negative paths
        p = self.run_bin("--send-signal", "NOPE", "1234", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown signal", p.stderr)
        p = self.run_bin("--send-signal", "TERM", "999999", check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("failed", p.stderr)
        p = self.run_bin("--send-signal", "TERM", "0", check=False)
        self.assertEqual(p.returncode, 2)

    def test_multiple_frames(self):
        p = self.run_bin("--frames", "3", "--delay", "0.2", "--width", "90", "--height", "12")
        lines = p.stdout.splitlines()
        self.assertIn("# frame 0", lines[0])
        self.assertIn("# frame 1", p.stdout)
        self.assertIn("# frame 2", p.stdout)
        self.assertEqual(p.stdout.count("# frame"), 3)
        self.assertGreaterEqual(p.stdout.count("chtop 1.0.0"), 3)
        self.assertIn("delay: 0.2s", p.stdout)

    def test_negative_options_and_limits(self):
        for args, code in [(["--sort", "bogus"], 2), (["--frobnicate"], 2),
                           (["--delay", "0.001", "--snapshot"], 0),
                           (["--snapshot", "--width", "5", "--height", "2"], 0),
                           (["--snapshot", "--limit", "1", "--width", "60", "--height", "8"], 0)]:
            p = self.run_bin(*args, check=False)
            self.assertEqual(p.returncode, code, f"{args}: {p.stderr}")
        p = self.run_bin("--snapshot", "--limit", "1", "--width", "60", "--height", "8")
        data_rows = [l for l in p.stdout.splitlines()[3:-1] if str(os.getpid()) in l]
        self.assertLessEqual(len(data_rows), 1)
        small = self.run_bin("--snapshot", "--width", "5", "--height", "2").stdout
        self.assertGreaterEqual(len(small.splitlines()), 8, "tiny sizes clamp to the minimum frame")


class ChtopInteractiveTests(ChtopBase):
    def _start(self, *extra, width=110, height=30):
        pid, fd = self.spawn_tui("-d", "0.4", *extra, width=width, height=height)
        out = self.strip_ansi(self.read_until(fd, "PID"))
        self.assertIn("chtop 1.0.0", out)
        return pid, fd

    def _quit(self, pid, fd):
        os.write(fd, b"q")
        rc = None
        end = time.time() + 6
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    os.read(fd, 65536)  # drain frames so the child never blocks on write
                except OSError:
                    pass
            wpid, status = os.waitpid(pid, os.WNOHANG)
            if wpid == pid:
                rc = os.waitstatus_to_exitcode(status)
                break
        if rc is None:
            try:
                os.kill(pid, signal.SIGKILL)
                os.waitpid(pid, 0)
            except OSError:
                pass
        self.assertEqual(rc, 0)
        try:
            os.close(fd)
        except OSError:
            pass

    def test_interactive_frame_and_quit(self):
        pid, fd = self._start()
        out = self.strip_ansi(self.read_pty(fd, 0.5))
        self.assertIn("CPU%", out)
        self.assertIn("COMMAND", out)
        self.assertIn("h Help", out)
        # at least one real process row with numeric pid, state and cpu columns
        self.assertRegex(out, r"\d+\s+\S+\s+running\s+\d+\.\d")
        # the terminal is restored on quit (leave alternate screen)
        os.write(fd, b"q")
        tail = self.read_pty(fd, 0.5)
        self.assertIn("\x1b[?1049l", tail)
        self.assertEqual(self.wait_exit(pid), 0)
        os.close(fd)

    def test_sort_menu_and_help_overlay(self):
        pid, fd = self._start()
        os.write(fd, b"s")
        out = self.strip_ansi(self.read_until(fd, "sort by"))
        self.assertIn("threads", out)
        os.write(fd, b"2")  # mem
        out = self.strip_ansi(self.read_until(fd, "sort: mem"))
        self.assertIn("sort: mem", out)
        os.write(fd, b"h")
        out = self.strip_ansi(self.read_until(fd, "toggle process tree view"))
        self.assertIn("chtop help", out)
        os.write(fd, b"x")  # closes help
        time.sleep(0.25)
        # tree toggle
        os.write(fd, b"t")
        out = self.strip_ansi(self.read_until(fd, "tree view on"))
        self.assertIn("tree view on", out)
        os.write(fd, b"t")
        self.read_until(fd, "tree view off")
        # delay + / -
        os.write(fd, b"+")
        out = self.strip_ansi(self.read_until(fd, "update delay 0.3s"))
        self.assertIn("update delay 0.3s", out)
        os.write(fd, b"-")
        self.read_until(fd, "update delay 0.4s")
        self._quit(pid, fd)

    def test_filter_prompt_and_clear(self):
        proc = self.spawn_sleep(31)
        try:
            pid, fd = self._start()
            os.write(fd, b"f")
            self.read_until(fd, "filter:")
            os.write(fd, b"sleep\r")
            out = self.strip_ansi(self.read_until(fd, "filter: sleep"))
            self.assertIn("filter: sleep", out)
            time.sleep(0.5)
            out = self.strip_ansi(self.read_pty(fd, 0.5))
            self.assertIn(str(proc.pid), out)
            os.write(fd, b"c")
            out = self.strip_ansi(self.read_until(fd, "filter cleared"))
            self.assertIn("filter cleared", out)
            self._quit(pid, fd)
        finally:
            self.stop_proc(proc)

    def test_thread_view_toggle(self):
        pid, fd = self._start()
        # filter to our own pid so the first row is this python test process
        os.write(fd, b"f")
        self.read_until(fd, "filter:")
        os.write(fd, f"{os.getpid()}\r".encode())
        self.read_until(fd, f"filter: {os.getpid()}")
        time.sleep(0.4)
        os.write(fd, b"T")
        out = self.strip_ansi(self.read_until(fd, "THREADS of PID"))
        self.assertIn(f"THREADS of PID {os.getpid()}", out)
        os.write(fd, b"T")
        out = self.strip_ansi(self.read_until(fd, "COMMAND"))
        self.assertIn("COMMAND", out)
        self._quit(pid, fd)

    def test_kill_menu_sends_signal(self):
        proc = self.spawn_sleep(60)
        try:
            pid, fd = self._start("--filter", str(proc.pid))
            time.sleep(0.3)
            out = self.strip_ansi(self.read_pty(fd, 0.4))
            self.assertIn(str(proc.pid), out)
            os.write(fd, b"k")
            out = self.strip_ansi(self.read_until(fd, "send signal"))
            self.assertIn("SIGTERM", out)
            os.write(fd, b"1")
            out = self.strip_ansi(self.read_until(fd, "confirm signal"))
            self.assertIn(f"Send SIGTERM to PID {proc.pid}", out)
            os.write(fd, b"y")
            out = self.strip_ansi(self.read_until(fd, f"sent SIGTERM to PID {proc.pid}"))
            self.assertIn("sent SIGTERM", out)
            proc.wait(timeout=5)
            self.assertIsNotNone(proc.returncode)
            self._quit(pid, fd)
        finally:
            self.stop_proc(proc)

    def test_interactive_requires_a_terminal(self):
        p = subprocess.run([BIN], stdin=subprocess.DEVNULL, capture_output=True, text=True,
                           timeout=10)
        self.assertEqual(p.returncode, 1)
        self.assertIn("needs a terminal", p.stderr)
        self.assertIn("--snapshot", p.stderr)

    def test_navigation_keys_in_pty(self):
        pid, fd = self._start()
        for key in [b"\x1b[B", b"\x1b[B", b"\x1b[A", b"\x1b[6~", b"\x1b[5~", b"\x1b[F", b"\x1b[H"]:
            os.write(fd, key)
            time.sleep(0.05)
        out = self.strip_ansi(self.read_pty(fd, 0.4))
        self.assertIn("chtop 1.0.0", out)  # still rendering after navigation
        self._quit(pid, fd)


if __name__ == "__main__":
    unittest.main()
