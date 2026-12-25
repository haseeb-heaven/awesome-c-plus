#!/usr/bin/env bash
# Build theos-reader (C+ mmap fast reader with an SDL3 window/UI).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" build "$HERE/src/theos_core.cp" --release --sanitize=none \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/theos-reader" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/theos-reader" "$HERE/dist/theos-reader-macos-arm64"
    ;;
esac

echo "built $HERE/bin/theos-reader"
