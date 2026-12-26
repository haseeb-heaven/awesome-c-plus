#!/usr/bin/env python3
"""Python text-reader baseline for theos-reader.

Modes mirror theos-reader's own headless modes:
  theos_reader_py.py FILE --stats          open + line index (cold CLI timing)
  theos_reader_py.py FILE --bench-scroll N time N frames of 42-row layout
  theos_reader_py.py FILE                  Tkinter reader window (GUI baseline)
"""
import json
import sys
import time


class Reader:
    def __init__(self, path):
        with open(path, "r", errors="replace") as f:
            self.text = f.read()
        self.bytes = len(self.text.encode("utf-8"))
        self.lines = self.text.splitlines()
        self.offsets = []
        off = 0
        for line in self.lines:
            self.offsets.append((off, len(line)))
            off += len(line) + 1
        self.chapters = [i for i, line in enumerate(self.lines)
                         if line.startswith("#") or line.startswith("##")]

    def layout(self, top, rows=42, cols=80):
        out = []
        n = len(self.lines)
        for r in range(rows):
            idx = (top + r) % n if n else 0
            off, length = self.offsets[idx]
            s = self.lines[idx]
            style = 2 if s.startswith("#") else 0
            t = s[:cols]
            out.append((off, len(t), style, len(s) - len(t)))
        return out


def main():
    path = sys.argv[1]
    mode = sys.argv[2] if len(sys.argv) > 2 else "--gui"
    if mode == "--stats":
        r = Reader(path)
        print(json.dumps({"bytes": r.bytes, "lines": len(r.lines),
                          "chapters": len(r.chapters)}))
        return
    if mode == "--bench-scroll":
        n = int(sys.argv[3]) if len(sys.argv) > 3 else 2000
        r = Reader(path)
        # warm-up
        for i in range(100):
            r.layout(i)
        samples = []
        rows_total = 0
        batch = 100
        for _ in range(n // batch):
            t0 = time.perf_counter()
            for k in range(batch):
                out = r.layout(k * 7)
                rows_total += len(out)
                _ = out[-1][0] + out[-1][1]
            samples.append((time.perf_counter() - t0) * 1e6 / batch)
        samples.sort()
        avg = sum(samples) / len(samples)
        p50 = samples[len(samples) // 2]
        p95 = samples[min(len(samples) - 1, int(len(samples) * 0.95))]
        print(f"frames={len(samples) * batch} rows_per_frame=42 avg_us={avg:.3f} "
              f"p50_us={p50:.3f} p95_us={p95:.3f} max_us={samples[-1]:.3f} "
              f"rows_per_sec={rows_total / (sum(samples) * batch) * 1e6:.1f}")
        return
    # GUI (Tk window cannot enter mainloop in this non-interactive session, so
    # the window is constructed, populated and the process then holds idle)
    import tkinter as tk
    r = Reader(path)
    root = tk.Tk()
    root.title("theos-py-baseline - Tkinter reader")
    txt = tk.Text(root, width=80, height=42)
    txt.pack(fill="both", expand=True)
    txt.insert("1.0", "\n".join(r.lines[:42]))
    print("READY", flush=True)
    time.sleep(60)


if __name__ == "__main__":
    main()
