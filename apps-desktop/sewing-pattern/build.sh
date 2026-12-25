#!/usr/bin/env bash
# Build sewing-pattern (C+ cloth constraint solver + AppKit mesh preview).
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
    clang -c "$HERE/src/pattern_view.m" -fobjc-arc -o "$HERE/bin/pattern_view.o"
    "$CPLUS" build "$HERE/src/cloth_core.cp" --release --legacy-c \
      -o "$HERE/bin/sewing-pattern" -- "$HERE/bin/pattern_view.o" -framework Cocoa -framework QuartzCore
    mkdir -p "$REPO/dist/sewing-pattern"
    cp "$HERE/bin/sewing-pattern" "$REPO/dist/sewing-pattern/sewing-pattern-macos-arm64"
    ;;
  *)
    "$CPLUS" build "$HERE/src/cloth_core.cp" --release --legacy-c -o "$HERE/bin/sewing-pattern"
    ;;
esac

echo "built $HERE/bin/sewing-pattern"
