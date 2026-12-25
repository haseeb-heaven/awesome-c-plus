#!/usr/bin/env python3
"""Deterministically generate the ~1000-line Python sample used by tests and
the benchmark.  The output is valid Python 3 and exercises most of the grammar
the C+ parser supports.

Usage: gen_sample.py [output.py]
"""
import sys

HEADER = '''"""Generated sample module for the python-parser corpus.

This file is produced by tests/python-parser/gen_sample.py and is checked in so
tests and benchmarks parse a stable, sizeable input.
"""
from __future__ import annotations

import math
import os.path
from collections import defaultdict, OrderedDict as OD

MODULE_NAME = "sample_1000"
LIMITS = {"small": 10, "medium": 100, "large": 1000}
FLAGS = {"verbose", "strict", "dry-run"}
'''


def gen_function(i):
    return f'''

def compute_{i}(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch {i}."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % {i % 7 + 2} == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {{k: v for k, v in options.items() if k != "secret"}}
    label = f"batch-{i}" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker{i}:
    """A small worker class for batch {i}."""

    kind = "worker"
    retries = {i % 5}

    def __init__(self, name, limit={i + 3}):
        self.name = name
        self.limit = limit
        self.state = {{"done": 0, "failed": 0}}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {{"name": self.name, "done": self.state["done"]}}

    def __repr__(self):
        return f"Worker{i}({{self.name!r}}, limit={{self.limit}})"


def pipeline_{i}(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)
'''


def gen_main(n):
    calls = "\n".join(
        f"    values = [((k * {i + 1}) % 17) - 5 for k in range(1, 9)]\n"
        f"    total += compute_{i}(values, scale={i % 3 + 2}, offset=1, tag=\"t{i}\")\n"
        f"    worker = Worker{i}(\"w{i}\")\n"
        f"    totals.append(worker.run([[1, 2], None, [3]][0]))"
        for i in range(n))
    return f'''

def build_totals():
    total = 0
    totals = []
{calls}
    return total, totals


if __name__ == "__main__":
    total, totals = build_totals()
    print("total", total, "workers", len(totals))
    for key, value in LIMITS.items():
        print(key, value)
    try:
        answer = total / 0
    except ZeroDivisionError:
        answer = None
    assert answer is None, "division should fail"
    while total > 0:
        total -= 7
    flags = FLAGS | {{"extra"}}
    print(sorted(flags), math.floor(1.5))
'''


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "corpus/sample_1000.py"
    n = 12
    parts = [HEADER]
    for i in range(n):
        parts.append(gen_function(i))
    parts.append(gen_main(n))
    text = "".join(parts)
    with open(out, "w") as fh:
        fh.write(text)
    print(f"wrote {out}: {text.count(chr(10))} lines, {len(text)} bytes")


if __name__ == "__main__":
    main()
