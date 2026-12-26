#!/usr/bin/env bash
# Build csql-parser with the C+ compiler.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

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

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --debug) MODE="--debug" ;;
    --release) MODE="--release" ;;
  esac
done

mkdir -p bin dist
"$CPLUS" build src/csql_parser.cp "$MODE" --default --no-werror --sanitize=none -I src -o bin/csql-parser
cp bin/csql-parser dist/csql-parser-macos-arm64
echo "csql-parser: built bin/csql-parser (${MODE}), dist/csql-parser-macos-arm64"
echo "bin/csql-parser"
