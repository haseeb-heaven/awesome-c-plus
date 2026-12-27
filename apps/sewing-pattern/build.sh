#!/usr/bin/env bash
# Build sewing-pattern (C+ cloth constraint solver + SDL3 mesh preview).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin"

"$CPLUS" "$HERE/src/cloth_core.cp" --release --sanitize=none --no-werror \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/sewing-pattern" -- \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -lm -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/sewing-pattern" "$HERE/dist/sewing-pattern-macos-arm64"
    ;;
esac

echo "built $HERE/bin/sewing-pattern"
