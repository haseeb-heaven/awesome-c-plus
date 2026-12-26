# Migrating the showcase to C+ 0.4.0-alpha

Status of the repository after the shared migration (CSH-113, 2026-12-26).
Everything below was measured on this Apple Silicon MacBook Pro (macOS arm64)
with the upstream **`c+ 0.4.0-alpha`** release (`~/.capy/work/cplus-sdk-0.4.0`,
left separate from the 0.3.3 SDK at `~/.capy/work/cplus-sdk`).

## Summary

| Metric | Count |
| --- | ---: |
| Projects in the showcase | 75 (plus `apps/demos`, 76 `build.sh` scripts) |
| Build with 0.4.0-alpha after the shared fixes | **23 / 75** (24 scripts incl. `demos`) |
| Fail to compile with 0.4.0-alpha (per-app source fixes open) | 52 |
| Build-ok suites that pass their tests | **23 / 24** |
| Build-ok suites with a runtime failure | 1 (`cwriter`) |

The shared fixes (compiler pin, driver invocation, CI, scripts, docs) have
landed; the remaining failures are per-project source diagnostics owned by the
four batch threads (CSH-114 to CSH-117). No test was weakened or skipped.

## 1. What changed in the shared tooling

The 0.4.0 driver follows gcc conventions and **removed the `c+ build`
subcommand**: `c+ build src/main.cp` treats `build` as an input path and fails
with `error: cannot read 'build': Is a directory`. That one change caused every
non-diagnostic build failure and is fixed in shared files:

- **Compiler invocation**: `... build <file>` becomes `... <file>` in all 76 `build.sh`
  and all 76 `build.ps1` scripts (gcc-style: `c+ src/main.cp --release -o bin/app`).
- **SDK location**: the fallback path in every `build.sh` now points at
  `~/.capy/work/cplus-sdk-0.4.0/bin/c+`; `scripts/bootstrap-toolchain.sh`
  defaults to `v0.4.0-alpha` and installs into `~/.capy/work/cplus-sdk-0.4.0`.
- **Compiler resolution**: `scripts/build-all.sh`, `test-all.sh` and
  `bench-all.sh` read the pin from `bootstrap-toolchain.sh` and only accept a
  compiler whose `--version` matches it (explicit `$CPLUS` still wins).
- **CI / release workflows**: `GITHUB_PATH` / `CPLUS` point at the 0.4.0 SDK
  path; the macOS Homebrew LLVM install step is gone because the 0.4.0 macOS
  bundle ships `lib/libLLVM.dylib` and `lib/libzstd.1.dylib` next to `bin/c+`.
- **Warning policy**: four scripts that built under the default warning policy
  (`macos-computer-use`, `macos-launcher`, `mu`, `sewing-pattern`) now pass
  `--no-werror` like the other 51, because 0.4.0 promotes warnings to errors by
  default.
- **Tests and benchmarks**: compiler invocations in `tests/*/test_*.py` use the
  gcc-style command line; `~/.capy/work/cplus-sdk` fallbacks now prefer the
  0.4.0 SDK directory.
- **Docs**: `README.md`, `docs/BUILDING.md`, `docs/CONVENTIONS.md`,
  `docs/SAFETY_GUARANTEES.md`, `docs/PLATFORM_SUPPORT_MATRIX.md`, `SECURITY.md`
  and the audit index now name v0.4.0-alpha; BUILDING documents the published
  Windows compiler zips (still untested by CI).
- **Pin check**: `scripts/verify-cplus-version.sh` reads the `CPLUS_VERSION`
  default from `bootstrap-toolchain.sh`, which is now `v0.4.0-alpha`.

## 2. Failure matrix (0.4.0-alpha, release build)

`Errors` is the number of compiler `error:` lines; the last column lists the
diagnostic classes emitted (`LIFETIME` = `[CPLUS-LIFETIME]`, `SAFE-LIFETIME` =
`[CPLUS-LIFETIME] [CPLUS-SAFE-LIFETIME]`, `BOUNDS`, `OWNER`, `FFI`,
`PROVENANCE`, `BORROW`, `ATOMIC`). For passing builds the last column shows the
Python test-suite result.

