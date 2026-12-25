#!/usr/bin/env python3
"""Flatten C+ .hp header includes into one source file for --emit-c.

`c+ --emit-c` rewrites each `.hp` include to a temporary header path and
deletes that temp file when it exits, so the emitted C cannot be compiled
later.  The wasm build compiles that emitted C in a second step, so this
script textually inlines every `#include "*.hp"` (keeping the include guards
in the headers) before lowering.  System headers and plain `.h` includes are
left untouched.

Usage: flatten_hp.py <root-source> <out-source> [-I dir ...]
"""
import os
import re
import sys

INC_RE = re.compile(r'^\s*#\s*include\s+"([^"]+\.hp)"')


def expand(path, include_dirs, seen, out):
    real = os.path.abspath(path)
    if real in seen:
        return
    seen.add(real)
    with open(real, encoding="utf-8") as f:
        lines = f.readlines()
    for line in lines:
        m = INC_RE.match(line)
        if not m:
            out.append(line)
            continue
        target = m.group(1)
        candidates = [os.path.join(os.path.dirname(real), target)]
        candidates += [os.path.join(d, target) for d in include_dirs]
        found = next((c for c in candidates if os.path.isfile(c)), None)
        if found is None:
            out.append(line)
            continue
        out.append('/* -- %s -- */\n' % target)
        expand(found, include_dirs, seen, out)
        out.append('/* -- end %s -- */\n' % target)
    seen.discard(real)


def main(argv):
    if len(argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    root, dest = argv[1], argv[2]
    include_dirs = []
    i = 3
    while i < len(argv):
        if argv[i] == "-I" and i + 1 < len(argv):
            include_dirs.append(argv[i + 1])
            i += 2
        else:
            i += 1
    out = []
    expand(root, include_dirs, set(), out)
    with open(dest, "w", encoding="utf-8") as f:
        f.writelines(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
