#!/usr/bin/env bash
# Build and run every C+ language demo, checking the expected output.
#
# Usage: demos/run_all.sh [--release|--debug] [--no-build] [demo ...]
#
# Honors $CPLUS (passed through build.sh).  Demo B intentionally triggers an
# out-of-bounds read: it must abort with the C+ bounds diagnostic.  Every
# other demo must exit 0 and print its expected output.  Prints a PASS/FAIL
# summary and exits non-zero if any demo failed.
set -uo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="--release"
NO_BUILD=0
FILTER=()
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    --no-build) NO_BUILD=1 ;;
    -h | --help)
      sed -n '2,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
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

OUT="$PROJECT_DIR/out"
mkdir -p "$OUT"

if [ "$NO_BUILD" -eq 0 ]; then
  build_args=("$MODE")
  for want in "${FILTER[@]}"; do build_args+=("$want"); done
  if ! bash "$PROJECT_DIR/build.sh" "${build_args[@]}"; then
    echo "build failed; aborting demo run." >&2
    exit 1
  fi
  echo
fi

PASS=0
FAIL=0
FAILED=""

pass() { PASS=$((PASS + 1)); printf '  ok   %-22s %s\n' "$1" "${2:-}"; }
fail() {
  FAIL=$((FAIL + 1))
  FAILED="$FAILED
  - $1: $2"
  printf '  FAIL %-22s %s\n' "$1" "$2"
}

run_demo() {
  name="$1"
  bin="$PROJECT_DIR/bin/$name"
  if [ ! -x "$bin" ]; then
    fail "$name" "binary missing (run build.sh first)"
    return 1
  fi
  if [ -f "$PROJECT_DIR/$name.stdin" ]; then
    "$bin" <"$PROJECT_DIR/$name.stdin" >"$OUT/$name.stdout" 2>"$OUT/$name.stderr"
  else
    "$bin" >"$OUT/$name.stdout" 2>"$OUT/$name.stderr"
  fi
  return $?
}

expect_exact() {
  name="$1"
  expected="$2"
  run_demo "$name"
  rc=$?
  if [ "$rc" -ne 0 ]; then
    fail "$name" "exited with $rc; see demos/out/$name.stderr"
    return
  fi
  if ! diff -u "$expected" "$OUT/$name.stdout" >"$OUT/$name.diff" 2>&1; then
    fail "$name" "output mismatch; see demos/out/$name.diff"
    return
  fi
  pass "$name" "$3"
}

expect_token() {
  name="$1"
  token="$2"
  if ! grep -qF -- "$token" "$OUT/$name.stdout"; then
    fail "$name" "missing output: $token"
    return 1
  fi
  return 0
}

expect_stdin_stdout() {
  name="$1"
  expected="$2"
  run_demo "$name"
  rc=$?
  if [ "$rc" -ne 0 ]; then
    fail "$name" "exited with $rc; see demos/out/$name.stderr"
    return
  fi
  if ! diff -u "$expected" "$OUT/$name.stdout" >"$OUT/$name.diff" 2>&1; then
    fail "$name" "output mismatch; see demos/out/$name.diff"
    return
  fi
  pass "$name" "$3"
}

echo "C+ language demos (mode $MODE)"
echo

# A: ordinary C program.
if matches_filter A_hello; then
  printf 'Hello from C+\n' >"$OUT/A_hello.expected"
  expect_exact A_hello "$OUT/A_hello.expected" "C interop"
fi

# B: an out-of-bounds read must abort with the C+ bounds diagnostic.
if matches_filter B_bounds; then
  if [ ! -x "$PROJECT_DIR/bin/B_bounds" ]; then
    fail B_bounds "binary missing"
  else
    rm -f "$OUT/B_bounds.exit"
    { "$PROJECT_DIR/bin/B_bounds" >"$OUT/B_bounds.stdout" 2>"$OUT/B_bounds.stderr"
      echo $? >"$OUT/B_bounds.exit"; } 2>/dev/null
    rc=$(cat "$OUT/B_bounds.exit")
    if [ "$rc" -eq 0 ]; then
      fail B_bounds "out-of-bounds read did not abort"
    elif ! grep -q "outside the bounds of 'samples'" "$OUT/B_bounds.stderr"; then
      fail B_bounds "no bounds diagnostic; see demos/out/B_bounds.stderr"
    elif ! grep -q "valid: 30" "$OUT/B_bounds.stdout"; then
      fail B_bounds "valid access did not print; see demos/out/B_bounds.stdout"
    else
      pass B_bounds "aborts (exit $rc) with bounds diagnostic"
    fi
  fi
fi

# C: deterministic cleanup on normal and early return.
if matches_filter C_resource; then
  cat >"$OUT/C_resource.expected" <<'EOF'
