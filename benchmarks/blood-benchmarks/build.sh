#!/usr/bin/env bash
# Build the C+ ports of the blood-benchmarks workloads.
# Requires the C+ compiler (c+ 0.3.3-alpha). All builds use the default Safe
# mode (no --legacy-c): static/dynamic bounds checks, non-null checks and the
# runtime UB sanitizers stay enabled.
# The compression/markdown/yaml/regex drivers link the same system libraries
# the C rivals use (libdeflate, zstd, lz4, brotli, md4c, libyaml, pcre2);
# on macOS these come from Homebrew, so pass HOMEBREW_PREFIX if not /opt/homebrew.
set -euo pipefail

DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$DIR"

if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
fi
if ! command -v c+ >/dev/null 2>&1; then
    echo "error: c+ not found on PATH (install the C+ 0.3.3-alpha SDK first)" >&2
    exit 127
fi

PREFIX="${HOMEBREW_PREFIX:-/opt/homebrew}"
INC="-I$PREFIX/include"
LIB="-L$PREFIX/lib"

mkdir -p bin

build() {
    local name=$1; shift
    echo "==> c+ build src/$name.cp $*"
    c+ build "src/$name.cp" --release -O3 -o "bin/$name" "$@"
}

# Pure C+ (no external libraries)
for b in nbody spectral_norm fannkuch_redux mandelbrot binary_trees smhasher3_hash float_parse json_dom; do
    build "$b"
done

# C+ drivers over the same C libraries the reference C drivers link
build zlib     $INC $LIB -ldeflate
build zstd     $INC $LIB -lzstd
build lz4      $INC $LIB -llz4
build brotli   $INC $LIB -lbrotlienc -lbrotlidec -lbrotlicommon
build markdown $INC $LIB -lmd4c-html -lmd4c
build yaml     $INC $LIB -lyaml
build regex    $INC $LIB -lpcre2-8

echo "built: $(ls bin | tr '\n' ' ')"
