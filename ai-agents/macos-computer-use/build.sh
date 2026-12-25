#!/usr/bin/env sh
# Build macos-computer-use (ai-agents/macos-computer-use).
#   sh build.sh
# macOS only: compiles the Objective-C shim with clang, then links the Modern
# C+ CLI (default compiler mode, no --legacy-c, no --no-werror) against it and
# the ApplicationServices / CoreGraphics / AppKit frameworks. The CLI owns its
# data in C+ stdlib arenas/strings; only the Apple API calls stay native.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)

if [ "$(uname -s)" != "Darwin" ]; then
    echo "error: macos-computer-use uses macOS-only frameworks (Accessibility, CoreGraphics, AppKit) and builds on macOS only." >&2
    exit 1
fi

if [ -z "${CPLUS:-}" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
        CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
    elif command -v c+ >/dev/null 2>&1; then
        CPLUS=c+
    else
        echo "error: c+ compiler not found. Install the C+ SDK (v0.3.3-alpha) or set CPLUS=/path/to/c+." >&2
        exit 1
    fi
fi
CC=${CC:-clang}
MIN_OS=${MACOSX_DEPLOYMENT_TARGET:-13.0}

mkdir -p "$HERE/bin" "$HERE/obj" "$ROOT/dist/macos-computer-use"
"$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra -Wno-deprecated-declarations \
    "$HERE/src/shim.m" -o "$HERE/obj/shim.o"
"$CPLUS" build "$HERE/src/main.cp" --release -o "$HERE/bin/macos-computer-use" -- \
    "$HERE/obj/shim.o" -framework ApplicationServices -framework CoreGraphics \
    -framework Foundation -framework AppKit -framework UniformTypeIdentifiers

if [ "$(uname -s)-$(uname -m)" = "Darwin-arm64" ]; then
    cp "$HERE/bin/macos-computer-use" "$ROOT/dist/macos-computer-use/macos-computer-use-macos-arm64"
fi

echo "built $HERE/bin/macos-computer-use ($(wc -c < "$HERE/bin/macos-computer-use" | tr -d ' ') bytes)"
