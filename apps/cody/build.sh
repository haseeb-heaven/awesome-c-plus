#!/usr/bin/env bash
# Build cody (C+ piece-table code editor with an SDL3 window/UI).
# macOS: compiles the CoreText glyph-atlas shim, then links the Modern C+ app
# against SDL3 and the Apple frameworks. Other Unix: SDL3 only (debug-font fallback).
#
# Usage: apps/cody/build.sh [--release|--debug]
# Requires the C+ toolchain (c+ 0.4.0-alpha), clang for the font shim, and SDL3
# development files (Homebrew: /opt/homebrew, Linux: pkg-config sdl3).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,8p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "cody build: unknown option '$arg'" >&2
      exit 2
      ;;
  esac
done

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "cody build: C+ compiler not found (install c+ 0.4.0-alpha or set CPLUS=/path/to/c+)" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$(cd "$(dirname "$CPLUS")/.." && pwd)}"
CC="${CC:-clang}"
mkdir -p "$PROJECT_DIR/bin"

if [ "$(uname -s)" = "Darwin" ]; then
  MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
  "$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
    "$PROJECT_DIR/src/cody_font.m" -o "$PROJECT_DIR/bin/cody_font.o"
  "$CPLUS" "$PROJECT_DIR/src/cody_core.cp" "$MODE" --default --no-werror --sanitize=none \
    -I"$SDK" -I/opt/homebrew/include -o "$PROJECT_DIR/bin/cody" -- \
    "$PROJECT_DIR/bin/cody_font.o" -framework Cocoa -framework CoreText -framework CoreGraphics -framework Foundation \
    -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -lz -Wno-unused-command-line-argument
else
  "$CPLUS" "$PROJECT_DIR/src/cody_core.cp" "$MODE" --default --no-werror --sanitize=none \
    -I"$SDK" -I/usr/include -o "$PROJECT_DIR/bin/cody" -- \
    -lSDL3 -lz -Wno-unused-command-line-argument
fi

echo "built $PROJECT_DIR/bin/cody"

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cody" "$PROJECT_DIR/dist/cody-macos-arm64"
      echo "copied dist/cody-macos-arm64"
      ;;
  esac
fi
