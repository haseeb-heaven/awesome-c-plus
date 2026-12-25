#!/usr/bin/env bash
# Build smoo (C+ piece-table text editor) with an SDL3 window/UI.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" build "$HERE/src/smoo_core.cp" --release \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/smoo" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$REPO/dist/smoo"
    cp "$HERE/bin/smoo" "$REPO/dist/smoo/smoo-macos-arm64"
    ;;
esac

echo "built $HERE/bin/smoo"
