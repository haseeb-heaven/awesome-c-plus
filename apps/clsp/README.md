# clsp — Language Server Protocol framework in Modern C+

`clsp` is a self-contained Language Server Protocol (LSP 3.17) framework written in Modern C+
with **zero dependencies**: a `Content-Length` stdio transport, a JSON-RPC 2.0 dispatcher, a
document store with UTF-16 position mapping and incremental edits, an analysis cache, and a
complete LSP server (lifecycle, diagnostics, completion, hover, definition, references,
document/workspace symbols). It ships with two working sample language servers inside the same
binary — **JSON** and **C+ source** — selected per document from the `languageId`, the file
extension, or a content sniff.

![clsp terminal session: selftest, check diagnostics and a real stdio LSP round-trip](../../docs/screenshots/clsp/session.png)

## Why C+

C+ gives this project C-level startup and footprint (a 218 KB release binary, ~6 ms start-up)
with `class`/`drop()` RAII for the arena, buffer and document types, so every message and
every document is freed deterministically on each code path. The JSON-RPC payload layer is a
strict RFC 8259 parser/serializer written for the protocol (no external library), and the
sample C+ analyzer lives in the same codebase as the framework that hosts it.

## What is in the box

| Layer | File | Responsibility |
| --- | --- | --- |
| Runtime | `src/clsp_base.hp` | Chunked arena bump allocator (`Arena`), growable byte buffer (`Buf`) |
| JSON | `src/clsp_json.hp` | Strict RFC 8259 DOM parser (with `\uXXXX` + surrogate pairs), compact serializer, builders and typed accessors |
| Documents | `src/clsp_text.hp` | Document store, line index, UTF-16 ↔ byte-offset mapping, incremental edits, language detection, open-document workspace |
| JSON analyzer | `src/clsp_analysis.hp` | JSON syntax diagnostics, duplicate-key warnings, key references, node paths, symbol outline, completion context machine |
| C+ analyzer | `src/clsp_cplus.hp` | C+ lexer, bracket/literal/comment diagnostics, declaration outline (classes, structs, enums, methods, fields, functions, variables, `#define`), identifier helpers, keyword table |
| Server framework | `src/clsp_server.hp` | Stdio transport, JSON-RPC 2.0 dispatcher + method registry, lifecycle state machine, analysis cache, all LSP handlers |
| CLI | `src/clsp.cp` | `serve`, `check`, `selftest`, `--help`, `--version`, flags |

The framework is reusable for a new language: add an analyzer that fills a `DiagList` and a
`SymList` (plus language-specific feature hooks), register the language in `da_run()` in
`clsp_server.hp`, and route the feature handlers for that language — the transport,
dispatcher, lifecycle, document sync, cache and every LSP response shape are already in place.

## Build and run

```sh
bash apps/clsp/build.sh              # macOS / Linux -> bin/clsp, dist/clsp-macos-arm64
apps/clsp/bin/clsp --version         # clsp 1.0.0 (LSP 3.17)
apps/clsp/bin/clsp --help
apps/clsp/bin/clsp selftest          # 106 built-in unit + protocol checks
```

`build.sh` honours `$CPLUS` and the mode argument (`--release` default, `--debug`). The release
binary is committed at `apps/clsp/dist/clsp-macos-arm64`.

Windows: `build.ps1` builds `bin\clsp.exe` with the C+ Windows SDK; it has not been exercised
on Windows on this machine (the framework sources are plain stdio/stdlib; the in-process
`selftest` uses POSIX `open_memstream`, which is not used by the server path).

## CLI

```text
clsp [serve] [options]         Run the LSP server on stdin/stdout (Content-Length framing)
clsp check [options] FILE...   Validate JSON / C+ files and print diagnostics
clsp selftest [--verbose]      Run the built-in unit and protocol self-test
clsp --help | --version

Server options:  --lang auto|json|cplus   --log FILE   --trace   --max-message BYTES
Check options:   --lang auto|json|cplus   --json
```

- `serve` is the default when no command is given; `--stdio` is accepted and ignored.
- `--lang` forces one analyzer; otherwise the language comes from the LSP `languageId`, then
  the extension (`.json` → JSON; `.cp .hp .h .c .hpp .cc .cxx` → C+), then a content sniff.
- `--log FILE` writes the full JSON-RPC transcript (`>>>` received, `<<<` sent, `#` events) —
  helpful to debug a client handshake.
- `check` exits `0` when no error-severity diagnostic was found (warnings are allowed), `1` when
  there are errors, `2` on usage or I/O errors. `--json` prints one array of
  `{file, language, ok, symbols, diagnostics[]}` with 0-based LSP positions.

