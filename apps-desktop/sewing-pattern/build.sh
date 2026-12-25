#!/usr/bin/env bash
# Build sewing-pattern (C+ cloth constraint solver + SDL3 mesh preview).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" build "$HERE/src/cloth_core.cp" --release \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/sewing-pattern" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$REPO/dist/sewing-pattern"
    cp "$HERE/bin/sewing-pattern" "$REPO/dist/sewing-pattern/sewing-pattern-macos-arm64"
    ;;
esac

echo "built $HERE/bin/sewing-pattern"
