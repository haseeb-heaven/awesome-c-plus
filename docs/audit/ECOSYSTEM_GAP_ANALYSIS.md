# C+ Ecosystem Gap Analysis (Phase 1, workstream A3)

- **Snapshot:** showcase `haseeb-heaven/awesome-c-plus` at `331799e` and compiler/SDK repository `haseeb-heaven/c-plus` at `9c15a75` (docs refreshed for `v0.4.0-alpha`); installed toolchain `c+ 0.3.3-alpha`.
- **Method:** first audited what already exists in both repositories (compiler 0.3.3-alpha CLI help, 0.4.0-alpha docs/changelog, `docs/`, `editors/`, `stdlib/`, showcase `apps/`), with search commands recorded below, and only then listed capabilities that are genuinely absent. Nothing in this file proposes replacing an existing capability.
- **Scope:** developer-ecosystem capabilities (packaging, build, tooling, interop, IDE support). No source edited.

## 1. Existing capabilities inventory (do not re-propose)

| Capability | What already exists | Evidence |
| --- | --- | --- |
| Compiler driver | `c+ build / run / check`, `--release`, `--debug`, `--strict`, `--default`, `--legacy-c`, `--sanitize=`, `--auto-runtime`, `--emit-c`, `--diagnostics-format=json`, `-c/-S/-E`, `--version` | installed `c+ --help`; `compiler/Main.cpp` |
| Built-in test / bench / demos commands | `c+ test [pattern]`, `c+ bench [pattern]`, `c+ demos` | `c+ --help` (0.3.3-alpha) |
| Static verification | `--strict` fail-closed analysis, AST safety/ownership suite, `c+ verify` + ESBMC/Frama-C adapters (0.4.0), `safety-gates.yml`, fuzz campaigns | `c-plus/docs/SAFETY_QUALIFICATION.md`, `CHANGELOG.md` v0.4.0 |
| Build-system integration | CMake package config (`find_package(cplus CONFIG)`), `pkg-config cplus`, CMake consumer example, SDK layout docs | `c-plus/cmake/cplus-config.cmake.in`, `cplus.pc.in`, `docs/INTEGRATING.md`, `SDK_README.md` (0.4.0) |
| Native packaging | `.deb`, `.pkg.tar.zst` + PKGBUILD, Windows `.zip`, macOS tarball; `scripts/bootstrap-toolchain.sh` in showcase | `c-plus/packaging/`, `SDK_README.md`; showcase `scripts/bootstrap-toolchain.sh` |
| Compiler benchmarks | Compiler + language benchmarks in `benchmarks/`; showcase has `benchmarks/*` + `blood-benchmarks` (42 workloads) | `c-plus/benchmarks/`; showcase `benchmarks/blood-benchmarks/README.md` |
| Formatter | Showcase `apps/cformat` — token-based C+ formatter with K&R/Allman, `--check`, `--diff`, in-place | `apps/cformat/README.md`; no `c+ fmt` in compiler CLI |
| Syntax highlighting / editor grammars | TextMate/VS Code, Sublime, Zed, Neovim, Tree-sitter grammars | `c-plus/editors/README.md` |
| LSP framework (not a C+ server) | Showcase `apps/clsp` (JSON-RPC/LSP framework), `apps/cstudio`, `apps/fleam-ide` implement LSP client/server pieces | `apps/clsp/README.md`, `apps/cstudio/README.md`, `apps/fleam-ide/README.md` |
| Debugging | `c+ --debug` emits debug info; external `lldb`/`gdb`; showcase `apps/cgdb` terminal LLDB frontend | `c+ --help`; `apps/cgdb/README.md` |
| C interop / FFI | Direct inclusion of C headers and linking C libraries; `stdlib/*.hp` RAII wrappers; written contract | `c-plus/FFI.md`; `-I`/`-l` in every build script |
| C++ syntax layer | Classes, constructors, `this->`, CTL containers with C ABI untouched; C++ ABI intentionally unconstrained | `c-plus/README.md:60-62` |
| Plugin-style loading primitive | `dlopen`/`dlsym` probed and working as an ordinary C ABI call; no first-party plugin API | `docs/ROADMAP.md:73`; no "plugin" mention in compiler docs (`rg -il plugin` over docs returned none) |
| Shared-library output primitive | `-shared` is accepted as a passthrough backend flag (`compiler/Main.cpp:573`, `Driver.cpp:2267`) | source grep; **no** C+ shared-library guide/example exists |
| IDEs | Showcase `apps/fleam-ide` (SDL3 IDE), `apps/cstudio` (SDL3 studio), `apps/cvi`/`cemacs`/`cedit`/`cwriter` | `apps/fleam-ide/README.md`, `apps/cstudio/README.md` |
| Web/WASM | `--target=wasm32-wasi` (0.4.0), playground API; showcase `web/build-wasm.sh` 13 targets | `c-plus/docs/CAPABILITIES.md`, `docs/WEBASSEMBLY.md`, `web/` |

