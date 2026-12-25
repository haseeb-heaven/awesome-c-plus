# uq — a zero-dependency multi-format parser, converter and query tool in C+

`uq` parses **JSON**, **YAML** (block subset), **TOML** and **XML** into one
internal node tree and can write that tree back out in any of the four formats,
or answer a dotted-path query against it (`uq get a.b[0]`). One self-contained
C+ binary, no libraries, no network.

![uq session](../../docs/screenshots/uq/session.png)

## Why C+

The core is a recursive-descent parser feeding an arena-allocated node tree and
four serializers — a lot of small state machines over bytes where C's control
over layout pays off (parsing a 13 MB JSON document in about a second on this laptop).
C+ adds checked indexing/memory safety in the default safe mode while keeping
the single-file, zero-dependency footprint.

## Modern C+

`uq` is Modern C+ only: the source compiles in the compiler's default mode
(no `--legacy-c`) and owns the parse tree through the C+ stdlib.

- **`Doc`** — a document arena class over `stdlib/arena.hp`'s `stdlib_datastack`
  (512 MB VM reservation, committed on demand): every node, member key, string
  value and child array of the parse tree is bump-allocated from it and freed
  with one `drop()` when the CLI exits.
- **`Buf`** — growable byte buffer whose storage is the arena allocator
  (`stdlib_datastack_realloc`), used by all four writers and by the
  JSON/YAML/TOML/XML string unescaping; C+ RAII drops each local `Buf`
  automatically on every return path, including parse errors.
- **`YDoc`** — the YAML line table is a `vector<YLine, arena>`
  (`stdlib/ctl/vector.hp`) with `add()` / `at()` accessors instead of a
  hand-grown `realloc` array.
- `Buf.take()`-style ownership transfer is gone: decoded strings are copied into
  the arena with `doc_dup()`.
- No `malloc`, `calloc`, `realloc` or `free` calls remain in `src/uq.cp`.

## Formats and subsets

| Format | Parsed | Written |
| --- | --- | --- |
| JSON | full RFC 8259 value grammar: objects, arrays, strings with `\uXXXX` + surrogate pairs, ints/floats/exponents, `true`/`false`/`null` | pretty (2-space indent) or `--compact` |
| YAML | block mappings and sequences, arbitrary nesting, inline maps inside `- key: value` items, plain/quoted scalars (single & double), flow `[a, b]` / `{k: v}` of scalars, `#` comments, `---` / `...` markers | block style, quoting scalars that would otherwise be misread |
| TOML | `key = value`, `[table]`, `[a.b]`, `[[array.of.tables]]`, dotted keys, basic / literal / multi-line strings, ints (dec/hex/oct/bin/underscores), floats, booleans, arrays (multi-line), inline tables, `#` comments | scalars first, then `[table]` sections, then `[[array]]` sections; strings escaped |
| XML | elements, attributes, text, CDATA, comments, prolog, `<!DOCTYPE>`, entities (`&amp; &lt; &gt; &quot; &apos; &#…;`), self-closing tags, repeated sibling tags → arrays | elements from object keys, `@name` → attribute, `#text` → text; repeated keys → repeated elements |

Mapping conventions worth knowing (they make cross-format conversion predictable):

- **XML → tree**: an element becomes `{ "@attr": "...", "child": ..., "#text": "..." }`.
  An element with only text becomes that string; an empty element becomes `null`;
  repeated sibling names become an array. Integers/floats/bools inside XML are strings.
- **tree → XML**: object keys become child elements, keys starting with `@` become
  attributes, `#text` becomes text content. A single-key root object uses that key
  as the root element name; anything else is wrapped in `<root>`. Empty arrays
  produce no element.
- **TOML**: `null` has no TOML representation and is written as `""`; arrays of
  objects are written as `[[array]]` tables; a non-table top level is wrapped in
  a `value` key.
- **YAML**: `null`, `~`, `true`, `false` and numeric-looking scalars are typed on
  parse; strings that could be misread are double-quoted on output.

