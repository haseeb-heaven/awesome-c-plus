# uq — a zero-dependency multi-format parser, converter and query tool in C+

`uq` is a jq-style command line processor for **YAML**, **JSON / JSONC**, **XML**,
**TOML**, **INI**, **CSV** and **TSV**: read and filter with expressions, edit
files in place while keeping comments, spacing and key order, merge files with
`load()`, and convert between formats. One self-contained C+ binary, no
libraries, no network.

![uq session](../../docs/screenshots/uq/session.png)

## Why C+

The core is a recursive-descent parser feeding an arena-allocated node tree,
an expression evaluator and six serializers — a lot of small state machines
over bytes where C's control over layout pays off. C+ adds checked
indexing/memory safety in the default safe mode while keeping the
single-file, zero-dependency footprint.

## Modern C+

`uq` is Modern C+ only: the source compiles in the compiler's default mode
(no `--legacy-c`) and owns the parse tree through the C+ stdlib.

- **`Doc`** — a document arena class over `stdlib/arena.hp`'s `stdlib_datastack`
  (512 MB VM reservation, committed on demand): every node, member key, string
  value and child array of the parse tree is bump-allocated from it and freed
  with one `drop()` when the CLI exits.
- **`Buf`** — growable byte buffer whose storage is the arena allocator
  (`stdlib_datastack_realloc`), used by all writers, the expression
  evaluator and the in-place patcher; C+ RAII drops each local `Buf`
  automatically on every return path, including parse errors.
- **`YDoc`** — the YAML line table is a `vector<YLine, arena>`
  (`stdlib/ctl/vector.hp`) with `add()` / `at()` accessors instead of a
  hand-grown `realloc` array.
- No `malloc`, `calloc`, `realloc` or `free` calls remain in `src/uq.cp`.

## Usage

```
uq [flags] [expression] [file]...
```

```sh
# read
uq '.services.web.image' compose.yaml

# filter and recurse
uq '.. | select(has("image")) | .image' k8s/*.yaml
uq '.users[] | select(.age > 30) | .name' app.yaml

# edit the file in place, only the affected lines change
uq -i '.version = "2.0"' app.yaml
uq -i '.image.tag = "2.0" | .args += "--debug"' values.yaml

# convert
uq -o json . app.yaml
uq -o toml -I 0 '.db' app.yaml

# merge
uq '. * load("prod.yaml")' app.yaml
uq '. *+ load("prod.yaml") | .tags' app.yaml

# build a new document
uq -n '.name = "new" | .ports = [80, 443]'

# legacy commands are still available
uq convert --from FMT --to FMT [FILE] [--indent N] [--compact]
uq get PATH [FILE] [--from FMT] [--compact] [--raw]
```

Flags: `-i`/`--inplace`, `--reformat`, `-n`/`--null-input`, `-p`/`--input-format`
(also `--from`), `-o`/`--output-format` (also `--to`), `-I`/`--indent N`,
`-c`/`--compact`, `-r`/`--raw`/`--unwrap-scalar[=false]`, `-N`/`--no-doc`,
`-0`/`--nul-output`, `-e`/`--exit-status`, `--expression`, `--from-file`,
`--csv-separator`, `--help`, `--version`. When no file is given uq reads stdin;
when the expression is omitted it prints the whole file. The input format is
taken from the first file's extension (YAML for stdin), the output format
defaults to the input format.

## Expression language

- Paths: `.`, `.a.b`, `."a.b"`, `.["a.b"]`, `.a*` wildcards, `.[0]`, `.[-1]`,
  `.[1:3]` slices, `.[]` iteration, `..` recursive descent, `?` optional,
  `parent`, `root`, `key`, `path`.
- Pipes `|`, commas `,`, `select(pred)`, `has(k)`, `length`, `keys`, `type`,
  `kind`, `tag`, `contains`, `any`/`all`, `any_c`/`all_c`.
- Logic and math: `==`, `!=`, `<`, `<=`, `>`, `>=` (with `*` patterns in string
  equality), `and`, `or`, `not`, `//`, `if/elif/then/else/end`, `+ - * / %`.
- Assignments: `=`, `|=`, `+=`, `-=`, `*=`, parenthesised lvalues
  `(.users[] | select(.name == "ben") | .admin) = true`, `del(...)`,
  `setpath`, `delpaths`, `with(path; expr)`.
- Lists and maps: `map`, `map_values`, `filter`, `sort`, `sort_by`, `unique`,
  `unique_by`, `group_by`, `reverse`, `flatten`, `first`, `last`, `min`, `max`,
  `add`, `limit`, `join`, `split`, `pick`, `omit`, `to_entries`, `from_entries`,
  `with_entries`, `explode`.
