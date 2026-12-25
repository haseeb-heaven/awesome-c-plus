#!/usr/bin/env bash
# Build the sokol OpenGL demos with the C+ compiler (macOS).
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
have_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$1"; }
SDL_EXTRA=""
if [ "$(uname -s)" = "Darwin" ]; then
  SDL_EXTRA="-framework Cocoa -framework OpenGL -framework CoreVideo -framework IOKit -framework QuartzCore"
fi
mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: sokol-demos Objective-C backend is macOS-only" >&2
  exit 1
fi
if [ ! -f "$PROJECT_DIR/build/sokol.o" ]; then
  "$CC" -x objective-c -c "$PROJECT_DIR/sokol/sokol.c" -o "$PROJECT_DIR/build/sokol.o" \
    -I"$PROJECT_DIR/sokol" -O2
fi
if [ ! -f "$PROJECT_DIR/build/objc_stubs.o" ]; then
  nm -u "$PROJECT_DIR/build/sokol.o" | grep '^_objc_msgSendClass' \
    | python3 "$PROJECT_DIR/gen_objc_stubs.py" > "$PROJECT_DIR/build/objc_stubs.s" || true
  "$CC" -c "$PROJECT_DIR/build/objc_stubs.s" -o "$PROJECT_DIR/build/objc_stubs.o"
fi
if [ ! -f "$PROJECT_DIR/build/stb_impl.o" ]; then
  "$CC" -c "$SDK/third_party/stb/stb_impl.c" -o "$PROJECT_DIR/build/stb_impl.o" -O2 \
    -I"$SDK/third_party/stb"
fi
for demo in triangle cube; do
  "$CPLUS" "$PROJECT_DIR/src/$demo.cp" "$MODE" --default --sanitize=none -std=c99 \
    -I"$PROJECT_DIR/sokol" -I"$SDK/third_party/stb" -o "$PROJECT_DIR/bin/$demo" -- \
    "$PROJECT_DIR/build/sokol.o" "$PROJECT_DIR/build/objc_stubs.o" \
    "$PROJECT_DIR/build/stb_impl.o" \
    -framework QuartzCore -framework Cocoa -framework Metal \
    -framework OpenGL -framework AudioToolbox -framework Foundation -lobjc
done
echo "bin/cube"
