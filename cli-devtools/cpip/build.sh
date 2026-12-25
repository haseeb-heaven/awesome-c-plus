#!/usr/bin/env bash
# Build cpip with the C+ compiler (macOS / Linux).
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
"$CPLUS" build src/cpip.cp --release -o bin/cpip
echo "built bin/cpip"

ROOT="$(cd ../.. && pwd)"
mkdir -p "$ROOT/dist/cpip"
cp bin/cpip "$ROOT/dist/cpip/cpip-macos-arm64"
echo "copied dist/cpip/cpip-macos-arm64"