- Text: string interpolation `"\(expr)"`, `upcase`/`downcase`, `trim`,
  `startswith`, `endswith`, `sub`, `test`, `to_string`, `to_number`.
- Files and environment: `load("f.yaml")`, `load_str`, `strenv`, `env`,
  `envsubst`, `di`/`document_index`, `fi`/`file_index`, `filename` (gap).
- Variables: `expr as $x | body`.
- YAML metadata: `line_comment`, `head_comment`, `anchor`, `alias`.

## Formats

| Format | Parsed | Written | `-i` exact edits |
| --- | --- | --- | --- |
| YAML | block maps/sequences (including indentless lists), flow `[]`/`{}`, comments, anchors/aliases (`&a`, `*a`, `<<: *a`), `---` multi-document | block style; comments, anchors and key order preserved | yes, byte-level patch of only the changed lines; flow-style append supported |
| JSON / JSONC | RFC 8259 plus comments, trailing commas and multi-doc files | pretty or one-line (`-c`, `-I 0`) | yes (comments, trailing comma and spacing preserved) |
| TOML | `[table]`, `[a.b]`, `[[array.of.tables]]`, dotted keys, strings, numbers, booleans, arrays (multiline), inline tables, comments | scalars, `[table]`, `[[array]]` | yes (scalar replace, array append, new key, key delete) |
| INI | sections (nested `[a.b]`), `key = value` / `key: value`, `;`/`#` comments, backtick/quoted values | sections and keys, backtick-quoting when a value contains `;`/`#` | yes (value replace, key append, new section) |
| CSV / TSV | header row → array of objects, quoted fields, auto-typed cells | array of maps or list of lists | whole file rewrite |
| XML | elements, attributes (`@name`), text (`#text`), CDATA, comments, prolog, entities, self-closing tags | elements from object keys, `@name` attributes, `#text` text | whole file rewrite |

Mapping conventions worth knowing:

- **XML → tree**: an element becomes `{ "@attr": "...", "child": ..., "#text": "..." }`.
  An element with only text becomes that string; an empty element becomes `null`;
  repeated sibling names become an array.
- **TOML**: `null` has no TOML representation and is written as `""`; arrays of
  objects are written as `[[array]]` tables; a non-table top level is wrapped in
  a `value` key.
- **INI**: all values are strings; nested maps become `[parent.child]` sections.
- **CSV**: integers, floats, booleans and flow collections in cells are typed.

## Exit codes

| code | |
|---|---|
| 0 | all good |
| 1 | something is wrong with the file or the expression, or `-e` found nothing |
| 3 | uq can't do this yet (unsupported format or flag) |

## Fidelity mapping