normal return
close log
run(0)=0
early return
close log
run(1)=1
EOF
  expect_exact C_resource "$OUT/C_resource.expected" "RAII resource cleanup"
fi

# D: class lowering and method dispatch.
if matches_filter D_class; then
  cat >"$OUT/D_class.expected" <<'EOF'
after damage: 70
after heal: 80
through pointer: 75
EOF
  expect_exact D_class "$OUT/D_class.expected" "classes + methods"
fi

# E: sockets + RAII connection cleanup.  The forked client and the server
# interleave, so check each required line instead of a fixed order.
if matches_filter E_networking; then
  run_demo E_networking
  rc=$?
  if [ "$rc" -ne 0 ]; then
    fail E_networking "exited with $rc; see demos/out/E_networking.stderr"
  else
    ok=1
    expect_token E_networking "listening on 127.0.0.1:" || ok=0
    expect_token E_networking "server received: GET / HTTP/1.0" || ok=0
    expect_token E_networking "client received: HTTP/1.0 200 OK" || ok=0
    expect_token E_networking "server closing connection" || ok=0
    if [ "$ok" -eq 1 ]; then
      pass E_networking "loopback HTTP request/response"
    fi
  fi
fi

# F: three threads, RAII-guarded mutex, no lost increments.
if matches_filter F_concurrency; then
  printf 'counter=150000\n' >"$OUT/F_concurrency.expected"
  expect_exact F_concurrency "$OUT/F_concurrency.expected" "RAII mutex + threads"
fi

# G: a valid borrow of a scoped resource.
if matches_filter G_borrow; then
  cat >"$OUT/G_borrow.expected" <<'EOF'
borrowed value: 42
owner still alive
drop slot 42
EOF
  expect_exact G_borrow "$OUT/G_borrow.expected" "scoped borrow"
fi

# H: managed allocation with tracked length and a valid borrowed view.
if matches_filter H_allocation_borrow; then
  printf 'len=4 total=100\n' >"$OUT/H_allocation_borrow.expected"
  expect_exact H_allocation_borrow "$OUT/H_allocation_borrow.expected" "managed allocation"
fi

# I: cleanup on normal exit, continue and early return.
if matches_filter I_raii_safe; then
  cat >"$OUT/I_raii_safe.expected" <<'EOF'
drop 1
drop 2
drop 3
drop 2
early=-1
EOF
  expect_exact I_raii_safe "$OUT/I_raii_safe.expected" "RAII across loops/returns"
fi

# J: type-generic print and scan (input supplied by J_modern_io.stdin).
if matches_filter J_modern_io; then
  printf 'enter count ratio label:count= 7 ratio= 2.5 label= demo values.len= 3' >"$OUT/J_modern_io.expected"
  expect_stdin_stdout J_modern_io "$OUT/J_modern_io.expected" "print/scan without formats"
fi

# K: class state managed through methods, with auto type inference.
if matches_filter K_state_class; then
  printf 'count= 3 average= 8' >"$OUT/K_state_class.expected"
  expect_exact K_state_class "$OUT/K_state_class.expected" "stateful class + auto"
fi

# L: class constructor + destructor with automatic cleanup.
if matches_filter L_class_lifecycle; then
  printf 'total 10drop point 10' >"$OUT/L_class_lifecycle.expected"
  expect_exact L_class_lifecycle "$OUT/L_class_lifecycle.expected" "ctor/dtor lifecycle"
fi

# M: default arguments filled in at each call site.
if matches_filter M_default_args; then
  printf 'first 10 default 6 partial 9' >"$OUT/M_default_args.expected"
  expect_exact M_default_args "$OUT/M_default_args.expected" "default arguments"
fi

# N: range-based for over fixed and managed ranges.
if matches_filter N_range_for; then
  printf 'total 60buffer.len 3' >"$OUT/N_range_for.expected"
  expect_exact N_range_for "$OUT/N_range_for.expected" "range-based for"
fi

# O: modern .cp/.hp extensions with automatic header lowering.
if matches_filter O_extensions; then
  printf 'counter 15' >"$OUT/O_extensions.expected"
  expect_exact O_extensions "$OUT/O_extensions.expected" ".cp/.hp extensions"
fi

# P: standard library provided as .hp headers.
if matches_filter P_std_library; then
  printf 'language C+ scores 2 20\n' >"$OUT/P_std_library.expected"
  expect_exact P_std_library "$OUT/P_std_library.expected" "std .hp library"
fi

echo
echo "C+ demos: $PASS passed, $FAIL failed"
if [ "$FAIL" -ne 0 ]; then
  printf '%s\n' "$FAILED"
  exit 1
fi
exit 0
