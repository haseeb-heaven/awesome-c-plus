#!/usr/bin/env bash
# Build cbrowser (C+ CLI + native AppKit/WKWebView engine bridge).
#   bash build.sh
# macOS only: compiles the Objective-C engine bridge with clang, then links the
# Modern C+ app against it and the Cocoa / WebKit frameworks.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
CC="${CC:-clang}"
MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: cbrowser renders pages with WebKit and builds on macOS only (AppKit + WKWebView)." >&2
  exit 1
fi

mkdir -p "$HERE/bin" "$HERE/obj"

"$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
  "$HERE/src/bridge.m" -o "$HERE/obj/bridge.o"

"$CPLUS" build "$HERE/src/main.cp" --release --sanitize=none --no-werror \
  -I"$SDK" -o "$HERE/bin/cbrowser" -- \
  "$HERE/obj/bridge.o" -framework Cocoa -framework AppKit -framework WebKit \
  -framework Foundation -framework UniformTypeIdentifiers -framework Security

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cbrowser" "$HERE/dist/cbrowser-macos-arm64"
    ;;
esac

echo "built $HERE/bin/cbrowser ($(wc -c < "$HERE/bin/cbrowser" | tr -d ' ') bytes)"
