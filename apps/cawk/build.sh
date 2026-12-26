#!/usr/bin/env bash
# Build cawk with the C+ compiler (macOS / Linux).
set -euo pipefail
cd "$(dirname "$0")"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

mkdir -p bin
"$CPLUS" build src/cawk.cp --release --default --no-werror --sanitize=none -I src -l m -o bin/cawk
echo "built bin/cawk"

mkdir -p dist
cp bin/cawk dist/cawk-macos-arm64
echo "copied dist/cawk-macos-arm64"