## 2. Searches used to confirm absence

```sh
# compiler repo (9c15a75)
cd /tmp/cplus-src
rg -il 'language server|\blsp\b' --glob '!third_party/**' .        # only editors/*.md explaining there is none
rg -il 'plugin' README.md docs/*.md FFI.md SDK_README.md           # none
rg -in '\bprofil(e|er|ing)\b' README.md docs/*.md FFI.md SDK_README.md  # only "thread profile" in a WASM limitation
rg -in 'package manager|lockfile|lock file' README.md docs/*.md FFI.md SDK_README.md  # none
rg -in 'shared librar' docs/*.md README.md FFI.md                  # only cargo/llvm .so mentions, no guide
sed -n '1,60p' editors/README.md                                   # "There is no language server for C+ yet."
# 0.3.3 CLI
c+ --help                                                          # build, run, check, test, bench, demos, --version, --help
```

Also checked the showcase `apps/` names and READMEs: no C+ package-manifest tool, profiler, official LSP server, or debugger exists in this repository.

## 3. Genuinely missing candidates

Ordered by leverage. Each candidate was checked against §1 and §2 and does not exist today.

### A3-ECO-01 — Official C+ language server (LSP) and editor integration
- **Severity:** HIGH
- **Affected files:** missing from both repos; closest existing pieces are `c-plus/editors/*` (syntax only, explicitly says no LSP) and showcase `apps/clsp` (framework)
- **Reproduction:**
  ```sh
  grep -n 'There is no language server for C+' /tmp/cplus-src/editors/README.md
  ~/.capy/work/cplus-sdk/bin/c+ --help | grep -i lsp || echo "no lsp command"
  ```
- **Evidence:** `editors/README.md`: "There is no language server for C+ yet… editors show syntax highlighting and editing rules only: no errors while you type, hover text, completion, go to definition or LSP outline." The compiler already emits machine-readable diagnostics (`--diagnostics-format=json`) which an LSP can consume, so the missing piece is the server/adapter layer (and publishing a VS Code extension built from the existing TextMate grammar).
- **Recommended fix:** Build `cplus-lsp` (or a thin Node/Python wrapper) that runs `c+ check --diagnostics-format=json` on change, plus workspace symbols/go-to-definition for the class/function table and the existing compiler diagnostics; ship a VS Code extension; optionally base it on showcase `apps/clsp`.
- **Acceptance criteria:** an editor shows live diagnostics, hover and go-to-definition on a `.cp` file using the server; server has tests and a README, and `editors/README.md` no longer says "no language server".
- **Workstream:** ecosystem

---

### A3-ECO-02 — Package manager, dependency manifest, resolution and lockfile for C+ projects
- **Severity:** HIGH
- **Affected files:** absent in both repos; `c+ --help` has no `pkg`/`install`/`add`; `apps/cpip` is a Python wheel installer and does not solve this
- **Reproduction:**
  ```sh
  ~/.capy/work/cplus-sdk/bin/c+ --help | grep -iE 'pkg|install|depend|lock|new|init' || echo "no package commands"
  rg -in 'package manager|lockfile' /tmp/cplus-src/README.md /tmp/cplus-src/docs/*.md   # no hits (except SDK package format)
  ```
