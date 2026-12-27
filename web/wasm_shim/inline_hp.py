#!/usr/bin/env python3
"""Inline transient `cplus-hp-*.h` includes left in `c+ --emit-c` output.

C+ 0.4.0 rewrites `.hp` includes to short-lived temp headers (`cplus-hp-*.h`
under TMPDIR) and deletes them when the compiler exits; build-wasm.sh
snapshots them while c+ runs, then this script splices their contents into
the emitted C so the wasm backend can compile it self-contained. Nested
`cplus-hp-*.h` includes are handled recursively.

Usage: inline_hp.py <emitted.c>
"""
import os
import re
import sys

HP_INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]*cplus-hp-[^"]*)"')


def inline(path, seen, out):
    real = os.path.abspath(path)
    if real in seen:
        return
    seen.add(real)
    with open(real, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = HP_INCLUDE.match(line)
            if m:
                inline(m.group(1), seen, out)
            else:
                out.append(line)
    seen.discard(real)


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    src = argv[1]
    out = []
    with open(src, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = HP_INCLUDE.match(line)
            if m:
                inline(m.group(1), set(), out)
            else:
                out.append(line)
    with open(src, "w", encoding="utf-8") as f:
        f.writelines(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
