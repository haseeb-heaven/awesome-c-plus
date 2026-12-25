#!/usr/bin/env bash
# Build crow-flock. macOS: AppKit window shim + C+ game. Linux: headless binary.
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin" "$DIR/build"
if [ "$(uname -s)" = "Darwin" ]; then
  clang -c "$DIR/src/mac_window.m" -o "$DIR/build/mac_window.o" -fobjc-arc -Wno-deprecated-declarations
  "$CPLUS" build "$DIR/src/main.cp" --release --no-werror -ffp-contract=off -o "$DIR/bin/crow-flock" -- "$DIR/build/mac_window.o" -framework Cocoa -lm
else
  clang -c "$DIR/src/mac_window_stub.c" -o "$DIR/build/mac_window.o"
  "$CPLUS" build "$DIR/src/main.cp" --release --no-werror -ffp-contract=off -o "$DIR/bin/crow-flock" -- "$DIR/build/mac_window.o" -lm
fi
echo "built $DIR/bin/crow-flock"

# Optional WebAssembly target: freestanding core (clang --target=wasm32).
if clang --target=wasm32 -x c -O2 -ffp-contract=off -nostdlib -Wl,--no-entry -Wl,--initial-memory=2097152 \
        -Wl,--max-memory=16777216 -o "$DIR/bin/flock.wasm" "$DIR/wasm/flock_wasm.cp" 2>/dev/null; then
  echo "built $DIR/bin/flock.wasm"
else
  echo "note: wasm32 target unavailable in this clang; skipped bin/flock.wasm"
fi
