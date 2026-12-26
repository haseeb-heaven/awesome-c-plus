#!/usr/bin/env bash
# Build cprometheus with the C+ compiler (macOS / Linux).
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
"$CPLUS" build src/cprometheus.cp --release --sanitize=none -o bin/cprometheus
echo "built bin/cprometheus"

mkdir -p dist
cp bin/cprometheus dist/cprometheus-macos-arm64
echo "copied dist/cprometheus-macos-arm64"