Original: [kaumnen/uq](https://github.com/kaumnen/uq) (0.2.0). What was read from
the original: `README.md`, `docs/{expressions,operators,formats,recipes}.md`,
and `src/{main,args,print,help,save,split,fault}.blood`.

| Original feature | Our implementation |
| --- | --- |
| `uq [flags] [expression] [file]...`, stdin / no-file defaults | same CLI shape in `uq_new_main`; legacy `convert`/`get` kept as aliases |
| `-i` exact edits: only changed lines, preserves spacing/blank lines/comments/key order | `patch_document()` diffs old vs new trees using parser spans and patches bytes; verified by re-parsing; falls back to a whole-file rewrite only when needed. YAML, JSON/JSONC, TOML, INI |
| `--reformat` with `-i` | supported (forces whole rewrite) |
| `-p`/`-o` formats, `-I N`, `-r`, `-c`, `-N`, `-0`, `-e`, `-n` | supported; `--from`/`--to` accepted as aliases; `-c` compacts JSON and removes YAML sequence indent |
| `--from-file`, `--expression`, `--csv-separator` | supported |
| Paths `.a.b`, `."a.b"`, `.a*`, `.[0]`, `.[-1]`, `.[]`, `.[1:3]`, `..`, `?` | implemented in the expression parser/evaluator |
| `|`, `,`, `select`, `has`, `del`, `map`, `map_values`, `with_entries`, `pick`, `omit`, `sort_by`, `group_by`, `unique`, `flatten`, `join`, `split`, `sub`, `test`, `length`, `keys`, `type`, `kind`, `tag` | implemented |
| `=`, `|=`, `+=`, `-=`, `*=`, parenthesised lvalues, key creation on the way | implemented |
| `*` recursive merge with flags `*+`, `*d`, `*n`, `*?`, `load("file")` | `node_merge` + `load`/`load_str`; merge works on maps/arrays per flag |
| `//`, `if/elif/then/else/end`, `and`/`or`/`not`, comparisons, math, string interpolation | implemented |
| `as $x`, `strenv`, `env`, `envsubst` | implemented (`ref $x` is not) |
| YAML comments, anchors, aliases, `<<` merge keys, flow collections, multi-doc, `di` | implemented; comments are captured for rewriting and preserved exactly by `-i` |
| JSON comments/trailing commas (JSONC), `-i` preserving them | implemented via `g_jsonc` parser mode and span patching |
| INI read/write + exact edits | implemented |
| CSV/TSV read + write | implemented (CSV writer for list of maps / list of lists) |
| XML read/write | implemented using our `@attr`/`#text` convention (original uses `+@attr`/`+content`) |
| exit codes 0 / 1 / 3 (`Bad`, `Unsupported`), `Error: ...` messages | implemented; unsupported formats/flags exit 3, errors exit 1; legacy usage errors still exit 2 |
| `-e` exit 1 when no truthy results | implemented |

Still not covered (honest gaps):

- Formats not implemented: HCL/Terraform, Lua, properties, KYAML, base64/URI,
  shell output (all exit 3 with `uq does not support ... yet`).
- Flags not implemented: colours (`-C`/`-M`), `--front-matter`, `--split-exp`,
  `eval-all`/`ea`, `--xml-*`, `--ini-*`, `--properties-*`, `--lua-*`,
  `--security-*`, `--yaml-fix-merge-anchor-to-spec`, `--csv-auto-parse`,
  `--header-preprocess`, `-P` style normalization (accepted, no-op), `mcp`
  server and shell completion.
- YAML: block scalars (`|`, `>`), multi-line flow collections, complex mapping
  keys, `%YAML` directives; comments after the last key are not re-emitted on a
  whole-file rewrite (they are preserved by `-i`).
- Expressions: `ireduce`, `capture`, `match`, `pivot`, `array_to_map`,
  `sort_keys`, `style` assignment (`... style = ""`), date/time functions
  (`now`, `tz`, `format_datetime`, `with_dtf`, `from_unix`, `to_unix`),
  `ref $x`, `load_xml`/`load_props`/`load_base64`, `system`, `eval`, `@format`
  string filters, `...` keyed recursion.
- XML edits are whole-file rewrites (no exact `-i`), and the XML attribute/text
  key convention differs from the original (`@id` vs `+@id`).
- `-i` with multiple YAML documents in one file falls back to a whole-file
  rewrite.
- TOML dates and binary numbers are not parsed (same as the original's
  "not supported yet" list).
- `-c` for YAML only affects sequences below a mapping key; it is not a full
  flow-style printer.

## Build

```sh
./build.sh          # macOS / Linux → bin/uq and dist/uq-macos-arm64
powershell -File build.ps1   # Windows (pure stdio; see note in build.ps1)
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

## Examples

```console
$ uq '.db.host' app.yaml
localhost

$ uq '.users[] | select(.age > 30) | .name' app.yaml
ana

$ uq '.users[].age |= . + 1 | .users' app.yaml
- name: ana
  age: 32
  admin: true
- name: ben
  age: 26

$ uq '. * load("prod.yaml") | del(.users)' app.yaml
# the shop
name: shop
port: 80
tags:
  - prod
db:
  host: db.example.com
  port: 5432

$ uq -i '.image.tag = "2.0" | .args += "--debug"' values.yaml
$ cat values.yaml
replicas:   1

image:
    repository: shop
    tag: "2.0"    # set by ci

resources: {}
  # limits:
  #   cpu: 100m

args:
- serve
- --debug
```

## Run in the browser (WebAssembly)

Built to `web/wasm/uq.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
shim provides the in-memory file system, argv and stdout capture, so the real
`main()` parses the command line exactly as the native binary does.

## Tests

```sh
python3 -m unittest tests/uq/test_uq.py tests/uq/test_fidelity.py -v
# or: bash scripts/test-all.sh uq
```

38 end-to-end tests: the original 21 cover per-format parsing, writing, round
trips, tricky YAML quoting, `get` queries, stdin/extension inference, unicode
escapes, malformed inputs and usage errors; 17 fidelity tests cover jq-style
paths/pipes/`select`/`has`/`..`, assignments and `del`, merge + `load`,
`-i` exact edits for YAML/JSONC/TOML/INI, YAML anchors and multi-doc, INI and
CSV/TSV, JSONC reading, output flags, legacy commands and exit codes 1/3.
Details in `tests/uq/README.md`.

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
apps/uq/
  src/uq.cp       parsers, writers, expression engine, exact patcher, CLI
  build.sh, build.ps1
  README.md
tests/uq/test_uq.py, test_fidelity.py
benchmarks/uq/bench.py, results.md
docs/screenshots/uq/session.png
dist/uq-macos-arm64
```