- **Evidence:** the SDK ships a CMake/pkg-config integration and distro packages, but there is no project manifest (`cplus.json`/`cplus.toml`), dependency resolver, registry, lockfile, or `c+ add`/`c+ install`. Build scripts fetch nothing and dependencies are hand-managed (`-I`, `-l`), which is why the repo has to document per-project `brew`/`apt` dependencies.
- **Recommended fix:** Start with a local manifest + lockfile (name, version, source git/path, include/lib flags, checksum) and an offline `c+ build` that records it; a registry can follow. Keep it optional and compatible with existing plain `c+ build`.
- **Acceptance criteria:** a sample project declares a dependency in a manifest, a lockfile pins it, and `c+ fetch`/`c+ build` produces a reproducible build without network at build time; lockfile checked in.
- **Workstream:** ecosystem

---

### A3-ECO-03 — CPU and memory profiler integration
- **Severity:** MEDIUM
- **Affected files:** absent in both repos
- **Reproduction:**
  ```sh
  rg -in '\bprofil(e|er|ing)\b' /tmp/cplus-src/README.md /tmp/cplus-src/docs/*.md   # only a WASM "thread profile" phrase
  grep -rn 'profil' /Users/haseeb-mir/.capy/worktrees/.../apps/*/README.md | head
  ```
- **Evidence:** no sampling profiler, no allocation tracker or heap profiler, no `c+ prof` command or `--profile` flag in either repository; the docs only mention `--log` (compiler logging) and host tools (`perf`, Instruments) are not integrated.
- **Recommended fix:** Add a lightweight sampling/profiling flag to the driver or a separate tool that consumes `-g` debug info and emits flame-ready output; add a memory profiler harness around the managed allocator (`cplus_new`, `cplus_alloc`) with JSON output. Even a documented, tested workflow with `samply`/`Instruments` + symbols would close part of the gap.
- **Acceptance criteria:** one command produces a profile annotated with C+ function names for a sample program; documented in `docs/`.
- **Workstream:** ecosystem

---

### A3-ECO-04 — Formatter integrated into the toolchain (`c+ fmt`)
- **Severity:** MEDIUM
- **Affected files:** showcase `apps/cformat/` exists; compiler CLI has no formatter
- **Reproduction:** `c+ --help | grep -i fmt || echo "no fmt command"; ls apps/cformat/README.md`
- **Evidence:** `apps/cformat` implements formatting, but a user installing only the C+ SDK cannot format code; every editor/project must find the showcase binary separately. There is no `c+ fmt --check` or `c+ fmt -i` documented in the compiler.
- **Recommended fix:** Adopt `cformat` as `c+ fmt` (or a sibling tool shipped in the SDK) with stable CLI flags and tests; keep `apps/cformat` as the showcase app or reference implementation.
- **Acceptance criteria:** `c+ fmt --check` works on a sample file from a fresh SDK install; CI/editors can call it uniformly.
- **Workstream:** ecosystem

---

### A3-ECO-05 — Shared-library (.dylib/.so) authoring guide and tooling
- **Severity:** MEDIUM
- **Affected files:** `-shared` passthrough only (`c-plus/compiler/Main.cpp:573`, `Driver.cpp:2267`); no docs or examples
- **Reproduction:**
  ```sh
  rg -n -- '-shared' /tmp/cplus-src/compiler/Main.cpp /tmp/cplus-src/compiler/Driver/Driver.cpp
  rg -in 'shared librar' /tmp/cplus-src/README.md /tmp/cplus-src/docs/*.md /tmp/cplus-src/FFI.md  # no guide
  ```
