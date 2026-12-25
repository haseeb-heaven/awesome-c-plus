#!/usr/bin/env python3
"""Python curses baseline for catatui: a minimal dashboard frame renderer.

Draws a dashboard-like frame (title box, two gauge+sparkline panels, a table,
a list and a footer) into a curses window inside a pty, N times, and reports
the elapsed time and peak RSS. The frame content mirrors the shape of the
catatui dashboard: real widgets, real curses drawing and a real refresh per
frame (ncurses does the ANSI diffing internally).

Usage: py_curses_frames.py <frames> <width> <height> <result.json>
"""
import curses
import json
import math
import os
import resource
import sys
import time

FRAMES = int(sys.argv[1])
WIDTH = int(sys.argv[2])
HEIGHT = int(sys.argv[3])
RESULT = sys.argv[4]

SPARK = " .:-=+*#%@"
PROC_NAMES = ["cplus", "python-parser", "cplusdb", "rivet-actors", "stillroom", "catatui",
              "cpip", "uq", "mu", "claude", "dockerd", "WindowServer"]
PROC_USERS = ["haseeb", "haseeb", "haseeb", "root", "haseeb", "haseeb", "haseeb", "haseeb",
              "haseeb", "haseeb", "root", "haseeb"]
EVENTS = ["net: no sockets opened (offline demo)", "fs: /tmp scratch 4.2 MB free",
          "cpu: load average 0.42 -> 0.51", "gc: cell arena reused, 0 leaks",
          "input: arrow keys move selection", "key: 'p' pauses, 'q' quits",
          "render: 0 full redraws, all diffs", "actor: mailbox drained (12 msgs)",
          "db: log replayed, 36 commits"]
FOOTER = " p:pause  q:quit  arrows:select  ·  catatui live dashboard  ·  frame %05d"


def sim(seed, frame):
    a = ((seed + 1) * 2654435761 & 0xFFFF) / 65535.0
    b = ((seed + 7) * 40503 + frame * 7919 & 0xFFFF) / 65535.0
    v = 0.5 + 0.30 * a * math.cos(frame * 0.21 + a * 6.28) + 0.20 * b
    return max(0.02, min(0.99, v))


def draw(win, frame):
    h, w = win.getmaxyx()
    win.erase()
    win.box()
    win.addnstr(0, 2, " catatui · live dashboard ", max(1, w - 4), curses.A_BOLD)

    inner_x, inner_y = 1, 1
    inner_w, inner_h = w - 2, h - 2

    if inner_w < 24 or inner_h < 6:
        win.addnstr(inner_y, inner_x, "catatui: terminal too small", max(1, inner_w - 1))
        return

    top_h = 6 if inner_h >= 14 else max(3, inner_h // 3)
    top_h = min(top_h, inner_h - 1)
    half = inner_w // 2
    bar_w = max(8, half - 6)

    # CPU panel
    load = 0.25 + 0.65 * sim(0, frame)
    filled = int(bar_w * load)
    gauge = "[" + "#" * filled + "." * (bar_w - filled) + "]"
    win.addnstr(inner_y, inner_x + 2, " CPU ", max(1, half - 4), curses.A_DIM)
    win.addnstr(inner_y + 1, inner_x + 1, gauge + f" {int(load * 100):3d}%", max(1, half - 2),
                curses.A_BOLD | curses.color_pair(1))
    spark = "".join(SPARK[int(sim(11, frame - i) * (len(SPARK) - 1))] for i in range(min(48, max(1, half - 2))))
    win.addnstr(inner_y + 2, inner_x + 1, spark, max(1, half - 2), curses.color_pair(2))

    # Memory panel
    mem = 0.44 + 0.22 * sim(3, frame // 3)
    mfilled = int(bar_w * mem)
    mgauge = "[" + "=" * mfilled + "-" * (bar_w - mfilled) + "]"
    win.addnstr(inner_y, inner_x + half + 2, " Memory ", max(1, half - 4), curses.A_DIM)
    win.addnstr(inner_y + 1, inner_x + half + 1, mgauge + f" {int(mem * 100):3d}%", max(1, half - 2),
                curses.A_BOLD | curses.color_pair(3))
    mspark = "".join(SPARK[int(sim(23, frame // 2 - i) * (len(SPARK) - 1))] for i in range(min(48, max(1, half - 2))))
    win.addnstr(inner_y + 2, inner_x + half + 1, mspark, max(1, half - 2), curses.color_pair(4))

    rows_y = inner_y + top_h
    bottom = inner_y + inner_h - 1
    half2 = inner_w // 2

    # Table: 12 process rows with header
    win.addnstr(rows_y, inner_x + 2, " Processes ", max(1, half2 - 4), curses.A_DIM)
    win.addnstr(rows_y + 1, inner_x + 1, "PID   NAME           USER    CPU%", max(1, half2 - 2),
                curses.A_BOLD | curses.color_pair(1))
    for i in range(min(12, max(0, bottom - rows_y - 2))):
        y = rows_y + 2 + i
        pid = 1000 + i * 137 + (frame % 7)
        cpu = sim(40 + i, frame) * 24.0
        row = f"{pid:<6}{PROC_NAMES[i]:<15}{PROC_USERS[i]:<8}{cpu:>4.1f}"
        attr = curses.A_REVERSE if i == 0 else curses.A_NORMAL
        win.addnstr(y, inner_x + 1, row[: half2 - 2], half2 - 2, attr)

    # Events list: 9 rows
    win.addnstr(rows_y, inner_x + half2 + 2, " Events ", max(1, inner_w - half2 - 4), curses.A_DIM)
    for i in range(min(9, max(0, bottom - rows_y - 1))):
        y = rows_y + 1 + i
        ev = EVENTS[(i + frame // 8) % len(EVENTS)]
        win.addnstr(y, inner_x + half2 + 1, ev[: max(1, inner_w - half2 - 2)],
                    max(1, inner_w - half2 - 2), curses.A_NORMAL)

    # Footer
    win.addnstr(bottom, inner_x + 1, (FOOTER % frame)[: inner_w - 2], max(1, inner_w - 2),
                curses.A_DIM)
    win.noutrefresh()
    curses.doupdate()


def main():
    os.environ.setdefault("TERM", "xterm-256color")
    scr = curses.initscr()
    try:
        curses.noecho()
        curses.cbreak()
        curses.curs_set(0)
        scr.nodelay(True)
        curses.start_color()
        curses.use_default_colors()
        for i, fg in enumerate((curses.COLOR_GREEN, curses.COLOR_CYAN, curses.COLOR_YELLOW, curses.COLOR_MAGENTA), 1):
            curses.init_pair(i, fg, -1)
        win = curses.newwin(HEIGHT, WIDTH, 0, 0)
        draw(win, 0)
        t0 = time.perf_counter()
        for frame in range(1, FRAMES + 1):
            draw(win, frame)
        elapsed = time.perf_counter() - t0
    finally:
        curses.endwin()
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    if sys.platform == "darwin":
        rss_kb = rss // 1024
    else:
        rss_kb = rss
    with open(RESULT, "w") as f:
        json.dump({"frames": FRAMES, "width": WIDTH, "height": HEIGHT,
                   "seconds": elapsed, "fps": FRAMES / elapsed if elapsed else 0.0,
                   "rss_kb": rss_kb}, f)


if __name__ == "__main__":
    main()
