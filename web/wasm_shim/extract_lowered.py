#!/usr/bin/env python3
"""Extract the lowered C+ sources from a `c+ -E` preprocessed file.

`c+ --emit-c` leaves the inlined `.hp` contents in temp headers that are gone
by the time the compiler exits, so the smaller wasm targets inline headers
with flatten_hp.py before lowering. The 3D formula-cplus header tree is too
large for the C+ frontend when lowered from that flattened file (the compiler
traps), so its wasm build instead lowers with `c+ -E` (fully preprocessed
output) and this script keeps the lowering prelude plus the C+ project
sources, dropping every host libc/SDK header include. The wasm compile adds
the freestanding mini-libc headers from web/wasm_shim itself.

Usage: extract_lowered.py <preprocessed.i> <out.c>
"""
import re
import sys

MARK = re.compile(r'^#\s+(\d+)\s+"([^"]*)"')
SHIM_INCLUDES = (
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include <string.h>\n"
    "#include <math.h>\n"
    "#include <stdint.h>\n"
    "#include <stddef.h>\n"
)


def keep(path):
    if path.endswith(".hp") or path.endswith(".cp"):
        return True
    if ".cplus-tmp" in path:
        return True
    if "/T/cplus-hp-" in path:
        return True
    return False


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    src, dst = argv[1], argv[2]
    keep_lines = False
    out = []
    with open(src, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = MARK.match(line)
            if m:
                keep_lines = keep(m.group(2))
                continue
            if keep_lines:
                out.append(line)
    with open(dst, "w", encoding="utf-8") as f:
        f.write(SHIM_INCLUDES)
        f.writelines(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