```sh
$ apps/clsp/bin/clsp check apps/clsp/examples/broken.cp
apps/clsp/examples/broken.cp:13:29: error[cplus-lex]: unterminated string literal
$ apps/clsp/bin/clsp check apps/clsp/examples/broken.json
apps/clsp/examples/broken.json:5:3: error[json-syntax]: trailing comma in array
$ apps/clsp/bin/clsp check --json apps/clsp/examples/valid.json
[{"file":...,"language":"json","ok":true,"symbols":11,"diagnostics":[]}]
```

## Using it as an LSP server

Point any LSP client at `apps/clsp/bin/clsp` (or the release binary) over stdio. A runnable
minimal client is in [`examples/lsp_client.py`](examples/lsp_client.py); it opens a broken JSON
document, receives the diagnostic, fixes the document with an incremental `didChange`, hovers a
key and asks for completion:

```sh
python3 apps/clsp/examples/lsp_client.py
```

### Capabilities returned by `initialize`

```json
{
  "positionEncoding": "utf-16",
  "textDocumentSync": { "openClose": true, "change": 2, "save": { "includeText": false } },
  "completionProvider": { "triggerCharacters": [":", "\"", ".", ">"], "resolveProvider": false },
  "hoverProvider": true,
  "definitionProvider": true,
  "referencesProvider": true,
  "documentSymbolProvider": true,
  "workspaceSymbolProvider": true
}
```

Lifecycle follows the specification: requests before `initialize` return `-32002`, a second
`initialize` returns `-32600`, `shutdown` returns `null`, requests after `shutdown` return
`-32600`, `exit` after `shutdown` exits `0` and `exit` without `shutdown` exits `1`.

### Feature and compatibility matrix

✅ implemented and covered by tests · ◐ implemented with a documented limit · — not provided

| LSP method / capability | JSON sample server | C+ sample server | Tests |
| --- | --- | --- | --- |
| `initialize` / `initialized` / `shutdown` / `exit` | ✅ | ✅ | selftest + `LifecycleTests`, `TransportTests` |
| `textDocument/didOpen`, `didSave`, `didClose` | ✅ | ✅ | `JsonDiagnosticsTests`, `CplusDiagnosticsTests` |
| `textDocument/didChange` full text | ✅ | ✅ | `JsonDiagnosticsTests`, `CplusDiagnosticsTests` |
| `textDocument/didChange` incremental `range` (UTF-16) | ✅ | ✅ | selftest + `JsonDiagnosticsTests` (emoji, multi-line, multi-edit) |
| `textDocument/publishDiagnostics` (push) | ✅ syntax errors + duplicate-key warnings | ✅ structural errors (brackets, unterminated string/char/block comment) | selftest + both diagnostics suites |
| `textDocument/documentSymbol` (hierarchical `DocumentSymbol`) | ✅ every object key (kind by value type, `range` = value, `selectionRange` = key) | ✅ classes/structs/enums + members, functions, top-level variables, `#define` | selftest + both feature suites |
| `textDocument/completion` | ✅ context-aware: object keys from all open documents, `""` key, value literals and snippets; prefix-filtered | ✅ document symbols + C+ keywords, prefix-filtered, completion kinds, `resolveProvider: false` | selftest + both feature suites |
| `textDocument/hover` | ✅ key (type + JSON path) and value (type + path) | ◐ symbol declarations (kind, detail, line, owning file) across open documents; undeclared identifiers show an identifier hover | selftest + both feature suites |
| `textDocument/definition` | ✅ object key → first occurrence in the open document set | ◐ identifier → declaration symbol (current document, then other open documents) | both feature suites |
| `textDocument/references` | ✅ all key occurrences across open documents; honours `includeDeclaration` | ◐ all identifier occurrences across open documents; honours `includeDeclaration` | both feature suites |
| `workspace/symbol` | ✅ key names, substring query (case-insensitive), `containerName` = file name | ✅ all declarations, substring query | both feature suites |
| `$/cancelRequest` | ◐ acknowledged with `-32800` only when the cancel arrives before the request is dispatched (single-threaded synchronous dispatch; no mid-analysis cancellation) | ◐ same | selftest + `LifecycleTests` |
| `$/setTrace`, `workspace/didChangeConfiguration`, `workspace/didChangeWatchedFiles` | ✅ accepted and ignored | ✅ | `LifecycleTests` |
| JSON-RPC 2.0 request/notification/error handling | ✅ `-32700/-32600/-32601/-32602/-32603/-32002/-32800`, ids of string/number/null kind preserved | ✅ | `TransportTests`, `LifecycleTests` |
| `Content-Length` transport | ✅ case-insensitive header, extra headers (`Content-Type: application/vscode-jsonrpc`), pipelined frames, byte-by-byte reads; fatal on missing/invalid/oversized/truncated frames (`--max-message`, default 64 MiB) | ✅ | `TransportTests` + selftest |