| Project | Build | Errors | Classes / tests |
| --- | --- | ---: | --- |
| `catatui` | FAIL | 2 | FFI |
| `caudacity` | FAIL | 111 | LIFETIME, OWNER, PROVENANCE |
| `cbash` | FAIL | 76 | LIFETIME, SAFE-LIFETIME, FFI, OWNER |
| `cbison` | FAIL | 1 | SAFE-LIFETIME |
| `cblender` | FAIL | 77 | SAFE-LIFETIME, BOUNDS, OWNER, FFI, BORROW |
| `ccoreutils` | FAIL | 1 | BOUNDS |
| `ccplus` | FAIL | 89 | LIFETIME |
| `cdbstudio` | FAIL | 15 | OWNER, SAFE-LIFETIME, BOUNDS |
| `cduck` | FAIL | 153 | LIFETIME, SAFE-LIFETIME, BORROW |
| `cemacs` | FAIL | 117 | LIFETIME, SAFE-LIFETIME, OWNER, BOUNDS, FFI |
| `cflex` | FAIL | 5 | SAFE-LIFETIME |
| `cgdb` | FAIL | 23 | LIFETIME, BORROW, OWNER, SAFE-LIFETIME |
| `cgimp` | FAIL | 408 | LIFETIME, SAFE-LIFETIME, OWNER |
| `cgit` | FAIL | 28 | LIFETIME, SAFE-LIFETIME, OWNER, FFI |
| `chaproxy` | FAIL | 1 | PROVENANCE |
| `chtop` | FAIL | 3 | BOUNDS, SAFE-LIFETIME |
| `cinkscape` | FAIL | 63 | SAFE-LIFETIME, LIFETIME, OWNER, PROVENANCE, FFI, BORROW |
| `ckafka` | FAIL | 3 | SAFE-LIFETIME, BOUNDS |
| `cleveldb` | FAIL | 6 | PROVENANCE |
| `clsp` | FAIL | 20 | BOUNDS, SAFE-LIFETIME |
| `cmc` | FAIL | 76 | LIFETIME, BOUNDS, FFI |
| `cmemcached` | FAIL | 2 | OWNER |
| `cnginx` | FAIL | 10 | SAFE-LIFETIME, OWNER, PROVENANCE, FFI, BOUNDS |
| `cobs` | FAIL | 5 | BOUNDS, PROVENANCE |
| `cpg` | FAIL | 63 | SAFE-LIFETIME, LIFETIME, OWNER, FFI, BOUNDS, BORROW |
| `cpip` | FAIL | 7 | FFI, BOUNDS |
| `cplus-anything` | FAIL | 5 | BOUNDS |
| `cplusdb` | FAIL | 27 | SAFE-LIFETIME, OWNER |
| `cpostman` | FAIL | 28 | LIFETIME, BORROW, FFI |
| `cprometheus` | FAIL | 4 | FFI, SAFE-LIFETIME, BORROW, ATOMIC |
| `cpython` | FAIL | 2 | LIFETIME, SAFE-LIFETIME |
| `credis` | FAIL | 59 | SAFE-LIFETIME, OWNER, FFI |
| `crsync` | FAIL | 1 | PROVENANCE |
| `csh` | FAIL | 79 | LIFETIME, SAFE-LIFETIME, OWNER, FFI, BOUNDS |
| `cshell-parser` | FAIL | 2 | LIFETIME, SAFE-LIFETIME |
| `csql-parser` | FAIL | 4 | BORROW, LIFETIME, SAFE-LIFETIME |
| `csqlite` | FAIL | 27 | SAFE-LIFETIME, OWNER, FFI, BOUNDS |
| `cssh` | FAIL | 5 | SAFE-LIFETIME, OWNER |
| `cstudio` | FAIL | 6 | PROVENANCE, OWNER |
| `ctmux` | FAIL | 14 | LIFETIME, BOUNDS |
| `ctreesitter` | FAIL | 55 | LIFETIME, OWNER, BOUNDS, PROVENANCE |
| `cvi` | FAIL | 4 | BOUNDS |
| `cwasm` | FAIL | 323 | LIFETIME, SAFE-LIFETIME, BOUNDS, PROVENANCE, OWNER |
| `cwget` | FAIL | 7 | LIFETIME, FFI |
| `cwireshark` | FAIL | 56 | LIFETIME |
| `fleam-ide` | FAIL | 11 | PROVENANCE, BOUNDS, SAFE-LIFETIME, FFI |
| `rivet-actors` | FAIL | 1 | SAFE-LIFETIME |
| `smoo` | FAIL | 12 | BOUNDS, PROVENANCE, BORROW, FFI, OWNER |
| `stillroom-backend` | FAIL | 173 | LIFETIME |
| `theos-reader` | FAIL | 72 | LIFETIME, OWNER, SAFE-LIFETIME, BORROW |
| `tic-tac-toe` | FAIL | 19 | LIFETIME, BOUNDS |
| `uq` | FAIL | 33 | SAFE-LIFETIME, FFI, BORROW, LIFETIME |
| `cawk` | PASS | 0 | PASS |
| `cbrowser` | PASS | 0 | PASS |
| `ccurl` | PASS | 0 | PASS |
| `cdu` | PASS | 0 | PASS |
| `cedit` | PASS | 0 | PASS |
| `celf` | PASS | 0 | PASS |
| `cfd` | PASS | 0 | PASS |
| `cformat` | PASS | 0 | PASS |
| `cgrep` | PASS | 0 | PASS |
| `cjq` | PASS | 0 | PASS |
| `ctools` | PASS | 0 | PASS |
| `cwriter` | PASS | 0 | FAIL (runtime) |
| `demos` | PASS | 0 | PASS |
| `doom-cplus` | PASS | 0 | PASS |
| `formula-cplus` | PASS | 0 | PASS |
| `last-drop` | PASS | 0 | PASS |
| `macos-computer-use` | PASS | 0 | PASS |
| `macos-launcher` | PASS | 0 | PASS |
| `maze-3d` | PASS | 0 | PASS |
| `mu` | PASS | 0 | PASS |
| `pacman` | PASS | 0 | PASS |
| `retro-maze-3d` | PASS | 0 | PASS |
| `sewing-pattern` | PASS | 0 | PASS |
| `snake` | PASS | 0 | PASS |

