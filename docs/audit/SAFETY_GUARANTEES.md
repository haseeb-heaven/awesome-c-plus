# C+ Safety Guarantees — audit (Phase 1, workstream A3)

- **Audit snapshot:** `haseeb-heaven/awesome-c-plus` at `331799e` (develop, 2026-12-26).
- **Toolchain used:** installed `c+` 0.3.3-alpha (`~/.capy/work/cplus-sdk/bin/c+`). Compiler documentation and source were read from `haseeb-heaven/c-plus` at `9c15a75` (latest release `v0.4.0-alpha`, published 2026-12-25T18:20:36Z; the showcase pins `v0.3.3-alpha`).
- **Method:** read the compiler's own safety documentation (`docs/LIMITATIONS.md`, `docs/NULLABILITY_AND_OWNERSHIP.md`, `docs/SAFETY_QUALIFICATION.md`, `docs/CAPABILITIES.md`, `README.md` pillar table), compared every marketing statement in the showcase docs against those statements, audited every project `build.sh` / `build.ps1` for the flags it actually passes, and compiled small probe programs with the pinned compiler to confirm observed behaviour.
- **Scope:** safety claims and guarantees only. No application source was modified.

## 1. Bottom line

C+ 0.3.3-alpha is **not a memory-safe language in general**. It is a C-compatible source-to-source feature layer with a static analyser for a listed set of patterns, runtime guards for known-extent bounds and managed allocation, and an explicit fail-closed `--strict` mode. The compiler's own documentation says this explicitly:

> **Experimental alpha — not production-ready.** C+ 0.4.0-alpha provides compiler- and runtime-assisted checks for supported patterns, but it is **not memory-safe in every situation**. Do not represent it as production-grade memory safety.
> — `haseeb-heaven/c-plus` `docs/LIMITATIONS.md:3-6`

The showcase's root README and `docs/BUILDING.md` instead describe C+ unqualified as "the memory-safe, C-compatible language". That is the highest-severity documentation/safety finding in this audit (`A3-SAFE-01`). A second, concrete gap is that **50 of 74 project build scripts pass `--no-werror`**, disabling the compiler's warnings-as-errors policy, and **none** uses `--strict` (`A3-SAFE-02`).

## 2. What the compiler guarantees (verified against its documentation and local probes)

### 2.1 Statically prevented or diagnosed (DEFAULT safe mode)

| Property | What is checked | Honest limits (from C+ docs) |
| --- | --- | --- |
| Nullability (`[CPLUS-NONNULL]`) | Assignment of an exact null constant (`NULL`, `0`, `(T*)0`, `0U`) to a non-nullable pointer, returning it, or passing it as a pointer argument; pointers are non-nullable by declaration unless marked `CPLUS_NULLABLE` | Token-level declaration scan, not type-/flow-sensitive. False negatives documented: `nullptr`, brace/designated initializers, values behind macros, parenthesised `(0)`, struct-field writes. Only `.cp`/`.hp` files are checked. (`docs/NULLABILITY_AND_OWNERSHIP.md` §1) |
| Known-extent bounds | Constant out-of-range index rejected at compile time; dynamic indices into fixed-size arrays get `__cplus_bounds_check` runtime checks inserted after static analysis | Unknown extents (C buffers, raw pointers from FFI) are reported `[CPLUS-FFI] pointer parameter '…' has unverifiable extent`; dataflow through memory is not tracked. |
| Resource cleanup / RAII | `resource struct T` / `class` with `drop()` are destroyed exactly once at scope exit (return / break / continue / loop iteration), explicit double-drop diagnosed, moved-from value tracked (`cplus_move`) | Exceptions are `setjmp`/`longjmp`: **no destructor runs during propagation**; safe/STRICT mode rejects same-TU throwing calls that bypass a live owner; unresolved function-pointer/extern/cross-TU calls are rejected only in `--strict`. |
| Managed allocations | `managed T *p = cplus_new(...)` etc. auto-released; double release and same-TU use-after-release are diagnosed; `p = realloc(p, …)` rejected; use of pre-realloc pointer rejected outside the proven-NULL branch | Plain `malloc`/`free` pointers are ordinary C and carry no automatic cleanup. |
| Out-parameter escape | Returning the address of a frame-local through `*out` / `out->f` / casts / alias / conditionals / integer round-trip is rejected in DEFAULT and STRICT | Laundering through a local array element (`slot[0] = &local; *out = slot[0]`) is **accepted in both modes** — no memory dataflow. |
| Raw-C extents | Constrained `strncpy` fills, flexible-array copy overruns, provably-negative signed/unsigned comparisons, cross-TU declaration mismatches via manifests | Plain C boundaries remain trusted; cross-TU function pointer effects accepted in DEFAULT (rejected in STRICT). |

