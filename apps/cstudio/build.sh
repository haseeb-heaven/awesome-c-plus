#!/usr/bin/env bash
# Build cstudio (native development studio, SDL3 UI) with the C+ compiler.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ ! -x "$SDK/bin/c+" ]; then
  SDK="$HOME/.capy/work/cplus-sdk"
fi
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"

EXTRA_LINK=()
if [ "$(uname -s)" = "Darwin" ]; then
  EXTRA_LINK=(-L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3)
else
  EXTRA_LINK=(-lSDL3)
fi

"$CPLUS" "$PROJECT_DIR/src/main.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$PROJECT_DIR/src" -I"$SDK" -I/opt/homebrew/include \
  -o "$PROJECT_DIR/bin/cstudio" -- \
  "${EXTRA_LINK[@]}" -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$PROJECT_DIR/dist"
    cp "$PROJECT_DIR/bin/cstudio" "$PROJECT_DIR/dist/cstudio-macos-arm64"
    ;;
esac

echo "bin/cstudio"
