#!/usr/bin/env bash
# Build batatui with the C+ compiler (macOS / Linux).
set -euo pipefail
cd "$(dirname "$0")"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

mkdir -p bin
"$CPLUS" build src/batatui.cp --release -o bin/batatui
echo "built bin/batatui"

# Keep the release binary in dist/ as well (macOS arm64 host).
ROOT="$(cd ../.. && pwd)"
mkdir -p "$ROOT/dist/batatui"
cp bin/batatui "$ROOT/dist/batatui/batatui-macos-arm64"
echo "copied dist/batatui/batatui-macos-arm64"