### 2.2 Runtime checks (inserted in safe builds, including `--release --sanitize=none`)

- Dynamic bounds guard: local probe `int a[4]; int i = argc + 3; a[i];` built with `c+ build dbounds.cp --release --sanitize=none -o dbounds` compiled and then aborted at run time with:
  `C+ error: index 4 is outside the bounds of 'a' (length 4)` (exit 134 / SIGABRT).
- Constant out-of-range index (local probe `a[4]` with constant 4) is rejected at compile time with:
  `help: array contains 4 elements; valid indices are 0..3`.
- Managed-allocation double-release guard at run time: `CPLUS_EXIT_DOUBLE_FREE` (exit 104) per `docs/LIMITATIONS.md`.
- `--auto-runtime` makes some runtime violations catchable as C+ exceptions; not used by any showcase build script.
- Sanitizer support is host/backend dependent and explicitly probed (`--sanitize=address|undefined|memory|thread|leak|cfi|integer`); on the pinned macOS host only `undefined`/`integer` are claimed, and the showcase strips even those with `--sanitize=none` so binaries run without the LLVM runtime dylib.

### 2.3 Explicit non-guarantees and remaining UB

From `docs/LIMITATIONS.md` §7 and `docs/NULLABILITY_AND_OWNERSHIP.md` §2 (all are current for 0.3.3-alpha):

- **No general memory safety, borrow checker, typed lifetimes or alias-exclusivity rules.** Only single-call write/write aliasing between two arguments is rejected; read/write overlap (`fill(p, p)`) and across-statement aliasing are accepted.
- **Raw pointers are one word with no metadata/generation tag.** A stale pointer that crosses a translation unit after the allocator reuses the address is not detected in DEFAULT mode (`--strict` fails closed).
- **C interop is trusted by default.** Calling an ordinary C function needs no annotation (`FFI-1`); unverifiable pointer extents surface as `[CPLUS-FFI]` warnings, and those warnings become non-fatal with `--no-werror`.
- **`--legacy-c` disables C+ analysis** and is documented as NOT safe; `--default` "is not a promise that every unverified operation is safe".
- **`--no-werror` opts out of warnings-as-errors** and "is not a safety gate and unavailable as a proof in STRICT mode".
- **WASM targets:** `wasm32-wasi` keeps lowering, static bounds/non-null, AST/ownership analysis and `--strict` ahead of lowering, but sanitizers, threads, `--auto-runtime` and `c+ run` are rejected; the detached browser pipeline (the one the showcase uses) is **lowering-only** — no AST/ownership analysis and no STRICT (`docs/CAPABILITIES.md` safety matrix; `docs/WEBASSEMBLY.md`).
- **Not implemented:** implicit `this->field`, inheritance/virtual dispatch/access control, general leak detection, data-race verification (static lockset only), full ISO C coverage, `move`/`borrow`/`cplus_trusted` language names.
- **Conditional leaks and goto/switch paths:** reported advisingly or accepted (`UNSUPPORTED-BY-DESIGN`).
- **Loops:** loop-carried double release is caught by the runtime guard, not statically (no loop fixpoint).
- `docs/SAFETY_QUALIFICATION.md` states: "Passing gates are not a proof of complete memory safety or production readiness."

### 2.4 Compiler-version drift

