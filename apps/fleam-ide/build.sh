#!/usr/bin/env bash
# Build Fleam IDE (C+ port of anartz/Blood-Ide) with an SDL3 window/UI.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" "$HERE/src/main.cp" --release --sanitize=none --no-werror \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/fleam-ide" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/fleam-ide" "$HERE/dist/fleam-ide-macos-arm64"
    ;;
esac

echo "built $HERE/bin/fleam-ide"
