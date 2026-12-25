#!/usr/bin/env bash
# Build raylib-cplus.
#   macOS: links the vendored raylib 6.2 static archive (arm64) unless
#          RL_USE_SYSTEM_RAYLIB=1 is set (then pkg-config raylib is used).
#   Linux: links the system raylib through pkg-config (libraylib-dev / raylib).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin"
VENDOR="$DIR/vendor/raylib"
if [ "$(uname -s)" = "Darwin" ] && [ -f "$VENDOR/lib/libraylib.a" ] && [ "${RL_USE_SYSTEM_RAYLIB:-0}" != "1" ]; then
  INC=(-I"$VENDOR/include")
  LIBS=("$VENDOR/lib/libraylib.a" -framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL
        -framework CoreAudio -framework AudioToolbox -framework CoreFoundation -framework CoreGraphics
        -framework AppKit -framework QuartzCore -lm)
elif command -v pkg-config >/dev/null 2>&1 && pkg-config --exists raylib; then
  RL_CFLAGS="$(pkg-config --cflags raylib)"
  RL_LIBS="$(pkg-config --libs raylib)"
  # shellcheck disable=SC2206
  INC=($RL_CFLAGS)
  # shellcheck disable=SC2206
  LIBS=($RL_LIBS -lm)
  if [ "$(uname -s)" = "Darwin" ]; then
    LIBS+=(-framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio
           -framework AudioToolbox -framework CoreFoundation -framework CoreGraphics -framework AppKit -framework QuartzCore)
  fi
else
  echo "error: raylib not found. On macOS the vendored archive should exist; on Linux install raylib (pkg-config raylib)." >&2
  exit 1
fi
"$CPLUS" build "$DIR/src/main.cp" --release --no-werror "${INC[@]}" -o "$DIR/bin/raylib-cplus" -- "${LIBS[@]}"
echo "built $DIR/bin/raylib-cplus"