### Honest gaps

- **Single-threaded, synchronous dispatch.** A long analysis blocks the session; `$/cancelRequest`
  cannot interrupt work already in flight.
- **Workspace = open documents.** Documents enter through `didOpen`; the server never reads files
  from disk, indexes a folder, or watches the filesystem. `workspaceFolders`/`rootUri` in
  `initialize` are accepted and ignored.
- **UTF-16 only.** `positionEncoding` is fixed to `utf-16`; clients requesting another encoding
  are still served UTF-16 positions.
- **No extra LSP features:** no pull diagnostics (`textDocument/diagnostic`), semantic tokens,
  rename, code actions, formatting, folding ranges, inlay hints, signature help,
  `completionItem/resolve`, or `workspace/didChangeWorkspaceFolders`.
- **Batch requests** are rejected with `-32600` (LSP does not use JSON-RPC batching).
- **C+ analyzer is structural, not the C+ compiler.** It catches unbalanced brackets, mismatched
  closers, unterminated strings/characters/block comments and reports declarations; it does not
  type-check, evaluate `#if` conditionals, or parse template arguments. Locals inside function
  bodies are matched by `references` but are not symbols, so hover/definition resolve
  file-scope and class-member declarations; plain `typedef` aliases are reported with `kind`
  Class and detail `typedef`.
- **JSON analyzer is not a schema validator.** Diagnostics are syntax + duplicate keys; symbol
  and key indexes are capped (5,000 symbols, 500 diagnostics, 1,000 workspace symbols per
  response). `definition` for a JSON key points at the first occurrence in the open document set.
- **`textDocument/didChange` uses `rangeLength` never** (deprecated by LSP; ignored).
- **Memory scales with document size**: the analyzer keeps key references and node paths for
  hover/definition (84 MiB peak RSS for a 2.10 MB JSON document).
- `workspace/symbol` returns `SymbolInformation` (LSP 3.17 marks it deprecated in favour of
  `WorkspaceSymbol`, but it remains the most widely accepted shape).

## Tests

```sh
python3 -m pytest tests/clsp -q     # 89 end-to-end tests
apps/clsp/bin/clsp selftest         # 106 built-in checks (runtime, JSON, UTF-16, analyzers, transport, protocol)
```

See [`tests/clsp/README.md`](../../tests/clsp/README.md) for what each group covers. The suite
drives the real binary over stdio: protocol harness (LSP messages in/out), initialize
handshake, diagnostics flow, every feature method, `check`, and the negative/framing cases.

## Benchmark

Measured on an Apple M2 MacBook Pro (macOS arm64) with the release build — full method and
notes in [`benchmarks/clsp/results.md`](../../benchmarks/clsp/results.md):

| Workload | Result |
| --- | ---: |
| Hover round-trip over one stdio session (3,000 requests, 61 KiB JSON) | **6,318 req/s** (158 µs mean) |
| `didChange` → `publishDiagnostics` on 61.1 KiB JSON | p50 **7.51 ms** |
| `check` on 2.10 MB JSON (CPU time) | **126.9 ms** = 16.5 MB/s, 84.3 MiB peak RSS |
| CPython `json.loads`, same file | 91.0 ms → clsp check is **1.39x slower** (also reports diagnostics + outline) |
| `check` on 174 KiB C+ (4,973 lines) | **11.2 ms** = 443k lines/s |
| Start-up / binary size | 6.2 ms / 218,040 bytes |

## Examples

- [`examples/valid.json`](examples/valid.json), [`examples/broken.json`](examples/broken.json)
- [`examples/valid.cp`](examples/valid.cp), [`examples/broken.cp`](examples/broken.cp)
- [`examples/lsp_client.py`](examples/lsp_client.py) — plain-Python stdio client demo

## Screenshots

![clsp session](../../docs/screenshots/clsp/session.png) — the real transcript captured for the
image above: `--version`, `selftest`, `check` on the broken JSON/C+ examples, and a real LSP
session (initialize → didOpen diagnostics → incremental fix → hover → completion → shutdown).
