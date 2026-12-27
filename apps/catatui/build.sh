#!/usr/bin/env bash
# Build catatui with the C+ compiler (macOS / Linux).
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
"$CPLUS" src/catatui.cp --release --sanitize=none --no-werror -o bin/catatui -- -lm
echo "built bin/catatui"

# Keep the release binary in dist/ as well (macOS arm64 host).
mkdir -p dist
if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  cp bin/catatui dist/catatui-macos-arm64
  echo "copied dist/catatui-macos-arm64"
else
  echo "built bin/catatui"
fi
