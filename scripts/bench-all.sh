#!/usr/bin/env bash
# Run benchmarks/<project>/bench.py for every project that ships one.
#
# Usage: scripts/bench-all.sh [project ...]
#
# Each bench.py runs from its own folder and prints its measured numbers.
# Output is shown (indented) and saved to build/logs/bench-<project>.log.
# Exit code is non-zero if any benchmark failed.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FILTER=()

while [ $# -gt 0 ]; do
  case "$1" in
    -h | --help)
      sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    -*)
      echo "unknown option: $1" >&2
      exit 2
      ;;
    *) FILTER+=("$1") ;;
  esac
  shift
done

# Make sure the toolchain is reachable: explicit $CPLUS, then the bootstrap
# install location, then `c+` on PATH (each candidate must actually run).
if [ -z "${CPLUS:-}" ]; then
  pin="$(sed -n 's/^CPLUS_VERSION="${CPLUS_VERSION:-\([^"}]*\)}"/\1/p' "$ROOT/scripts/bootstrap-toolchain.sh" | head -1)"
  want="${pin#v}"
  for sdk_dir in "${CPLUS_SDK_DIR:-}" "$HOME/.capy/work/cplus-sdk-0.4.0" "$HOME/.capy/work/cplus-sdk"; do
    [ -n "$sdk_dir" ] || continue
    sdk="$sdk_dir/bin/c+"
    if [ -x "$sdk" ] && "$sdk" --version 2>/dev/null | head -n 1 | grep -qF "${want:-C+}"; then
      CPLUS="$sdk"
      break
    fi
  done
  if [ -z "${CPLUS:-}" ]; then
    onpath="$(command -v c+ 2>/dev/null || true)"
    if [ -n "$onpath" ] && "$onpath" --version 2>/dev/null | head -n 1 | grep -qF "${want:-C+}"; then
      CPLUS="$onpath"
    fi
  fi
fi
if [ -n "${CPLUS:-}" ]; then
  export CPLUS
  PATH="$(dirname "$CPLUS"):$PATH"
  export PATH
fi

matches_filter() {
  local name="$1"
  [ "${#FILTER[@]}" -eq 0 ] && return 0
  local want
  for want in "${FILTER[@]}"; do
    [ "$want" = "$name" ] && return 0
  done
  return 1
}

LOG_DIR="$ROOT/build/logs"
mkdir -p "$LOG_DIR"

names=()
statuses=()
times=()
failed=0
total_start=$SECONDS

for f in "$ROOT"/benchmarks/*/bench.py; do
  [ -f "$f" ] || continue
  name="$(basename "$(dirname "$f")")"
  matches_filter "$name" || continue
  log="$LOG_DIR/bench-$name.log"
  start=$SECONDS
  echo "==> benchmarking $name"
  if (cd "$ROOT/benchmarks/$name" && python3 bench.py) >"$log" 2>&1; then
    status="ok"
  else
    status="FAILED"
    failed=$((failed + 1))
  fi
  dur=$((SECONDS - start))
  sed 's/^/    /' "$log"
  names+=("$name")
  statuses+=("$status")
  times+=("${dur}s")
done

if [ "${#names[@]}" -eq 0 ]; then
  echo "No benchmarks/<project>/bench.py found. Nothing to benchmark."
  exit 0
fi

total_dur=$((SECONDS - total_start))

echo
echo "Benchmark summary"
printf '%-40s %-7s %6s\n' "PROJECT" "STATUS" "TIME"
printf '%-40s %-7s %6s\n' "----------------------------------------" "-------" "------"
for i in "${!names[@]}"; do
  printf '%-40s %-7s %6s\n' "${names[$i]}" "${statuses[$i]}" "${times[$i]}"
done
echo
echo "Total: ${#names[@]} benchmark(s), $(( ${#names[@]} - failed )) ok, $failed failed, ${total_dur}s. Logs: build/logs/"

[ "$failed" -eq 0 ]
