# Platform Support Matrix

Derived from the repository itself — do not edit by hand; re-derive the affected
rows after touching a `build.sh`, `build.ps1`, `web/wasm/` or a `dist/` binary
(flags and gates from the scripts, `web/wasm/` listing, `otool -L` on
`dist/<project>-macos-arm64`).

- **Projects:** 78 (71 under `apps/`, 7 under `games/`).
- **macOS arm64:** 77/78 have a committed `dist/<project>-macos-arm64` release build.
- **Linux:** the `Build and test (ubuntu-latest)` CI job installs the C+ 0.4.0-alpha Linux SDK plus OpenSSL, libcurl, zlib and SDL3, builds all 78 projects and runs the test suite. 72 projects build natively; the 4 macOS-only apps (`cbrowser`, `cobs`, `macos-computer-use`, `macos-launcher`) skip cleanly on non-Darwin. Linux binaries are built into `bin/` on the runner but not committed to `dist/`.
- **Windows:** v0.4.0-alpha publishes Windows compiler assets (`cplus-v0.4.0-alpha-windows-*.zip`), but this repository's CI does not run on Windows yet, so no Windows binary is shipped. `build.ps1`: 39 functional (untested), 4 print a build recipe and exit 0 without building, 28 documented unsupported, 4 missing (plus `cmemprof`, whose analyzer builds while its interposer is macOS/Linux only).
- **WASM:** 12 browser builds — `cgimp`, `cpip`, `cplusdb`, `cpython`, `mu`, `tic-tac-toe`, `uq`, `last-drop`, `maze-3d`, `pacman`, `retro-maze-3d`, `snake` (see `web/build-wasm.sh`). These go through the lowering-only pipeline: C+ static analysis and `--strict` do not run on the WASM path.
- **Runtime linkage:** 51/77 committed macOS binaries link only system libraries; 26 link Homebrew libraries (table below).

## Build flags actually used by `build.sh`

