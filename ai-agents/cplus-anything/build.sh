#!/usr/bin/env sh
# Build cplus-anything: the checker CLI, the worked example port, and the dist binary.
#   sh build.sh
#
# The checker itself is plain C inside a .cp file and is built with
# `c+ --legacy-c --release`: the c+ 0.3.3-alpha safe-mode bounds pass crashes
# (SIGILL) on its multi-rule scanner, so it is lowered in legacy-C mode while
# still being compiled and linked by the C+ compiler. The worked example
# (examples/slugify/slugify.cp) builds in full safe mode.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)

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

mkdir -p "$HERE/bin" "$ROOT/dist/cplus-anything"
"$CPLUS" build "$HERE/src/main.cp" --release --legacy-c -o "$HERE/bin/cplus-anything"
"$CPLUS" build "$HERE/examples/slugify/slugify.cp" --release -o "$HERE/bin/slugify-port"

case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)  cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-macos-arm64" ;;
    Linux-x86_64)  cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-linux-x86_64" ;;
    Linux-aarch64) cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-linux-arm64" ;;
esac

echo "built $HERE/bin/cplus-anything ($(wc -c < "$HERE/bin/cplus-anything" | tr -d ' ') bytes) and $HERE/bin/slugify-port"