- **Evidence:** no documented way to build a C+-authored shared library that exports a stable C ABI, no versioning/soname guidance, no example; the compiler only passes the flag to clang. The FFI doc covers consuming C libraries, not producing linkable ones.
- **Recommended fix:** Document and test `c+ build lib.cp -shared -o libfoo.dylib` (with visibility annotations, C ABI boundary, ABI stability/ownership rules at the boundary, and cross-language linking examples); add a CI test that builds a shared library and calls it from a C consumer.
- **Acceptance criteria:** a documented example builds a shared library on macOS and Linux and is loaded by a plain-C consumer; limitations (runtime checks, metadata out-of-band) stated.
- **Workstream:** ecosystem

---

### A3-ECO-06 — Official plugin/module loading contract
- **Severity:** LOW
- **Affected files:** absent; `dlopen` works as raw C (probed in `docs/ROADMAP.md:73`), no docs in compiler repo
- **Reproduction:** `rg -il plugin /tmp/cplus-src/README.md /tmp/cplus-src/docs/*.md` → none
- **Evidence:** plugins would be written in C today; there is no C+ ABI/versioning contract, no loader helper, no example in the SDK.
- **Recommended fix:** Publish a minimal plugin ABI (C-ABI entries, version handshake, RAII ownership rules, unload safety including destructor timing) and a sample plugin in the SDK.
- **Acceptance criteria:** a documented example builds and loads a C+ plugin, with unload lifecycle tested.
- **Workstream:** ecosystem

---

### A3-ECO-07 — Project scaffolding / templates (`c+ init` / `c+ new`)
- **Severity:** LOW
- **Affected files:** absent from `c+ --help`
- **Reproduction:** `c+ --help | grep -iE 'init|new' || echo none`
- **Evidence:** Starting a new C+ project requires copying the showcase build script/layout or the compiler's CMake consumer example. No template or `c+ new`.
- **Recommended fix:** Add `c+ init [name]` (binary/CLI/library templates) with build, test, and a README.
- **Acceptance criteria:** `c+ init demo && c+ build demo` works from a fresh SDK install.
- **Workstream:** ecosystem

---

### A3-ECO-08 — Documentation generator / API reference tooling
- **Severity:** LOW
- **Affected files:** absent in both repos
- **Reproduction:** `c+ --help | grep -i doc || echo none; ls /tmp/cplus-src/docs/api`
- **Evidence:** hand-written docs and API markdown; no doc-comment extraction, no generated API site from source (the compiler has `docs/API.md` maintained manually). Low priority but a genuine gap.
- **Recommended fix:** Optional doc-comment syntax + generator that emits HTML/Markdown from `.hp`/`.cp` declarations; at minimum a `c+ doc` stub with the declaration index.
- **Acceptance criteria:** sample header produces an API page with declarations and doc comments.
- **Workstream:** ecosystem

## 4. Explicitly *not* gaps (verified already present)

- C interop/FFI (`FFI.md`, direct C linking), C++ syntax/containers (README), WASM (0.4.0 `wasm32-wasi` and showcase web), test/benchmark commands (`c+ test`, `c+ bench`, showcase `scripts/*-all.sh`), CMake/pkg-config integration, deb/Arch/Windows packaging, compiler-level fuzzing and ESBMC/Frama-C verification, syntax highlighting for five editors, formatter project (`cformat`), IDE projects (`fleam-ide`, `cstudio`), debugger client (`cgdb`), LSP framework (`clsp`). Proposals above are only the parts that remain missing after those.

## 5. Suggested sequencing (for the implementation roadmap)

1. `A3-ECO-01` LSP server (compiler already emits JSON diagnostics; big daily-developer impact).
2. `A3-ECO-02` manifest + lockfile (unblocks reproducible dependency management, ties into the SBOM work in `A3-SEC-02`).
3. `A3-ECO-04` promote `cformat` to `c+ fmt` (low implementation risk).
4. `A3-ECO-05` shared-library guide + test.
5. `A3-ECO-03` profiler integration, `A3-ECO-06` plugin contract, `A3-ECO-07` scaffolding, `A3-ECO-08` docs.
