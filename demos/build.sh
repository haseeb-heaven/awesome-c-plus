#!/usr/bin/env bash
# Build every C+ language demo in this folder with the C+ compiler.
#
# Usage: demos/build.sh [--release|--debug] [demo ...]
#
# Honors $CPLUS (fallback: ~/.capy/work/cplus-sdk/bin/c+, then c+ on PATH).
# Writes binaries to demos/bin/<name> and, for --release builds on macOS arm64,
# copies them to dist/demos/<name>-macos-arm64.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$PROJECT_DIR/.." && pwd)"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

MODE="--release"
FILTER=()
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *) FILTER+=("$arg") ;;
  esac
done

DEMOS=(
  A_hello B_bounds C_resource D_class E_networking F_concurrency
  G_borrow H_allocation_borrow I_raii_safe J_modern_io K_state_class
  L_class_lifecycle M_default_args N_range_for O_extensions P_std_library
)

matches_filter() {
  local name="$1"
  [ "${#FILTER[@]}" -eq 0 ] && return 0
  local want
  for want in "${FILTER[@]}"; do
    [ "$want" = "$name" ] && return 0
  done
  return 1
}

mkdir -p "$PROJECT_DIR/bin"
built=()
failed=0

for name in "${DEMOS[@]}"; do
  matches_filter "$name" || continue
  src="$PROJECT_DIR/$name.c"
  [ -f "$src" ] || src="$PROJECT_DIR/$name.cp"
  if [ ! -f "$src" ]; then
    echo "error: no source for demo $name" >&2
    failed=$((failed + 1))
    continue
  fi
  log="$PROJECT_DIR/bin/$name.build.log"
  printf '==> building %-22s ' "$name"
  if "$CPLUS" build "$src" "$MODE" -o "$PROJECT_DIR/bin/$name" >"$log" 2>&1; then
    printf 'ok\n'
    built+=("$name")
  else
    printf 'FAILED\n'
    sed 's/^/    /' "$log"
    failed=$((failed + 1))
  fi
done

if [ "${#built[@]}" -gt 0 ] && [ "$MODE" = "--release" ]; then
  os="$(uname -s)"
  arch="$(uname -m)"
  if [ "$os" = "Darwin" ] && [ "$arch" = "arm64" ]; then
    mkdir -p "$ROOT/dist/demos"
    for name in "${built[@]}"; do
      cp "$PROJECT_DIR/bin/$name" "$ROOT/dist/demos/$name-macos-arm64"
    done
  fi
fi

echo
echo "Built ${#built[@]} demo(s), $failed failed (mode $MODE)."
for name in "${built[@]}"; do
  echo "bin/$name"
done

[ "$failed" -eq 0 ]
