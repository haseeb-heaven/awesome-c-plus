#!/usr/bin/env bash
# Build cody (C+ piece-table text editor with an SDL3 window/UI).
# macOS: compiles the CoreText glyph-atlas shim, then links the Modern C+ app
# against SDL3 and the Apple frameworks. Other Unix: SDL3 only (debug-font fallback).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
CC="${CC:-clang}"
mkdir -p "$HERE/bin"

if [ "$(uname -s)" = "Darwin" ]; then
  MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
  "$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
    "$HERE/src/cody_font.m" -o "$HERE/bin/cody_font.o"
  "$CPLUS" build "$HERE/src/cody_core.cp" --release --sanitize=none \
    -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/cody" -- \
    "$HERE/bin/cody_font.o" -framework Cocoa -framework CoreText -framework CoreGraphics -framework Foundation \
    -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -lz -Wno-unused-command-line-argument
  case "$(uname -m)" in
    arm64)
      mkdir -p "$HERE/dist"
      cp "$HERE/bin/cody" "$HERE/dist/cody-macos-arm64"
      ;;
  esac
else
  "$CPLUS" build "$HERE/src/cody_core.cp" --release --sanitize=none \
    -I"$SDK" -I/usr/include -o "$HERE/bin/cody" -- \
    -lSDL3 -lz -Wno-unused-command-line-argument
fi

echo "built $HERE/bin/cody"
