# Safety guarantees

This page states what the C+ compiler and the projects in this showcase actually
check, and — just as importantly — what they do not. It is derived from the
compiler's own documentation and from the build flags the repository really
passes; the full audit with reproduction commands is in
[docs/audit/SAFETY_GUARANTEES.md](audit/SAFETY_GUARANTEES.md).

## C+ is not a memory-safe language in general

The compiler is pinned to **C+ v0.3.3-alpha**, an experimental alpha. Its own
[LIMITATIONS.md](https://github.com/haseeb-heaven/c-plus/blob/main/docs/LIMITATIONS.md)
states:

> Experimental alpha — not production-ready. C+ provides compiler- and
> runtime-assisted checks for supported patterns, but it is **not memory-safe in
> every situation**. Do not represent it as production-grade memory safety.

C+ is a C-compatible language with **compiler- and runtime-assisted safety
checks for supported patterns**: it adds nullability annotations, RAII/`drop()`
cleanup, bounds checks for known-extent arrays, managed allocations and a
static analyser on top of C, and still compiles through Clang/LLVM to native
code. It is not a borrow-checked language: there are no lifetimes, no
generation tags on raw pointers, and C interop is trusted by default.

## What the compiler does check (0.3.3-alpha, DEFAULT mode)

- **Nullability** — assigning or returning an exact null constant
  (`NULL`, `0`, `(T*)0`, `0U`) for a non-nullable pointer is rejected at compile
  time. It is a token-level scan, not flow-sensitive: `nullptr`, brace
  initialisers, macro-produced values and parenthesised `(0)` are documented
  false negatives. Only `.cp`/`.hp` files are analysed.
- **Known-extent array bounds** — constant out-of-range indices are rejected
  at compile time; dynamic indices into fixed-size arrays get a runtime check
  and abort with `C+ error: index N is outside the bounds of 'a'`. Buffers
  reached through C pointers / FFI are reported as `[CPLUS-FFI]` warnings, not
  errors.
- **RAII and managed allocations** — `resource struct`/`class` values with
  `drop()` are destroyed once at scope exit; `managed T *p = cplus_new(...)`
  allocations are released automatically, with double-release diagnosed and a
  runtime double-free guard (`CPLUS_EXIT_DOUBLE_FREE`). Plain `malloc`/`free`
  is ordinary C and carries no automatic cleanup. Exceptions use
  `setjmp`/`longjmp`, so destructors do not run while an exception propagates.
- **Out-parameter escape** — returning the address of a local through an out
  pointer is rejected in DEFAULT mode (with the documented laundering
  exception through an array element).
- **`--strict` mode** — fail-closed checking of the same rules plus unresolved
  cross-TU calls. It exists in the compiler but **no build script in this
  repository uses it**.

## What is not guaranteed

- No general memory safety, borrow checker, typed lifetimes or alias
  exclusivity. Stale pointers that outlive an allocation are not detected in
  DEFAULT mode; a use-after-free through a raw pointer is ordinary C.
- C interop is trusted by default. The safe/unsafe boundary is the C ABI.
- `--legacy-c` disables C+ analysis and is not safe (no showcase build script
  passes it).
- `--no-werror` makes diagnostics non-fatal; the compiler documentation says it
  is not a safety gate. Sanitizers are host-dependent and are stripped from
  release bundles with `--sanitize=none`.
- **WASM builds are lowering-only.** `web/build-wasm.sh` emits C with
  `--no-werror` and links it; C+ AST/ownership analysis and `--strict` do not
  run on that path.
- Six Objective-C shims (3,479 lines) wrap macOS AppKit/WebKit/CoreGraphics APIs
  for `smoo`, `cbrowser`, `cobs`, `macos-computer-use`, `macos-launcher` and the
  `termshot` tool. They compile with Clang outside the C+ analyser, and the
  unverifiable pointer extents at those boundaries are only warnings.

## How this repository builds

Measured over the 75 projects by `scripts/gen_support_matrix.py`:

| Flag | `build.sh` scripts | Effect |
| --- | ---: | --- |
| `--sanitize=none` | 70 | Drops the dynamic sanitizer runtime (UBSan dylib and friends) so binaries run without a matching LLVM library. The compiler's own release-mode bounds/double-free checks remain. |
| `--default` | 36 | Explicit DEFAULT safe mode. |
| `--no-werror` | 51 | Unverified-operation diagnostics become non-fatal for this build. |
| `--strict` | 0 | Not used. |
| `--auto-runtime` | 0 | Not used. |
| `--legacy-c` | 0 | Not used. |

Consequences you should rely on rather than assume away:

- **`--no-werror` in 51 of 75 scripts** means `[CPLUS-FFI]` and similar
  "unverified operation" diagnostics are warnings in those builds. The projects
  are not compiled in `--strict` mode.
- **Sanitizer coverage is absent from release binaries.** `cmemcached` and
  `tic-tac-toe` committed dist binaries still link
  `libclang_rt.ubsan_osx_dynamic.dylib` (see the runtime-dependency table in
  [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md)); release bundles are
  built with `--sanitize=none`.
- **Language composition:** most projects are pure `.cp`/`.hp`; the six `.m`
  shims listed above are Objective-C, not C+. Project READMEs describe those
  macOS-specific bridges where relevant.
- **Compiler version:** everything is built with C+ v0.3.3-alpha. The
  compiler's own repository has since published v0.4.0-alpha with additional
  safety fixes; this showcase has not been migrated to it yet.

## Guidance for contributors

- Do not describe this repository or a project as "memory-safe" without that
  qualification. Say "C+ with compiler- and runtime-assisted safety checks for
  supported patterns" and link this page.
- Do not describe a build as "checked", "strict" or "hardened" while its
  `build.sh` passes `--no-werror`.
- Prefer `drop()`/`resource`/`managed` and fixed-size arrays over raw
  `malloc`/pointers where the project allows it; do not assume the analyser
  will catch stale pointers or C-buffer overruns.
