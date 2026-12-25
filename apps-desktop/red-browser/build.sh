#!/usr/bin/env bash
# Build red-browser (C+ tiny native browser: AppKit + WKWebView).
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
    clang -c "$HERE/src/browser.m" -fobjc-arc -o "$HERE/bin/browser.o"
    "$CPLUS" build "$HERE/src/main.cp" --release --legacy-c \
      -o "$HERE/bin/red-browser" -- "$HERE/bin/browser.o" -framework Cocoa -framework WebKit
    mkdir -p "$REPO/dist/red-browser"
    cp "$HERE/bin/red-browser" "$REPO/dist/red-browser/red-browser-macos-arm64"
    ;;
  *)
    "$CPLUS" build "$HERE/src/main.cp" --release --legacy-c -o "$HERE/bin/red-browser"
    ;;
esac

echo "built $HERE/bin/red-browser"
