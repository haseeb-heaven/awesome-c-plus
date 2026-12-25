#!/usr/bin/env bash
# Build red-browser (C+ tiny browser with an SDL3 window/UI).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" build "$HERE/src/main.cp" --release \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/red-browser" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$REPO/dist/red-browser"
    cp "$HERE/bin/red-browser" "$REPO/dist/red-browser/red-browser-macos-arm64"
    ;;
esac

echo "built $HERE/bin/red-browser"
