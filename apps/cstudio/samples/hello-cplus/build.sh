#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-c+}"
SDK="$HOME/.capy/work/cplus-sdk"
if [ -x "$SDK/bin/c+" ]; then export PATH="$SDK/bin:$PATH"; fi
mkdir -p "$HERE/bin"
"$CPLUS" build "$HERE/src/main.cp" --release --default --no-werror --sanitize=none -o "$HERE/bin/hello"
echo "bin/hello"
