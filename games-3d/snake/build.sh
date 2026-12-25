#!/usr/bin/env bash
# Build the SDL3 Snake game with the C+ compiler (macOS / Linux).
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$(cd "$(dirname "$CPLUS")/.." && pwd)}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done
CC="${CC:-clang}"
FRAMEWORKS=""
if [ "$(uname -s)" = "Darwin" ]; then
  FRAMEWORKS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation"
fi
have_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$1"; }
build_obj() { # name source cflags...
  local name=$1 src=$2; shift 2
  [ -f "$PROJECT_DIR/build/$name" ] && return 0
  "$CC" -c "$src" -o "$PROJECT_DIR/build/$name" -O2 "$@"
}
mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
if ! have_pkg sdl3; then
  echo "error: SDL3 development files not found (pkg-config sdl3)" >&2
  exit 1
fi
build_obj miniaudio.o "$SDK/third_party/miniaudio/miniaudio_impl.c" \
  -I"$SDK/third_party/miniaudio"
# shellcheck disable=SC2046
"$CPLUS" "$PROJECT_DIR/src/snake_gui.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$SDK/third_party/miniaudio" $(pkg-config --cflags sdl3) \
  -o "$PROJECT_DIR/bin/snake" -- "$PROJECT_DIR/build/miniaudio.o" \
  $(pkg-config --libs sdl3) $FRAMEWORKS -Wno-unused-command-line-argument
echo "bin/snake"
