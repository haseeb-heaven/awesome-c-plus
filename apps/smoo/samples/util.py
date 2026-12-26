#!/usr/bin/env python3
"""Small helpers used by the smoo demo workspace."""
import os
from pathlib import Path

TEXT_EXTS = {".txt", ".md", ".py", ".c", ".cp", ".js", ".json", ".sh"}


def count_words(path: str) -> int:
    # read the file and count whitespace-separated words
    with open(path, "r", encoding="utf-8") as fh:
        return len(fh.read().split())


def scan(folder: str):
    """Yield every text file under folder."""
    for root, _dirs, files in os.walk(folder):
        for name in files:
            if Path(name).suffix in TEXT_EXTS:
                yield os.path.join(root, name)


if __name__ == "__main__":
    for p in scan("."):
        print(f"{count_words(p):6d}  {p}")