The showcase README badge, `docs/BUILDING.md`, `scripts/bootstrap-toolchain.sh` and every recorded benchmark pin **C+ v0.3.3-alpha** (released 2026-12-23). The C+ repository's latest release is **v0.4.0-alpha** (2026-12-25T18:20:36Z), whose changelog lists safety-relevant fixes (new `wasm32-wasi` target, an out-parameter escape unsoundness fixed, ownership round 2, inlined guards). The showcase does not state which compiler version produced its release binaries beyond the v0.3.3 badge. Upgrading is a decision, not a claim of wrongness — but the present documentation presents 0.3.3-alpha as current without noting 0.4.0-alpha exists.

## 3. How the showcase actually builds (measured)

Inventory over `apps/*/build.sh` + `games/*/build.sh` (75 scripts: 74 projects + `apps/demos`):

| Flag | Scripts | Meaning |
| --- | ---: | --- |
| `--sanitize=none` | 70 | Drops the dynamic UBSan runtime (and any compile-time/run-time sanitizer). |
| `--default` | 35 | Explicit DEFAULT mode (report proven errors, warn if unverified). |
| `--no-werror` | 50 | Turns warnings-as-errors off, so unverified-operation diagnostics are non-fatal. |
| `--strict` | 0 | Fail-closed mode is never used. |
| `--legacy-c` | 0 passed (2 mentions in comments) | No script passes it. |
| `--auto-runtime` | 0 | Not used. |

- **No `--sanitize=none`:** `apps/cmemcached/build.sh`, `apps/tic-tac-toe/build.sh`, `games/maze-3d/build.sh`, `games/retro-maze-3d/build.sh`, `games/snake/build.sh`. The committed dist binaries for `cmemcached` and `tic-tac-toe` therefore link `@rpath/libclang_rt.ubsan_osx_dynamic.dylib` (see `A3-SAFE-04`).
- **Non-C+ source:** 141,835 lines of `.cp`/`.hp`; 6 `.m` Objective-C shims (3,479 lines) — `apps/smoo/src/smoo_font.m`, `apps/cbrowser/src/bridge.m`, `apps/cobs/src/bridge.m`, `apps/macos-computer-use/src/shim.m`, `apps/macos-launcher/src/mac_shim.m`, `apps/tools/termshot.m`. These sit outside the C+ analyser and the root README does not qualify the "built in C+" claim for those projects.
- **WASM build path:** `web/build-wasm.sh` runs `c+ build <src> --release --no-werror --emit-c …` and links with `clang --target=wasm32 -nostdlib` against `web/wasm_shim/` (its own mini-libc). It is not the compiler's `--target=wasm32-wasi` path and carries `--no-werror`; the C+ capability matrix says the detached browser pipeline performs lowering only (no AST/ownership analysis, no STRICT). The showcase README says the WASM builds come from the same sources but does not state the safety-analysis difference.

## 4. Findings

Severity scale: **HIGH** = materially false or unsafe claim that a reader would rely on; **MEDIUM** = misleading/incomplete claim or a weakened safeguard with limited practical impact; **LOW** = minor inaccuracy; **INFO** = observation/decision.

---

### A3-SAFE-01 — Root README and BUILDING describe C+ as simply "memory-safe"
- **Severity:** HIGH
- **Affected files:** `README.md:10-12`, `README.md:90-104`, `docs/BUILDING.md:3-5`
- **Reproduction:**
  ```sh
  grep -n 'memory-safe' README.md docs/BUILDING.md
  ```
