#!/usr/bin/env sh
# Build mu (ai-agents/mu) with the C+ compiler.
#   sh build.sh
# Toolchain: c+ v0.3.3-alpha (https://github.com/haseeb-heaven/c-plus).
# --no-werror keeps the C+ static-safety notes as warnings: mu is plain POSIX
# systems code (sockets, stdio) and the notes are FFI pointer-extent hints.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)

if [ -z "${CPLUS:-}" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
        CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
    elif command -v c+ >/dev/null 2>&1; then
        CPLUS=c+
    else
        echo "error: c+ compiler not found. Install the C+ SDK (v0.3.3-alpha) and put it on PATH, or set CPLUS=/path/to/c+." >&2
        exit 1
    fi
fi

mkdir -p "$HERE/bin" "$ROOT/dist/mu"
"$CPLUS" build "$HERE/src/main.cp" --release --no-werror -o "$HERE/bin/mu"

case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)  cp "$HERE/bin/mu" "$ROOT/dist/mu/mu-macos-arm64" ;;
    Linux-x86_64)  cp "$HERE/bin/mu" "$ROOT/dist/mu/mu-linux-x86_64" ;;
    Linux-aarch64) cp "$HERE/bin/mu" "$ROOT/dist/mu/mu-linux-arm64" ;;
esac

echo "built $HERE/bin/mu ($(wc -c < "$HERE/bin/mu" | tr -d ' ') bytes)"
