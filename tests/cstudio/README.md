# cstudio tests

End-to-end tests for the cstudio IDE. They build the binary with
`apps/cstudio/build.sh` (unless `CSTUDIO_SKIP_BUILD=1`), then exercise every
headless surface plus the SDL3 window launcher.

```sh
# from the repository root
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
python3 -m unittest discover -s tests/cstudio -t tests/cstudio -p 'test_*.py'
```

What is covered (40 tests):

| Group | Tests |
| --- | --- |
| `CliBasicsTest` | `--version`, `--help`, `--selftest` (13/13), release binary, negative paths (missing files, bad modes) |
| `OutlineHighlightTest` | symbol outline (text + JSON), lexer token kinds and highlights |
| `DiagnosticsTest` | compiler diagnostics parsing (text + JSON), clean-file negative case, `--build` success/failure on real C+ projects |
| `ProjectTest` | config resolution, project search (hit + miss), `--test` pass/fail, themes |
| `EditTest` | headless buffer edits (`--replace`, `--all-replace`, `--save`) with disk verification |
| `LspServerTest` | drives `cstudio --lsp` over stdio: initialize, document symbols, hover, same-file and cross-file definition, publishDiagnostics, didChange, unknown-method error, null hover |
| `LspClientProbeTest` | the JSON-RPC client driving the built-in server and an explicit `--server` command |
| `PtyTest` | pty terminal capture (`--term-probe`), exit codes, missing command negative case |
| `DebuggerTest` | builds a line-accurate debug binary and hits an LLDB breakpoint, reads locals and the backtrace (macOS + clang) |
| `GuiLaunchTest` | launches the SDL3 window on the sample project and checks the real window title |

The debugger tests are skipped automatically when `/usr/bin/lldb` or `clang`
is not present. `GuiLaunchTest` runs on macOS only.