- **Evidence:** `README.md:11-12` — "Real-world CLI tools, desktop apps, AI utilities and games built in **C+** — the memory-safe, C-compatible language from haseeb-heaven/c-plus."; `docs/BUILDING.md:4` — "C+ is a memory-safe, C-compatible language". The compiler's own current documentation says the opposite qualification (`c-plus/docs/LIMITATIONS.md:3-6`): "**Experimental alpha — not production-ready** … it is **not memory-safe in every situation**. Do not represent it as production-grade memory safety." Its README's four-pillar table marks memory safety "Not general safety: no borrow checker or typed lifetimes, no generation tags, memory escapes accepted, global-pointer races unseen, WASM skips ownership analysis."
- **Recommended fix:** Replace the unqualified phrase in both files with the compiler's own framing: "a C-compatible alternative with compiler- and runtime-assisted safety checks for supported patterns (experimental alpha; not memory-safe in every situation)". Add a short "Safety guarantees in this showcase" section linking `docs/audit/SAFETY_GUARANTEES.md` and the compiler's `docs/LIMITATIONS.md`; note the ObjC shim exception and the WASM lowering-only caveat.
- **Acceptance criteria:** No showcase document states or implies that C+ is memory-safe in general; every safety-sensitive claim links to or repeats the compiler's stated limits.
- **Workstream:** docs

---

### A3-SAFE-02 — Half the build scripts disable warnings-as-errors, none uses `--strict`
- **Severity:** HIGH
- **Affected files:** 50 of 74 project `build.sh`, e.g. `apps/ccoreutils/build.sh:19`, `apps/cbash/build.sh:27`, `apps/cblender/build.sh:32`, `apps/ckafka/build.sh`, `apps/cgimp/build.sh:91`; `web/build-wasm.sh:68,76`
- **Reproduction:**
  ```sh
  for f in apps/*/build.sh games/*/build.sh; do grep -q -- '--no-werror' "$f" && echo "$f"; done | wc -l   # 50
  grep -l -- '--strict' apps/*/build.sh games/*/build.sh | wc -l                                        # 0
  cat > /tmp/leak.cp <<'EOF'
  #include <stdlib.h>
  int main(void) { int *p = (int *)malloc(16); if (!p) return 1; return 0; }
  EOF
  c+ build /tmp/leak.cp --release --default --no-werror --sanitize=none -o /tmp/leak
  ```
- **Evidence:** `grep` counts above (50 `--no-werror`, 35 `--default`, 0 `--strict`). The leak probe prints only a warning (`warning: allocation 'p' leaks on this return path`) and **builds successfully** (exit 0) with `--no-werror`; without it the same diagnostic is a warning-as-error. C+ CLI help describes `--no-werror` as "opt out of warning-as-error (diagnostic only; not a safety gate, and unavailable as a proof in STRICT mode)". The compiler docs note warnings-as-errors are on by default in safe mode and that `--default` is not a promise of safety.
- **Recommended fix:** Remove `--default --no-werror` from release builds (fix the warnings they suppress), and add at least a CI `--strict` check job per project. If a specific project truly cannot compile without `--no-werror`, record the reason in its README and track the suppressed diagnostics; never describe those builds as checked/strict. Report the count of remaining `--no-werror` builds in the README.
- **Acceptance criteria:** `scripts/build-all.sh` release build passes with no `--no-werror`/`--default` flags on any project that claims checked safety; CI fails on any new `--no-werror` in a release `build.sh`; `--strict` pass status is recorded per project.
- **Workstream:** safety

---

### A3-SAFE-03 — Objective-C/C shims and FFI boundaries are outside the C+ analyser but unmentioned in safety claims
- **Severity:** MEDIUM
- **Affected files:** `apps/smoo/src/smoo_font.m`, `apps/cbrowser/src/bridge.m`, `apps/cobs/src/bridge.m`, `apps/macos-computer-use/src/shim.m`, `apps/macos-launcher/src/mac_shim.m`, `apps/tools/termshot.m`; root `README.md` "Why C+"
- **Reproduction:**
  ```sh
  find apps games -name '*.m' | wc -l                      # 6
  find apps games -name '*.m' | xargs wc -l | tail -1      # 3479 lines
  ```
- **Evidence:** 3,479 lines of Objective-C compile with clang outside C+ analysis. The compiler's C+ interop model is direct/trusted C calls; unverifiable pointer extents are only warnings and are further weakened by `--no-werror` (`A3-SAFE-02`). The README's "built in C+" framing never notes these shims.
- **Recommended fix:** Add a per-project "Language composition" row (e.g. `.cp` lines vs `.m` lines) and a global note that C/ObjC bridges are outside C+ safety checks, matching the compiler's own FFI rule ("the safe/unsafe boundary is the C ABI itself").
- **Acceptance criteria:** Every project containing a `.m`/`.c` shim states it in its README; root README acknowledges the boundary.
- **Workstream:** safety

