#!/usr/bin/env bash
# Build macos-launcher (C+ fuzzy launcher with AppKit panel + Carbon hotkey).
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
    clang -c "$HERE/src/launcher.m" -fobjc-arc -o "$HERE/bin/launcher.o"
    "$CPLUS" build "$HERE/src/launcher_core.cp" --release --legacy-c \
      -o "$HERE/bin/macos-launcher" -- "$HERE/bin/launcher.o" -framework Cocoa -framework Carbon
    mkdir -p "$REPO/dist/macos-launcher"
    cp "$HERE/bin/macos-launcher" "$REPO/dist/macos-launcher/macos-launcher-macos-arm64"
    ;;
  *)
    "$CPLUS" build "$HERE/src/launcher_core.cp" --release --legacy-c -o "$HERE/bin/macos-launcher"
    ;;
esac

echo "built $HERE/bin/macos-launcher"
