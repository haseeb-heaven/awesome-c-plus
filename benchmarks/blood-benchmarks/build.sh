#!/usr/bin/env bash
# Build the C+ ports of the blood-benchmarks workloads.
# Requires the C+ compiler (c+ 0.3.3-alpha). All builds use the default Safe
# mode (no --legacy-c): static/dynamic bounds checks, non-null checks and the
# runtime UB sanitizers stay enabled.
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

mkdir -p bin
BENCHES="nbody spectral_norm fannkuch_redux mandelbrot binary_trees smhasher3_hash float_parse json_dom"
for b in $BENCHES; do
    echo "==> c+ build src/$b.cp"
    c+ build "src/$b.cp" --release -O3 -o "bin/$b"
done
echo "built: $(ls bin | tr '\n' ' ')"
