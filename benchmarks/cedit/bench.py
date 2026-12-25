#!/usr/bin/env python3
"""Benchmark for cedit: headless HTML export timings over a 160-block doc."""
import hashlib
import os
import platform
import statistics
import subprocess
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps-desktop", "cedit")
BIN = os.path.join(PROJ, "bin", "cedit")
REPEATS = int(os.environ.get("BENCH_REPEATS", "7"))
MD = """# Benchmark

A paragraph with **bold**, *italic* and `code`.

- one
- two
- three

```
int main(void) { return 0; }
```
"""


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "doc.md")
        out = os.path.join(tmp, "doc.html")
        with open(src, "w") as f:
            f.write(MD * 40)
        times = []
        digest = ""
        for _ in range(REPEATS):
            t0 = time.perf_counter()
            subprocess.run([BIN, "--export", src, out], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            times.append((time.perf_counter() - t0) * 1000.0)
            digest = hashlib.sha256(open(out, "rb").read()).hexdigest()
        print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
        print("tool: cedit --export (160 markdown blocks -> HTML)")
        print(f"repeats: {REPEATS}")
        print(f"min: {min(times):.2f} ms")
        print(f"median: {statistics.median(times):.2f} ms")
        print(f"max: {max(times):.2f} ms")
        print(f"output sha256: {digest}")


if __name__ == "__main__":
    main()