## Build

```sh
./build.sh          # macOS / Linux → bin/uq and dist/uq/uq-macos-arm64
powershell -File build.ps1   # Windows (pure stdio; see note in build.ps1)
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

## Usage

```sh
uq convert --from FMT --to FMT [FILE] [--indent N] [--compact]
uq get PATH [FILE] [--from FMT] [--compact] [--raw]
uq --version | --help
```

- `FILE` may be omitted or `-` to read stdin. When `--from` is absent, the input
  format is inferred from the file extension (`.json`, `.yaml`/`.yml`, `.toml`, `.xml`).
- `--indent N` sets JSON indent (default 2); `--compact` writes one line.
- `get PATH` prints the selected value as JSON (or `--to FMT`, or `--raw` for
  strings/scalars without quotes). Path grammar: `key.key[0].key`, attribute keys
  as `book[1].@id` for XML.
- Parse errors report format, line and column and exit with code 1; usage errors
  exit with code 2.

Examples:

```console
$ uq convert --from json --to yaml sample.json
name: uq
version: 0.1.0
tags:
  - cli
  - parser
  - converter
users:
  - name: ada
    age: 36
  - name: linus
    age: 54
    roles:
      - dev

$ uq get users[1].name sample.json --raw
linus

$ uq convert --from toml --to json config.toml --compact
{"title":"uq demo","server":{"host":"127.0.0.1","port":8080,...}}

$ uq convert --from xml --to json doc.xml --compact
{"@count":"2","book":[{"@id":"b1","@lang":"en","title":"Dune",...}]}

$ echo '{"a": }' | uq convert --from json --to yaml -
uq: parse error: json line 1, col 7: unexpected character '}'
```

## Run in the browser (WebAssembly)

Built to `web/wasm/uq.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
shim provides the in-memory file system, argv and stdout capture, so the real
`main()` parses the command line exactly as the native binary does.

Try it in `web/index.html`: `uq convert --from json --to yaml /demo.json`,
`uq get targets[1] /demo.json --raw`, `uq convert --from yaml --to toml /config.yaml`.

## Tests

```sh
python3 -m unittest tests/uq/test_uq.py -v
```

21 end-to-end tests: per-format parsing, per-format writing, JSON→YAML→JSON and
JSON→TOML→JSON exact round-trips, JSON→XML→JSON structural round-trip, XML→XML
stability, tricky scalar quoting, queries across all four formats, stdin and
extension inference, unicode escapes, 15 malformed-input cases with line/column
error assertions, and usage errors. Details in `tests/uq/README.md`.

## Benchmark

`python3 benchmarks/uq/bench.py --write` — 13 MB generated JSON (60 000 records),
best of 5 runs, C+ 0.3.3-alpha `--release` on this Apple Silicon macOS machine:

| Workload | uq (C+) | python3 json | Ratio (python / uq) |
| --- | ---: | ---: | ---: |
| convert JSON → JSON (compact) | 660.8 ms | 945.2 ms | **1.43x** |
| get `records[30000].payload --raw` | 367.5 ms | 293.9 ms | **0.80x** |

A ratio above 1.0x means `uq` was faster. Full-file conversion is faster than
CPython's C `json` scanner here; single-field `get` is slightly slower because
both parse the whole document and CPython's scanner is marginally faster per
byte. Both converters produce identical JSON documents (asserted in the bench).
Method and medians: `benchmarks/uq/results.md`.

## Screenshot

`docs/screenshots/uq/session.png` — an actual terminal session: JSON→YAML,
two `get` queries, TOML→JSON, XML→JSON, and a parse error.

## Layout

```
cli-devtools/uq/
  src/uq.cp       four parsers, four writers, node tree, query engine, CLI
  build.sh, build.ps1
  README.md
tests/uq/test_uq.py
benchmarks/uq/bench.py, results.md
docs/screenshots/uq/session.png
dist/uq/uq-macos-arm64
```
