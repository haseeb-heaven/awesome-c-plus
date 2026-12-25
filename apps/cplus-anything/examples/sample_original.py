"""A realistic Python helper that the checker flags before a C+ port.

Run:  bin/cplus-anything scan examples/sample_original.py
"""
from typing import Any


def top_words(lines, cache={}):
    counts = {}
    try:
        for line in lines[1:]:
            for word in line.lower().split():
                key = word.strip(".,!?")
                if not key:
                    continue
                counts[key] = counts.get(key, 0) + 1
    except TypeError:
        return []
    items = sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))
    return [w for w, _ in items[:5]]
