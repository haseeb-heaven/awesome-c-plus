#!/usr/bin/env bash
# Build smoo (C+ piece-table text editor with an SDL3 window/UI).
# macOS: compiles the CoreText glyph-atlas shim, then links the Modern C+ app
# against SDL3 and the Apple frameworks. Other Unix: SDL3 only (debug-font fallback).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
CC="${CC:-clang}"
mkdir -p "$HERE/bin"

if [ "$(uname -s)" = "Darwin" ]; then
  MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
  "$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
    "$HERE/src/smoo_font.m" -o "$HERE/bin/smoo_font.o"
  "$CPLUS" "$HERE/src/smoo_core.cp" --release --sanitize=none --no-werror \
    -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/smoo" -- \
    "$HERE/bin/smoo_font.o" -framework Cocoa -framework CoreText -framework CoreGraphics -framework Foundation \
    -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -lz -Wno-unused-command-line-argument
  case "$(uname -m)" in
    arm64)
      mkdir -p "$HERE/dist"
      cp "$HERE/bin/smoo" "$HERE/dist/smoo-macos-arm64"
      ;;
  esac
else
  "$CPLUS" "$HERE/src/smoo_core.cp" --release --sanitize=none --no-werror \
    -I"$SDK" -I/usr/include -o "$HERE/bin/smoo" -- \
    -lSDL3 -lz -Wno-unused-command-line-argument
fi

echo "built $HERE/bin/smoo"
