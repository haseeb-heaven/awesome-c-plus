#!/usr/bin/env python3
"""Generate the fixed CLI benchmark corpus (deterministic, no external data).

Usage: gen_corpus.py [OUTPUT_DIR]

Creates:
  tree/dNN/file_NNN.{txt,log,md}  ~10 MiB of text, every 37th line has needle_7f3a
  records.tsv                     400,000 rows of "id<TAB>group<TAB>value<TAB>tag"
  data.json                       60,000 JSON objects in an array
"""

import json
import os
import random
import sys

SEED = 0xC0FFEE
DIRS = 24
FILES_PER_DIR = 24
LINES_PER_FILE = 420
RECORD_ROWS = 400_000
JSON_ROWS = 60_000
NEEDLE = "needle_7f3a"
WORDS = (
    "alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima "
    "mike november oscar papa quebec romeo sierra tango uniform victor whiskey "
    "xray yankee zulu amber basalt cobalt dune ember fjord granite harbor iris"
).split()
TAGS = ["core", "edge", "batch", "stream", "cold", "hot"]


def gen_tree(root: str) -> None:
    rng = random.Random(SEED)
    for di in range(DIRS):
        d = os.path.join(root, "tree", f"d{di:02d}")
        os.makedirs(d, exist_ok=True)
        for fi in range(FILES_PER_DIR):
            ext = ("txt", "log", "md")[fi % 3]
            path = os.path.join(d, f"file_{di:02d}_{fi:03d}.{ext}")
            lines = []
            for li in range(LINES_PER_FILE):
                if (di * FILES_PER_DIR * LINES_PER_FILE + fi * LINES_PER_FILE + li + di) % 37 == 0:
                    lines.append(f"{li:04d} {NEEDLE} match={li * 7 % 1000} level={'warn' if li % 2 else 'info'}\n")
                else:
                    w = [rng.choice(WORDS) for _ in range(5)]
                    lines.append(f"{li:04d} {' '.join(w)} n={rng.randrange(100000)}\n")
            with open(path, "w", encoding="utf-8") as fh:
                fh.writelines(lines)


def gen_records(path: str) -> None:
    rng = random.Random(SEED + 1)
    groups = ["g%02d" % i for i in range(26)]
    with open(path, "w", encoding="utf-8") as fh:
        for i in range(RECORD_ROWS):
            fh.write(f"{i}\t{rng.choice(groups)}\t{rng.randrange(1000)}\t{rng.choice(TAGS)}\n")


def gen_json(path: str) -> None:
    rng = random.Random(SEED + 2)
    rows = []
    for i in range(JSON_ROWS):
        rows.append({
            "id": i,
            "name": f"{rng.choice(WORDS)}-{i:05d}",
            "score": rng.randrange(100),
            "active": i % 3 == 0,
            "tags": [rng.choice(TAGS) for _ in range(2)],
        })
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(rows, fh, separators=(",", ":"))
        fh.write("\n")


def main() -> int:
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "corpus")
    os.makedirs(out, exist_ok=True)
    gen_tree(out)
    gen_records(os.path.join(out, "records.tsv"))
    gen_json(os.path.join(out, "data.json"))
    print(f"corpus written to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
