#!/usr/bin/env python3
"""End-to-end tests for the Modern C+ sysmon port of Goose sysmon."""
import fcntl
import os
import pty
import re
import select
import struct
import subprocess
import termios
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "sysmon")
BIN = os.path.join(APP, "bin", "sysmon")
GOOSE = os.path.expanduser("~/.capy/work/goose-bins/sysmon-macos-arm64")


@pytest.fixture(scope="session")
def binary():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)
    return BIN


def run(*args):
    return subprocess.run([BIN, *args], capture_output=True)


def ansi_grid(raw, width=96, height=28):
    """Replay a truecolor ANSI stream with CUP/SGR into a text grid."""
    text = raw.decode("utf-8", "replace")
    grid = [[" "] * width for _ in range(height)]
    r = c = 0
    i = 0
    while i < len(text):
        ch = text[i]
        if ch == "\x1b":
            m = re.match(r"\x1b\[([0-9;?]*)([A-Za-z])", text[i:])
            if m:
                params, final = m.group(1), m.group(2)
                i += m.end()
                if final == "H":
                    parts = params.split(";") if params else ["1", "1"]
                    r = int(parts[0] or 1) - 1
                    c = int(parts[1] or 1) - 1 if len(parts) > 1 else 0
                elif final == "J":
                    grid = [[" "] * width for _ in range(height)]
                continue
            i += 1
            continue
        if ch == "\n":
            r += 1
            c = 0
            i += 1
            continue
        if 0 <= r < height and 0 <= c < width:
            grid[r][c] = ch
        c += 1
        i += 1
    return ["".join(row).rstrip() for row in grid]


def test_self_test(binary):
    p = run("--test")
    assert p.returncode == 0
    assert p.stdout.decode() == (
        "PASS sysmon (native OS probes, CPU/RAM/Disk/Proc telemetry, formatting, headless TUI)\n\n"
    )


def test_once_summary(binary):
    p = run("--once")
    assert p.returncode == 0
    out = p.stdout.decode()
    lines = [l for l in out.split("\n") if l != ""]
    assert lines[0].startswith("HEAVEN SYSMON — ")
    assert "(" in lines[0] and ")" in lines[0]
    assert re.match(r"^CPU   : .+ \(\d+P / \d+L\)  \|  Usage: \d+\.\d% \(User \d+\.\d%, Sys \d+\.\d%\)$",
                    lines[1])
    assert re.match(r"^Uptime: .+?  \|  Load: \d+\.\d, \d+\.\d, \d+\.\d  \|  Procs: \d+$",
                    lines[2])
    assert re.match(r"^RAM   : \d+\.\d (GiB|MiB) / \d+\.\d (GiB|MiB)  \(App .+, Wired .+, "
                    r"Compr .+, Cached .+, Free .+\)$", lines[3])
    assert lines[4].startswith("Swap  : ")
    assert lines[5] == "Disks :"
    assert lines[-1] != ""
    assert "Top Processes:" in lines
    disk_lines = [l for l in lines if re.match(r"^  /\S*  .+ / .+ \(\d+\.\d%, Free .+\)$", l)]
    assert len(disk_lines) >= 1
    proc_lines = [l for l in lines if "\tCPU " in l]
    assert 1 <= len(proc_lines) <= 8
    assert all("\t" in l for l in proc_lines)


def test_ansi_dump_layout(binary):
    p = run("--ansi-dump")
    assert p.returncode == 0
    raw = p.stdout
    assert b"\x1b[0;38;2;" in raw or b"\x1b[0;1;38;2;" in raw
    grid = ansi_grid(raw)
    assert grid[0].startswith("┌─  HEAVEN SYSMON  ─")
    assert "CPU:" in grid[3] and "Memory & Swap" in grid[3]
    assert "Total" in grid[4] and "RAM" in grid[4]
    assert "Graph" in grid[5]
    assert "C00" in grid[7] and "C01" in grid[7]
    assert "Storage & Disks" in grid[13]
    # The disks panel grows with the host's mount count (one to three rows), so
    # the processes panel header sits lower on hosts with more disks than the
    # macOS capture. Locate it by title instead of a fixed row.
    proc_rows = [i for i, line in enumerate(grid) if "Top Processes (Sort: MEM)" in line]
    assert len(proc_rows) == 1, grid
    proc_y = proc_rows[0]
    assert 14 <= proc_y <= 25, grid
    header = grid[proc_y + 1]
    assert "PID" in header and "PROCESS NAME" in header and "CPU TIME" in header, grid
    assert "Q:Quit" in grid[27] and "LIVE 1.0s" in grid[27]
    blob = "\n".join(grid)
    assert "█" in blob and "░" in blob
    assert any(ch in blob for ch in "▁▂▃▄▅▆▇█")


def test_ansi_dump_colors(binary):
    p = run("--ansi-dump")
    raw = p.stdout.decode("utf-8", "replace")
    # Cyber Dark panel background and title colors.
    assert "48;2;17;22;34m" in raw
    assert "38;2;125;211;252" in raw
    assert "38;2;56;189;248" in raw
    assert "48;2;130;190;255m" in raw  # selected status bar


def test_live_tui_via_pty(binary):
    pid, fd = pty.fork()
    if pid == 0:
        os.execv(BIN, [BIN])
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 28, 96, 0, 0))
    chunks = []

    def drain(duration):
        end = time.time() + duration
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                try:
                    chunks.append(os.read(fd, 65536))
                except OSError:
                    break

    drain(0.8)
    os.write(fd, b"t")
    drain(0.4)
    os.write(fd, b"c")
    drain(0.4)
    os.write(fd, b"p")
    drain(0.3)
    os.write(fd, b"q")
    drain(0.4)
    _, status = os.waitpid(pid, 0)
    assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0
    data = b"".join(chunks).decode("utf-8", "replace")
    assert "\x1b[?1049h" in data  # alternate screen
    assert "HEAVEN SYSMON" in data
    assert "Theme: Nord" in data
    assert "PAUSED" in data
    assert "\x1b[?1049l" in data  # terminal restored


def test_requires_tty_without_flags(binary):
    p = subprocess.run([BIN], capture_output=True)
    assert p.returncode == 1
    assert b"requires an interactive terminal" in p.stderr


@pytest.mark.skipif(not os.path.isfile(GOOSE), reason="Goose original binary not present")
def test_differential_test_flag_against_goose(binary):
    a = subprocess.run([BIN, "--test"], capture_output=True)
    b = subprocess.run([GOOSE, "--test"], capture_output=True)
    assert (a.returncode, a.stdout) == (b.returncode, b.stdout)
