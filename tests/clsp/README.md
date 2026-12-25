# clsp tests

End-to-end tests for `clsp` — the Language Server Protocol framework in Modern C+.

```sh
python3 -m pytest tests/clsp -q
# or without pytest:
python3 -m unittest discover -s tests/clsp -t tests/clsp -p 'test_*.py'
```

`test_clsp.py` builds `apps/clsp/bin/clsp` through `apps/clsp/build.sh --release` when the
binary is missing (honouring `$CPLUS`), then drives the real binary. Nothing touches the
network; temporary files live in `tempfile.TemporaryDirectory()`.

## What the suite covers (89 tests)

| Group | Cases |
| --- | --- |
| `CliTests` | `--version`, `--help`, `selftest` (106 built-in checks), `check` text/JSON output, exit codes 0/1/2, language detection and `--lang` override, duplicate-key warnings, UTF-16 columns with emoji, missing files, bad options |
| `TransportTests` | `Content-Length` framing, extra/lowercase headers, pipelined requests, byte-by-byte writes, malformed JSON → `-32700` and the server surviving, empty body, missing/invalid/oversized `Content-Length` → fatal exit 2, truncated body, `--log` transcript |
| `LifecycleTests` | request before `initialize` → `-32002`, capability payload, double `initialize` → `-32600`, request after `shutdown` → `-32600`, double `shutdown`, unknown method → `-32601`, invalid params → `-32602` (missing/negative/non-numeric position, unknown document), unknown notifications ignored, batch rejected, non-object messages, wrong `jsonrpc` version, missing method, invalid id kind, string ids, `$/cancelRequest` → `-32800`, `initialize` with null params |
| `JsonDiagnosticsTests` | valid/invalid `didOpen`, diagnostic range/severity/code/source, incremental and full `didChange`, multi-edit and multi-line edits, `didSave`, `didClose` (empty diagnostics + document dropped), duplicate-key warning, 12-case error catalog, UTF-16 ranges and edits after emoji, language sniffing |
| `JsonFeatureTests` | hierarchical `documentSymbol`, hover on key/number/boolean/null/string/whitespace, `definition` and `references` (with/without declaration, across documents), completion in key/value/string positions with prefix filtering, `workspace/symbol` with query and container names |
| `CplusDiagnosticsTests` | clean file, unclosed `{`, mismatched bracket, unexpected closer, unterminated string/char literal, unterminated block comment, `didChange` fixing an error, comments/strings not confusing the bracket pass, extension detection |
| `CplusFeatureTests` | outline for `#define`, `typedef struct`, `class` with constructor/methods/fields, `enum` with enumerators, functions, variables; hover on class/function/keyword; local and cross-document definition; references; keyword + symbol completion with kinds; workspace symbols; `languageId` overriding the file extension |

The unit-level checks (JSON DOM, UTF-16 positions, incremental edits, arena/buffer, transport
framing, analyzer symbol counts, in-process protocol flow) also run through the binary itself:
`apps/clsp/bin/clsp selftest --verbose`.