---

### A3-SAFE-04 — Committed dist binaries for `cmemcached` and `tic-tac-toe` depend on the UBSan dylib, contradicting the documented build flags
- **Severity:** MEDIUM
- **Affected files:** `apps/cmemcached/build.sh`, `apps/tic-tac-toe/build.sh`, `apps/cmemcached/dist/cmemcached-macos-arm64`, `apps/tic-tac-toe/dist/tic-tac-toe-macos-arm64`, `README.md:81-84`, `docs/BUILDING.md:84-88`
- **Reproduction:**
  ```sh
  otool -L apps/cmemcached/dist/cmemcached-macos-arm64
  otool -L apps/tic-tac-toe/dist/tic-tac-toe-macos-arm64
  grep -n -- '--sanitize=none' apps/cmemcached/build.sh apps/tic-tac-toe/build.sh
  ```
- **Evidence:** both binaries show `@rpath/libclang_rt.ubsan_osx_dynamic.dylib`; neither build script passes `--sanitize=none`. The README states: "Release binaries are built with `--release --sanitize=none` … the dynamic UBSan dylib … is dropped so they run on machines without Homebrew LLVM."
- **Recommended fix:** Add `--sanitize=none` to both build scripts and rebuild their `dist/` binaries; add an automated check that no committed `dist/*-macos-arm64` links a Homebrew/LLVM runtime.
- **Acceptance criteria:** No dist binary links `libclang_rt.*` or `/opt/homebrew` except the documented SDL3/OpenSSL/curl dependencies; README remains true.
- **Workstream:** safety

---

### A3-SAFE-05 — Safety limitations of the C+ compiler are not stated anywhere in showcase docs
- **Severity:** MEDIUM
- **Affected files:** `README.md` (Why C+ / Build sections), `docs/BUILDING.md`
- **Reproduction:** `rg -n 'borrow|lifetime|limitations|unsafe|legacy-c|strict' README.md docs/BUILDING.md docs/CONVENTIONS.md`
- **Evidence:** no showcase doc explains that there is no borrow checker/typed lifetimes, that raw pointers are untagged, that C interop is trusted, that `--legacy-c` is unsafe, or that the browser WASM path skips ownership analysis. The compiler's `docs/LIMITATIONS.md` §7 and `docs/CAPABILITIES.md` are the authoritative statement and are not linked.
- **Recommended fix:** Link the compiler's `docs/LIMITATIONS.md` and `docs/NULLABILITY_AND_OWNERSHIP.md` from the showcase README and BUILDING, and summarise the non-guarantees in one table (can reuse §2.3 of this file).
- **Acceptance criteria:** README contains a "Safety model and its limits" section citing compiler docs and naming the WASM/`--legacy-c` caveats.
- **Workstream:** docs

---

### A3-SAFE-06 — Compiler-version drift: showcase pins C+ 0.3.3-alpha while 0.4.0-alpha is the current release
- **Severity:** INFO / MEDIUM (decision needed)
- **Affected files:** `README.md:4,28,258,342`, `docs/BUILDING.md:3-4,24-28`, `scripts/bootstrap-toolchain.sh:18`, every `benchmarks/*/results.md` header
- **Reproduction:**
  ```sh
  gh release list -R haseeb-heaven/c-plus -L 3
  ~/.capy/work/cplus-sdk/bin/c+ --version
  ```
