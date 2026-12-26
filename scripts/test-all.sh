#!/usr/bin/env bash
# Run the Python test suite for every tests/<project>/ folder.
#
# Usage: scripts/test-all.sh [project ...]
#
# pytest is used when available (python3 -m pytest <dir>); otherwise the
# script falls back to unittest discovery. Tests run with the repository root
# as the working directory. Logs go to build/logs/test-<project>.log.
# Exit code is non-zero if any project's tests failed.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FILTER=()

while [ $# -gt 0 ]; do
  case "$1" in
    -h | --help)
      sed -n '2,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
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

use_pytest=0
if python3 -m pytest --version >/dev/null 2>&1; then
  use_pytest=1
fi

LOG_DIR="$ROOT/build/logs"
mkdir -p "$LOG_DIR"

names=()
statuses=()
times=()
failed=0
total_start=$SECONDS

for dir in "$ROOT"/tests/*/; do
  [ -d "$dir" ] || continue
  name="$(basename "$dir")"
  matches_filter "$name" || continue
  has_tests=0
  for f in "$dir"test_*.py "$dir"*_test.py; do
    if [ -f "$f" ]; then
      has_tests=1
      break
    fi
  done
  if [ "$has_tests" -eq 0 ]; then
    echo "==> skipping $name (no test_*.py)"
    continue
  fi
  log="$LOG_DIR/test-$name.log"
  start=$SECONDS
  printf '==> testing %-40s ' "$name"
  if [ "$use_pytest" -eq 1 ]; then
    (cd "$ROOT" && python3 -m pytest -q "tests/$name") >"$log" 2>&1
    rc=$?
  else
    (cd "$ROOT" && python3 -m unittest discover -s "tests/$name" -t "tests/$name" -p 'test_*.py') >"$log" 2>&1
    rc=$?
  fi
  if [ "$rc" -eq 0 ]; then
    status="ok"
    printf 'ok\n'
  else
    status="FAILED"
    failed=$((failed + 1))
    printf 'FAILED\n'
  fi
  dur=$((SECONDS - start))
  names+=("$name")
  statuses+=("$status")
  times+=("${dur}s")
  if [ "$status" = "FAILED" ]; then
    echo "---- last 20 lines of $log ----"
    tail -n 20 "$log" | sed 's/^/    /'
    echo "----"
  fi
done

if [ "${#names[@]}" -eq 0 ]; then
  echo "No tests/<project>/ folders with test_*.py found. Nothing to test."
  exit 0
fi

total_dur=$((SECONDS - total_start))
runner="pytest"
[ "$use_pytest" -eq 0 ] && runner="unittest"

echo
echo "Test summary ($runner)"
printf '%-40s %-7s %6s\n' "PROJECT" "STATUS" "TIME"
printf '%-40s %-7s %6s\n' "----------------------------------------" "-------" "------"
for i in "${!names[@]}"; do
  printf '%-40s %-7s %6s\n' "${names[$i]}" "${statuses[$i]}" "${times[$i]}"
done
echo
echo "Total: ${#names[@]} project(s), $(( ${#names[@]} - failed )) ok, $failed failed, ${total_dur}s. Logs: build/logs/"

[ "$failed" -eq 0 ]
