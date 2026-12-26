#!/usr/bin/env bash
# Build cdu with the C+ compiler (macOS / Linux).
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
"$CPLUS" build src/cdu.cp --release --default --no-werror --sanitize=none -I src -l m -o bin/cdu
echo "built bin/cdu"

mkdir -p dist
cp bin/cdu dist/cdu-macos-arm64
echo "copied dist/cdu-macos-arm64"
