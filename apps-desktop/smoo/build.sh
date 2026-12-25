#!/usr/bin/env bash
# Build smoo (C+ piece-table text editor).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
  export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

case "$(uname -s)" in
  Darwin)
    # Compile the AppKit/ObjC shim with clang, link it into the C+ binary.
    # The C+ file is plain-C style (arena/owner code that the 0.3.3 alpha
    # ownership analyzer rejects), so the driver is invoked with --legacy-c.
    clang -c "$HERE/src/text_editor.m" -fobjc-arc -o "$HERE/bin/text_editor.o"
    "$CPLUS" build "$HERE/src/smoo_core.cp" --release --legacy-c \
      -o "$HERE/bin/smoo" -- "$HERE/bin/text_editor.o" -framework Cocoa -framework AppKit
    mkdir -p "$REPO/dist/smoo"
    cp "$HERE/bin/smoo" "$REPO/dist/smoo/smoo-macos-arm64"
    ;;
  *)
    # Linux: headless piece-table build (----selftest works; GUI shim is macOS only).
    "$CPLUS" build "$HERE/src/smoo_core.cp" --release --legacy-c -o "$HERE/bin/smoo"
    ;;
esac

echo "built $HERE/bin/smoo"