| Flag | Scripts | Meaning |
| --- | ---: | --- |
| `--no-werror` | 52 | Warnings are non-fatal for this build (the compiler's `[CPLUS-*]` diagnostics become warnings). |
| `--default` | 37 | Explicit DEFAULT mode (report proven errors; warn on unverified operations). |
| `--strict` | 0 | Fail-closed mode is not used by any build script. |
| `--sanitize=none` | 71 | Drops the dynamic sanitizer runtime so binaries run without a matching LLVM dylib. |

See [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md) for what these flags do and do not guarantee.

## Matrix

| Project | Group | macOS arm64 dist | Linux (source) | Windows (`build.ps1`) | WASM | Non-system macOS runtime deps |
| --- | --- | --- | --- | --- | --- | --- |
| `catatui` | apps | yes | source-portable | functional script (untested) | — | — |
| `caudacity` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | documented unsupported | — | `libSDL3.0.dylib` |
| `cawk` | apps | yes | source-portable | functional script (untested) | — | — |
| `cbash` | apps | yes | source-portable | documented unsupported | — | — |
| `cbison` | apps | yes | source-portable | functional script (untested) | — | — |
| `cblender` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | — | `libSDL3.0.dylib` |
| `cbrowser` | apps | yes | macOS only (build.sh and tests skip on non-Darwin) | documented unsupported | — | — |
| `ccoreutils` | apps | yes | source-portable | functional script (untested) | — | — |
| `ccplus` | apps | yes | source-portable | functional script (untested) | — | — |
| `ccurl` | apps | yes | source; Homebrew paths hard-coded (+system dev libs, zlib) | documented unsupported | — | `libssl.4.dylib`, `libcrypto.4.dylib` |
| `cdbstudio` | apps | yes | source; Homebrew paths hard-coded (+SDL3) | documented unsupported | — | `libSDL3.0.dylib` |
| `cdu` | apps | yes | source-portable | functional script (untested) | — | — |
| `cduck` | apps | yes | source-portable | functional script (untested) | — | — |
| `cedit` | apps | yes | source; needs SDL3, system dev libs | recipe only (exit 0, untested) | — | `libSDL3.0.dylib` |
| `celf` | apps | yes | source-portable | functional script (untested) | — | — |
| `cemacs` | apps | yes | source-portable | documented unsupported | — | — |
| `cfd` | apps | yes | source-portable | functional script (untested) | — | — |
| `cflex` | apps | yes | source-portable | functional script (untested) | — | — |
| `cformat` | apps | yes | source-portable | functional script (untested) | — | — |
| `cgdb` | apps | yes | source-portable | documented unsupported | — | — |
| `cgimp` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | cgimp.wasm | `libSDL3.0.dylib` |
| `cgit` | apps | yes | source-portable | functional script (untested) | — | — |
| `cgrep` | apps | yes | source-portable | functional script (untested) | — | — |
| `chaproxy` | apps | yes | source-portable | documented unsupported | — | — |
| `chtop` | apps | yes | source-portable | documented unsupported | — | — |
| `cinkscape` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | — | `libSDL3.0.dylib` |
| `cjq` | apps | yes | source-portable | functional script (untested) | — | — |
| `ckafka` | apps | yes | source-portable | documented unsupported | — | — |
| `cleveldb` | apps | yes | source-portable | documented unsupported | — | — |
| `clsp` | apps | yes | source-portable | functional script (untested) | — | — |
| `cmc` | apps | yes | source-portable | functional script (untested) | — | — |
| `cmemcached` | apps | yes | source-portable | documented unsupported | — | `libclang_rt.ubsan_osx_dynamic.dylib` |
| `cmemprof` | apps | yes | source-portable | report-only (`build.ps1` builds the analyzer; interposer is POSIX) | — | — |
| `cnginx` | apps | yes | source; Homebrew paths hard-coded (+system dev libs, zlib) | documented unsupported | — | `libssl.4.dylib`, `libcrypto.4.dylib` |
| `cobs` | apps | yes | macOS only (build.sh and tests skip on non-Darwin) | documented unsupported | — | `libSDL3.0.dylib` |
| `cpg` | apps | yes | source-portable | documented unsupported | — | — |
| `cpip` | apps | yes | source-portable | functional script (untested) | cpip.wasm | — |
| `cplus-anything` | apps | yes | source-portable | documented unsupported | — | — |
| `cplusdb` | apps | yes | source-portable | functional script (untested) | cplusdb.wasm | — |
| `cpostman` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | documented unsupported | — | `libSDL3.0.dylib`, `libcurl.4.dylib` |
| `cprometheus` | apps | yes | source-portable | functional script (untested) | — | — |
| `cpython` | apps | yes | source-portable | functional script (untested) | cpython.wasm | — |
| `credis` | apps | yes | source-portable | functional script (untested) | — | — |
| `crsync` | apps | yes | source-portable | functional script (untested) | — | — |
| `csh` | apps | yes | source-portable | documented unsupported | — | — |
| `cshell-parser` | apps | yes | source-portable | functional script (untested) | — | — |
| `csql-parser` | apps | yes | source-portable | functional script (untested) | — | — |
| `csqlite` | apps | yes | source-portable | functional script (untested) | — | — |
| `cssh` | apps | yes | source; Homebrew paths hard-coded (+system dev libs) | documented unsupported | — | `libcrypto.4.dylib` |
| `cstudio` | apps | yes | source; Homebrew paths hard-coded (+SDL3) | documented unsupported | — | `libSDL3.0.dylib` |
| `ctmux` | apps | yes | source-portable | documented unsupported | — | — |
| `ctools` | apps | yes | source-portable | functional script (untested) | — | — |
| `ctreesitter` | apps | yes | source-portable | functional script (untested) | — | — |
| `cvi` | apps | yes | source-portable | documented unsupported | — | — |
| `cwasm` | apps | yes | source-portable | functional script (untested) | — | — |
| `cwget` | apps | yes | source; needs system dev libs | functional script (untested) | — | — |
| `cwireshark` | apps | yes | source-portable | documented unsupported | — | — |
| `cwriter` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | documented unsupported | — | `libSDL3.0.dylib` |
| `fleam-ide` | apps | yes | source; Homebrew paths hard-coded (+SDL3) | functional script (untested) | — | `libSDL3.0.dylib` |
| `macos-computer-use` | apps | yes | macOS only (build.sh and tests skip on non-Darwin) | documented unsupported | — | — |
| `macos-launcher` | apps | yes | macOS only (build.sh and tests skip on non-Darwin) | recipe only (exit 0, untested) | — | `libSDL3.0.dylib` |
| `mu` | apps | yes | source-portable | functional script (untested) | mu.wasm | — |
| `rivet-actors` | apps | yes | source-portable | documented unsupported | — | — |
| `sewing-pattern` | apps | yes | source; Homebrew paths hard-coded (+SDL3) | recipe only (exit 0, untested) | — | `libSDL3.0.dylib` |
| `cody` | apps | yes | source; Homebrew paths hard-coded (+SDL3) | documented unsupported | — | `libSDL3.0.dylib` |
| `code-editor` | apps | yes | source; Homebrew paths hard-coded (+GTK4, GtkSourceView 5) | documented unsupported | code-editor.wasm | `libgtk-4`, `libgtksourceview-5` |
| `stillroom-backend` | apps | yes | source-portable | documented unsupported | — | — |
| `theos-reader` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | recipe only (exit 0, untested) | — | `libSDL3.0.dylib` |
| `tic-tac-toe` | apps | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | tic-tac-toe.wasm | `libSDL3.0.dylib`, `libclang_rt.ubsan_osx_dynamic.dylib` |
| `uq` | apps | yes | source-portable | functional script (untested) | uq.wasm | — |
| `doom-cplus` | games | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | — | `libSDL3.0.dylib` |
| `formula-cplus` | games | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | — | `libSDL3.0.dylib` |
| `last-drop` | games | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | functional script (untested) | last-drop.wasm | `libSDL3.0.dylib` |
| `maze-3d` | games | no | source; Homebrew paths hard-coded (+SDL3, system dev libs) | missing | maze-3d.wasm | — |
| `pacman` | games | yes | source; Homebrew paths hard-coded (+SDL3, system dev libs) | missing | pacman.wasm | `libSDL3.0.dylib` |
| `retro-maze-3d` | games | no | source; Homebrew paths hard-coded (+SDL3, system dev libs) | missing | retro-maze-3d.wasm | — |
| `snake` | games | no | source; Homebrew paths hard-coded (+SDL3, system dev libs) | missing | snake.wasm | — |

## Homebrew libraries linked by committed macOS binaries

| Library | Binaries |
| --- | ---: |
| `/opt/homebrew/opt/sdl3/lib/libSDL3.0.dylib` | 20 |
| `/opt/homebrew/opt/openssl@4/lib/libcrypto.4.dylib` | 3 |
| `/opt/homebrew/opt/openssl@4/lib/libssl.4.dylib` | 2 |
| `@rpath/libclang_rt.ubsan_osx_dynamic.dylib` | 2 |
| `/opt/homebrew/opt/curl/lib/libcurl.4.dylib` | 1 |

Install the libraries the windowed apps need with `brew install sdl3`; the OpenSSL/libcurl and
UBSan runtime lines are specific to the projects listed above (see the matrix).

