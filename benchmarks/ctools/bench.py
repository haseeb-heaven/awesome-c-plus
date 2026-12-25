#!/usr/bin/env python3
"""Run the shared digest-checked benchmark harness for ctools only.

Located here so `scripts/bench-all.sh` discovers this port like every other
benchmark folder; the implementation lives in benchmarks/cli-ports/bench.py.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
HARNESS = os.path.join(ROOT, "benchmarks", "cli-ports", "bench.py")

if __name__ == "__main__":
    args = sys.argv[1:] or ["--tool", "ctools"]
    sys.exit(subprocess.call([sys.executable, HARNESS, *args]))
