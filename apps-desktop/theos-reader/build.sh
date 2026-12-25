#!/usr/bin/env bash
# Build theos-reader (C+ mmap fast reader with AppKit shim).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
  export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

case "$(uname -s)" in
  Darwin)
    clang -c "$HERE/src/reader.m" -fobjc-arc -o "$HERE/bin/reader.o"
    "$CPLUS" build "$HERE/src/theos_core.cp" --release --legacy-c \
      -o "$HERE/bin/theos-reader" -- "$HERE/bin/reader.o" -framework Cocoa
    mkdir -p "$REPO/dist/theos-reader"
    cp "$HERE/bin/theos-reader" "$REPO/dist/theos-reader/theos-reader-macos-arm64"
    ;;
  *)
    "$CPLUS" build "$HERE/src/theos_core.cp" --release --legacy-c -o "$HERE/bin/theos-reader"
    ;;
esac

echo "built $HERE/bin/theos-reader"
