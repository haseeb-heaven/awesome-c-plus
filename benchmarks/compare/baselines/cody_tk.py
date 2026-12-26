#!/usr/bin/env python3
"""Tkinter text-editor baseline for cody (same role: open a text file, edit, save).

Usage:
  cody_tk.py [file]              open the editor window (GUI baseline)
  cody_tk.py --edit-bench FILE   in-process edit workload (150 KB insert, delete,
                                 undo, save) timed with perf_counter
"""
import os
import sys
import time
import tkinter as tk


def run_gui(path):
    root = tk.Tk()
    root.title("cody-py-baseline - Tkinter text editor")
    text = tk.Text(root, undo=True)
    text.pack(fill="both", expand=True)
    if path:
        with open(path, "r", errors="replace") as f:
            text.insert("1.0", f.read())
    status = tk.Label(root, anchor="w")
    status.pack(fill="x")
    status.config(text=f"{path or 'untitled'}  {len(text.get('1.0', 'end-1c'))} chars")
    print("READY", flush=True)
    time.sleep(60)


def run_edit_bench(path):
    root = tk.Tk()
    root.withdraw()
    text = tk.Text(root, undo=True)
    with open(path, "r", errors="replace") as f:
        original = f.read()
    t0 = time.perf_counter()
    text.insert("1.0", original)
    n = len(original)
    text.insert("end", "X" * (150 * 1024))
    text.delete("1.0", "1.0 + 50 lines")
    text.edit_undo()
    text.edit_undo()
    out = "/tmp/cody_tk_bench_out.txt"
    with open(out, "w") as f:
        f.write(text.get("1.0", "end-1c"))
    dt = (time.perf_counter() - t0) * 1000.0
    os.unlink(out)
    print(f"edit_bench_ms={dt:.2f} source_bytes={n}")
    root.destroy()


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "--edit-bench":
        run_edit_bench(sys.argv[2])
    else:
        run_gui(sys.argv[1] if len(sys.argv) > 1 else None)
