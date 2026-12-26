#!/usr/bin/env bash
# Build chaproxy with the C+ compiler (macOS / Linux).
set -euo pipefail
cd "$(dirname "$0")"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

mkdir -p bin
"$CPLUS" src/chaproxy.cp --release --default --no-werror --sanitize=none -I src -l m -o bin/chaproxy
echo "built bin/chaproxy"

mkdir -p dist
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    cp bin/chaproxy dist/chaproxy-macos-arm64
    echo "copied dist/chaproxy-macos-arm64"
    ;;
  Darwin-x86_64)
    cp bin/chaproxy dist/chaproxy-macos-x86_64
    echo "copied dist/chaproxy-macos-x86_64"
    ;;
  Linux-x86_64)
    cp bin/chaproxy dist/chaproxy-linux-x86_64
    echo "copied dist/chaproxy-linux-x86_64"
    ;;
  Linux-aarch64)
    cp bin/chaproxy dist/chaproxy-linux-aarch64
    echo "copied dist/chaproxy-linux-aarch64"
    ;;
  *)
    echo "built for $(uname -s) $(uname -m); add a dist suffix for this platform if needed"
    ;;
esac
