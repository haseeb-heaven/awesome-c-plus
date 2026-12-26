#!/usr/bin/env bash
# Build cobs (C+ CLI + SDL3 GUI) on macOS.
#   ./build.sh            release build (default)
#   ./build.sh --debug    debug build
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${CPLUS_SDK_DIR:-$( [ -d "$HOME/.capy/work/cplus-sdk-0.4.0" ] && echo "$HOME/.capy/work/cplus-sdk-0.4.0" || echo "$HOME/.capy/work/cplus-sdk" )}"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
CC="${CC:-clang}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: cobs uses ScreenCaptureKit and VideoToolbox and builds on macOS only." >&2
  exit 1
fi

MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-14.0}"
mkdir -p "$HERE/bin" "$HERE/obj"

"$CC" -c -fobjc-arc -fblocks -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
  "$HERE/src/bridge.m" -o "$HERE/obj/bridge.o"

"$CPLUS" "$HERE/src/main.cp" "$HERE/src/mp4.cp" "$HERE/src/rtmp.cp" \
  "$HERE/src/recorder.cp" "$HERE/src/gui.cp" \
  "$MODE" --default --no-werror --sanitize=none -I"$HERE/src" -I"$SDK" -I/opt/homebrew/include \
  -o "$HERE/bin/cobs" -- \
  "$HERE/obj/bridge.o" \
  -framework ScreenCaptureKit -framework VideoToolbox -framework CoreMedia \
  -framework CoreVideo -framework CoreGraphics -framework Foundation \
  -framework AppKit -framework Accelerate \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 \
  -Wno-unused-command-line-argument

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p "$HERE/dist"
      cp "$HERE/bin/cobs" "$HERE/dist/cobs-macos-arm64"
      ;;
  esac
fi

echo "built $HERE/bin/cobs ($(wc -c < "$HERE/bin/cobs" | tr -d ' ') bytes)"
echo "bin/cobs"