## 3. Error classes and remediation patterns

All counts are `error:` lines across the failing projects.

| Class | Errors | Projects | Typical message |
| --- | ---: | ---: | --- |
| `CPLUS-LIFETIME` (uninitialized) | 1723 | 25 | `variable 'n' is uninitialized (read before it is initialized)` |
| `CPLUS-LIFETIME` + `SAFE-LIFETIME` | 389 | 30 | `use-after-free: member access through released pointer`, `null pointer dereference`, `null pointer subscript`, `null pointer argument N passed to fprintf` |
| `CPLUS-BOUNDS` + `SAFE-BOUNDS` | 89 | 22 | `negative array index on 'stack'`, `array index 1 exceeds stack array 'faces' of 4 bytes` |
| `CPLUS-OWNER` | 90 | 22 | `double free of 'buf'`, `double free after call to '...' which frees its argument` |
| `CPLUS-FFI` | 51 | 19 | `format string in snprintf is not a string literal`, `snprintf return value used as index into its destination` |
| `CPLUS-PROVENANCE` | 36 | 12 | `stale pointer: ... superseded by realloc`, `invalid reassignment: pointer 'p' is overwritten while it still owns an unreleased allocation` |
| `CPLUS-BORROW` | 15 | 11 | `borrow 'b' of local 'b' cannot escape the function` |
| `CPLUS-ATOMIC` | 1 | 1 | `atomic store/RMW uses memory_order_acquire` |

