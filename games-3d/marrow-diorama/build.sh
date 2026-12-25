#!/usr/bin/env bash
# Build marrow-diorama. macOS: AppKit window shim + C+ game. Linux: headless binary.
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin" "$DIR/build"
if [ "$(uname -s)" = "Darwin" ]; then
  clang -c "$DIR/src/mac_window.m" -o "$DIR/build/mac_window.o" -fobjc-arc -Wno-deprecated-declarations
  "$CPLUS" build "$DIR/src/main.cp" --release --no-werror -o "$DIR/bin/marrow-diorama" -- "$DIR/build/mac_window.o" -framework Cocoa -lm
else
  clang -c "$DIR/src/mac_window_stub.c" -o "$DIR/build/mac_window.o"
  "$CPLUS" build "$DIR/src/main.cp" --release --no-werror -o "$DIR/bin/marrow-diorama" -- "$DIR/build/mac_window.o" -lm
fi
echo "built $DIR/bin/marrow-diorama"