- **Evidence:** showcase/toolchain report `C+ 0.3.3-alpha`; C+ latest release is `v0.4.0-alpha` (2026-12-25T18:20:36Z). The C+ CHANGELOG lists `0.4.0-alpha` additions/fixes (new `wasm32-wasi` target, #441 out-parameter unsoundness fix, ownership round 2, inlined guards) plus a changed driver. The showcase badges and docs present v0.3.3-alpha as the current compiler without a note.
- **Recommended fix:** Either upgrade the pinned toolchain/tests/benchmarks to 0.4.0-alpha (separate workstream) or add an explicit "Built and measured with C+ 0.3.3-alpha; 0.4.0-alpha exists" note and a version-drift check. Do not claim "latest".
- **Acceptance criteria:** One documented compiler version across badge, bootstrap script, BUILDING, and benchmark result headers, with an explicit note when a newer C+ release exists.
- **Workstream:** docs

---

### A3-SAFE-07 — Browser WASM pipeline is lowering-only and bypasses C+ static safety checks; docs don't say so
- **Severity:** LOW
- **Affected files:** `web/build-wasm.sh:68,76` (`--no-werror --emit-c`), `README.md:217-239`
- **Reproduction:**
  ```sh
  grep -n -- '--no-werror\|--emit-c' web/build-wasm.sh | head
  grep -n 'Browser playground' /tmp/cplus-src/docs/CAPABILITIES.md
  ```
- **Evidence:** compiler capability matrix: browser pipeline "C+ lowering (yes)" / "Clang AST safety + ownership analysis: no (lowering only)" / "`--strict`: no (fixed Safe lowering)". The showcase's WASM builder also passes `--no-werror`, and links its own `wasm_shim` libc rather than the compiler's runtime. Runtime bounds checks in the native builds are not claimed for the browser builds by the compiler docs.
- **Recommended fix:** State in README's "Run in the browser" section that WASM builds are lowering-only, not safety-analysed like native builds; link the compiler capability matrix.
- **Acceptance criteria:** README's WASM section carries an explicit caveat.
- **Workstream:** docs

---

## 5. Evidence commands index

```sh
# inventory of build flags
for f in apps/*/build.sh games/*/build.sh; do :; done
for flag in '--sanitize=none' '--default' '--no-werror' '--strict' '--legacy-c'; do
  printf '%s %s\n' "$flag" "$(grep -l -- "$flag" apps/*/build.sh games/*/build.sh | wc -l)"
done

# binary dependency check (macOS)
for f in apps/*/dist/*-macos-arm64 games/*/dist/*-macos-arm64; do
  otool -L "$f" | grep -vE '^\s*(/usr/lib|/System|.*:)' && echo "$f"
done

# local probes
c+ build /tmp/a3probe/dbounds.cp --release --sanitize=none -o /tmp/dbounds && /tmp/dbounds
```

## Phase 2 fix status (CSH-110)

- **A3-SAFE-01 / A3-DOC-03 — fixed.** Root `README.md` and `docs/BUILDING.md` no longer describe C+ as "memory-safe"; both carry the compiler's qualified wording and link the compiler's `LIMITATIONS.md`. A user-facing [docs/SAFETY_GUARANTEES.md](../SAFETY_GUARANTEES.md) summarises the guarantees and non-guarantees above.
- **A3-SAFE-02 — documented, not changed.** No `build.sh` was edited (out of this workstream's file ownership). The current counts (75 projects: 51 `--no-werror`, 36 `--default`, 0 `--strict`, 70 `--sanitize=none`) are stated in `docs/SAFETY_GUARANTEES.md` and the generated `docs/PLATFORM_SUPPORT_MATRIX.md`; removing `--no-werror` / adding a `--strict` gate remains open.
- **A3-SAFE-03 — documented.** The six Objective-C shims (3,479 lines) and the trusted C ABI boundary are stated in `docs/SAFETY_GUARANTEES.md` and the root README Safety section.
- **A3-SAFE-04 — documented.** The two `dist/` binaries that still link `libclang_rt.ubsan_osx_dynamic.dylib` (`cmemcached`, `tic-tac-toe`) are listed in the README runtime-dependency table and the platform matrix; their build scripts remain unchanged.
- **Compiler-version drift (A3-SAFE-05) — documented.** `docs/SAFETY_GUARANTEES.md` states the showcase is pinned to v0.3.3-alpha and has not migrated to v0.4.0-alpha.