0.4.0 tightened the ownership, provenance and lifetime analysis (upstream
CHANGELOG: "ownership round 2 and residuals", "destruction state and exception
safety", "inlined safety guards"). Most new errors are real patterns the old
compiler did not check.

### EC-1: uninitialized `CPLUS-LIFETIME` (largest class, 1723 errors)

Pattern: a local declared without an initializer and read on a path the
compiler cannot prove the callee filled, most often an out-parameter:

```c
int a;                                   /* error: variable 'a' is uninitialized */
if (!parse_time(argv[1], &a)) return 0;  /* compiler does not assume parse_time wrote it */
```

Fix: initialize at declaration (`int a = 0;`, `char *cp = NULL;`). This is
always safe and usually clears whole files at once (in `caudacity`
`script.hp`, 107 of 111 errors are this pattern).

### EC-2: `SAFE-LIFETIME` null dereference, null subscript, use-after-free

```c
win_free_node(n->a);
win_free_node(n->b);
... n->a->...            /* use-after-free: member access through released pointer */
p->field                 /* null pointer dereference after unchecked malloc/strdup */
argv[i]                  /* null pointer argument 0 passed to strlen */
```

Fixes:
- Guard every pointer that can be NULL right after allocation/lookup
  (`if (!p) return ...;`) before member access, subscript or a libc call.
- After a recursive/free helper (`win_free_node`, `dict_free_plain`,
  `engine_close`, ...) do not touch the freed node; clear the parent link
  (`parent->a = NULL;`) or `return` immediately.
- For functions that consume their argument, document the ownership and do not
  keep a reference to it afterwards.

### EC-3: `BOUNDS` negative index, out-of-range stack/heap index, format overflow

```c
out[o++] = ...;                 /* negative array index on stack array 'out' (o is signed) */
if (o > 0 && out[o - 1]) ...    /* index -1 is negative on the same path */
faces[k]                        /* array index 1 exceeds stack array 'faces' of 4 bytes */
sprintf(buf, "%s", big)         /* format write of N bytes exceeds stack array 'out' */
```

Fixes:
- Make running indices unsigned (`size_t`/`unsigned`) or clamp before use:
  `if (o > 0 && o < cap) ...`.
- When the compiler reads an extent smaller than the real object (e.g. a
  `faces` array vs. a pointer to its first element), pass the object with its
  extent or use a counted loop helper.
- Size the destination for the worst case or use `snprintf` with the real size.

### EC-4: `OWNER` double free / free after a consuming helper

```c
if (cond) { free(buf); }
...
free(buf);                      /* double free of 'buf' on some branch path */
dict_free_plain(d); free(d);    /* double free after call to 'dict_free_plain' */
```

Fixes: set the pointer to `NULL` after freeing (`free(buf); buf = NULL;`), or
restructure so each path frees once; when a helper frees its argument, remove
the caller's `free()`.

### EC-5: `PROVENANCE` realloc retirement and overwritten owned pointers

```c
Vec3 *np = (Vec3 *)realloc(m->pos, ...);
... m->pos[i] ...               /* stale pointer: provenance superseded by realloc */
line = read_next();             /* invalid reassignment: 'line' still owns an allocation */
```

Fixes:
- Use only the `realloc` result after a successful call
  (`if (!np) { ... return ...; } m->pos = np;` and never the old handle).
- Free (or hand off) the old allocation before assigning a new one to the same
  owned pointer variable, or introduce a second variable.

### EC-6: `FFI` non-literal format string and `snprintf` index

```c
snprintf(buf, n, CbBuf_cstr(&spec), arg);   /* format string is not a string literal */
int k = snprintf(dst, n, ...);
dst[k] = '\0';                              /* return value used as index into dst */
```

Fixes:
- Never pass a runtime string as a format; use a literal or a fixed set of
  `snprintf` calls (`"%s"` with the runtime value).
- Clamp the `snprintf` return: `int k = snprintf(...); if (k < 0) k = 0;
  if ((size_t)k >= sizeof dst) k = sizeof dst - 1; dst[k] = '\0';`.

### EC-7: `BORROW` local borrow escaping

```c
return v.s;                      /* borrow 'v' of local 'v' cannot escape the function */
*out = (Buf){ ... parts ... };   /* borrow 'parts' of local 'parts' escapes via out */
```

Fix: the returned/stored pointer must outlive the function: return an owned
copy (`strdup`), a caller-provided buffer, or the whole struct by value. Do not
return or store a pointer into a local array/struct.

### EC-8: `ATOMIC`

`cprometheus` uses `memory_order_acquire` on a store; a store cannot have
acquire semantics. Use `memory_order_release` for stores and
`memory_order_acquire` for loads (or the SDK's `_default` macros).

### EC-9: warning policy and runtime conversion checks

0.4.0 makes warnings fatal unless `--no-werror` is passed, and adds
`[CPLUS-FFI]` unverifiable-extent warnings for raw pointer parameters. The four
scripts that omitted the flag now pass it, matching the other 51. Warnings stay
diagnostic only; they do not enable `--strict`.

Separately, `cwriter --selftest` now aborts at runtime with
`C+ runtime error: implicit integer conversion: implicit conversion from a
32-bit signed value changed it to a 8-bit unsigned value`; the fix is an
explicit cast at the narrowing site (batch D).

## 4. Tests and benchmark smoke

- The 24 build-ok scripts were run through `scripts/test-all.sh` with the 0.4.0
  compiler first on PATH: **23 pass their full suite**; `cwriter`
  fails as described in EC-9.
- Compiler invocations inside `tests/*/test_*.py` were moved to the gcc-style
  command line so the formatter and demo harnesses run again.
- Benchmark smoke (`scripts/bench-all.sh` on the 24 build-ok projects): **24 / 24 ok**
  (154 s total, 0 failed).

## 5. What remains (per batch)

The 52 failing scripts are per-app source fixes owned by the four
batch threads (alphabetic ranges from the migration brief):

- **CSH-114 batch A (catatui .. cformat):** `catatui`, `caudacity`, `cbash`, `cbison`, `cblender`, `ccoreutils`, `ccplus`, `cdbstudio`, `cduck`, `cemacs`, `cflex`
- **CSH-115 batch B (cgdb .. cplusdb):** `cgdb`, `cgimp`, `cgit`, `chaproxy`, `chtop`, `cinkscape`, `ckafka`, `cleveldb`, `clsp`, `cmc`, `cmemcached`, `cnginx`, `cobs`, `cpg`, `cpip`, `cplus-anything`, `cplusdb`
- **CSH-116 batch C (cpostman .. cwasm):** `cpostman`, `cprometheus`, `cpython`, `credis`, `crsync`, `csh`, `cshell-parser`, `csql-parser`, `csqlite`, `cssh`, `cstudio`, `ctmux`, `ctreesitter`, `cvi`, `cwasm`
- **CSH-117 batch D (doom-cplus .. uq):** `cwget`, `cwireshark`, `fleam-ide`, `rivet-actors`, `smoo`, `stillroom-backend`, `theos-reader`, `tic-tac-toe`, `uq`

`cwriter` builds but its runtime self-test fails (EC-9); it stays on the batch D
list. Each batch should re-run `scripts/build-all.sh <projects>` and
`scripts/test-all.sh <projects>` with the 0.4.0 compiler and rebuild the `dist/`
release binaries so the committed dist matches the 0.4.0 toolchain.

## 6. Verification commands

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
c+ --version                       # C+ 0.4.0-alpha
scripts/verify-cplus-version.sh    # c+ version OK (pin v0.4.0-alpha)
scripts/build-all.sh --release     # build matrix
scripts/test-all.sh                # test matrix
```
