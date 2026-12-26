# ctreesitter — incremental syntax parsing framework in C+

`ctreesitter` turns a declarative grammar into a parser, parses source into a
concrete syntax tree (CST) with byte ranges, and reparses **only the affected
subtree** after an edit. A tree-sitter-style query engine drives highlighting,
symbol extraction and custom captures over the same tree.

Two grammars ship built in: **JSON** (RFC 8259, plus line/block comments as
extra nodes) and a **C subset** (preprocessor lines, functions, structs,
declarations, control flow and the full C expression precedence ladder).
Both are plain `.grammar` files compiled at startup by the same grammar
compiler any user grammar goes through — there is no hand-written parser for
either language.

```
$ ctreesitter parse tests/ctreesitter/fixtures/sample.json
(document (value (object "{" (pair key: (STRING) ":" value: (value (STRING))) "," (pair key: (STRING) ":" value: (value (NUMBER))) ...

$ ctreesitter query tests/ctreesitter/fixtures/sample.json -g json \
    -q '(pair key: (STRING) @key value: (value (NUMBER)) @val)'
key	STRING	3:3	"version"
val	value	3:14	2
key	STRING	5:14	"depth"
val	value	5:23	32

$ ctreesitter reparse sample.json -g json --edit 32:33:9 --stats --verify --quiet
edit 1: reused=56 reparsed=1 bytes=1 levels=0 full=no delta=0 len=149
verify: ok (1 edits, 56 nodes reused, 0 full reparses)
```

![ctreesitter terminal session: parse, query, symbols and incremental reparse](../../docs/screenshots/ctreesitter/session.png)

![ctreesitter highlighting the C subset grammar](../../docs/screenshots/ctreesitter/highlight-c.png)

## What it does

- **Grammar definition → parser.** Grammars are written in a compact
  declarative DSL (`grammars/json.grammar`, `grammars/c.grammar`; load your own
  with `-g path/to/file.grammar`). The compiler validates the spec, builds a
  symbol table (rules, regex tokens, literals, keywords, fields, extras) and
  executes a memo-free ordered-choice recursive-descent parser driven by the
  compiled rules.
- **CST with byte ranges.** Every node carries `kind`, `start_byte`,
  `end_byte`, `start_point`/`end_point` (0-based row/column), `field`, named
  and token flags. Children nest inside their parent's range, leaves are
  tokens, comments are attached as extra nodes, and malformed input produces
  `ERROR` / `MISSING` nodes plus `file:line:col` diagnostics.
- **Incremental reparse.** An edit is located by binary search over child
  ranges to the smallest node that contains it. That node is reparsed from
  the new text as a standalone fragment (lazily, so only the tokens it needs
  are lexed) and spliced back only if it ends exactly at the shifted boundary
  and is error-free; otherwise the parser climbs to the parent and retries,
  falling back to a full parse when the edit breaks the structure above the
  root. Unchanged nodes are reused by pointer-free array copy and keep their
  identity (node index, kind, range).
- **Query API.** Tree-sitter-style S-expression patterns with field
  constraints (`key: (STRING)`), nested patterns, alternations
  `[ (NUMBER) (STRING) ]`, wildcards `_` / `(_)`, quantifiers `? * +`,
  captures `@name`, and the predicates `#eq?`, `#not-eq?`, `#match?`
  (regex), `#not-match?` and `#any-of?`. Built-in highlight and symbol
  queries ship for both grammars; `--query FILE` runs any `.scm` against any
  grammar.
- **CLI.** `parse`, `query`, `highlight`, `symbols`, `reparse`,
  `check-grammar`, `grammars`, `bench`, `selftest`, `--help`, `--version`.

## Build

macOS / Linux (C+ 0.3.3-alpha):

```sh
cd apps/ctreesitter
./build.sh --release        # builds bin/ctreesitter and dist/ctreesitter-macos-arm64
./bin/ctreesitter --version
./bin/ctreesitter selftest
```

`build.sh` resolves `c+` from `$CPLUS`, `~/.capy/work/cplus-sdk/bin/c+`, or
`PATH`, regenerates `src/ct_embedded.hp` from `grammars/*.grammar` and
`queries/*.scm` when `python3` is available (the generated file is committed,
so the build also works without Python), and compiles in Modern C+ default
safe mode (`--default --no-werror --sanitize=none`). There is no
`--legacy-c` mode and the sources are `.cp` + `.hp` only.

Windows: `.\build.ps1` (documented, not executed on this machine) — the CLI
is pure file I/O + ANSI output and has no platform-specific calls. The
release binary for this machine is `dist/ctreesitter-macos-arm64`.

The root `scripts/build-all.sh ctreesitter` builds the same way and
`scripts/test-all.sh ctreesitter` runs the test suite.

## CLI reference

```
ctreesitter parse <file> [-g GRAMMAR] [--sexp|--json] [--check] [--quiet]
ctreesitter query <file> -g GRAMMAR (-q QUERY | -Q FILE) [--json]
ctreesitter highlight <file> [-g GRAMMAR] [--query FILE] [--json] [--no-color]
ctreesitter symbols <file> [-g GRAMMAR] [--query FILE] [--json]
ctreesitter reparse <file> [-g GRAMMAR] --edit START:END:TEXT [--edit ...] [--verify] [--stats] [--json] [--quiet]
ctreesitter check-grammar <file.grammar> [--dump]
ctreesitter grammars [--json]
ctreesitter bench <file> [-g GRAMMAR] [-n ITER] [--incremental K] [--json]
ctreesitter selftest
ctreesitter --help | --version
```

- `-g` takes a built-in name (`json`, `c`) or a `.grammar` path. When omitted,
  `.json`/`.jsonc` select `json` and `.c`/`.h` select `c`.
- `parse` exits 0 even when the tree has errors; `--check` exits 1 for
  ERROR/MISSING nodes and prints `file:line:col: error: ...` on stderr.
- `--json` output schema: `{grammar, source_bytes, node_count, has_error,
  error_count, root}` where each node has `kind`, `named`, `start_byte`,
  `end_byte`, `start_point`, `end_point`, `field` (when set), `error`/`missing`/
  `extra` flags, `text` on leaves, and `children`.
- `--edit START:END:TEXT` uses byte offsets in the *current* text (edits are
  applied in order) and decodes `\n \t \r \\ \xHH`; `--verify` re-parses the
  edited text from scratch and compares every node (kind, range, field, flags,
  child links) — exit 1 on any mismatch.
- Exit codes: `0` success, `1` I/O or `--check`/`--verify` failure, `2` usage,
  grammar or query error.

## Grammar definition

A grammar is a text file with five statement forms (comments start with `//`
or `#`; one rule per line, or continue a rule on the next line with `|`):

```
grammar json

extras _ws comment

token _ws = /[ \t\r\n]+/
token comment = /\/\/[^\n]*|\/\*([^*]|\*+[^*\/])*\*+\//
token STRING = /"([^"\\\n]|\\(["\\\/bfnrt]|u[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]))*"/
token NUMBER = /-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?/

keyword true false null

rule document = value
rule value = object | array | STRING | NUMBER | true | false | null
rule object = "{" (pair ("," pair)*)? "}"
rule pair = key: STRING ":" value: value
rule array = "[" (value ("," value)*)? "]"
```

| Construct | Meaning |
| --- | --- |
| `grammar NAME` | header (required, first statement) |
| `extras sym ...` | tokens skipped between grammar symbols; named ones (no leading `_`) become extra nodes, `_`-prefixed ones are dropped. Comments are extras. |
| `token name = /regex/` | lexer rule. Regex supports literals, `.`, `[...]`/`[^...]` classes and ranges, `\d \w \s \D \W \S \n \r \t \xHH`, groups, `|`, `* + ?`, and `^`/`$` anchors. A leading `_` in the name hides the token from the tree. |
| `keyword word ...` | literal tokens that win length ties against regex tokens (so `true` lexes as a keyword, not as an identifier). |
| `rule name = expr` | parser rule. `a | b` is ordered choice (first match wins, with backtracking), a sequence is juxtaposition, `(...)`, `?`, `*`, `+` are grouping and repetition, `"literal"` and `keyword` words are anonymous literal tokens, and `field: elem` labels the first node of `elem`. |

Lexing is longest-match over all literal tokens and token regexes at the
current position (ties prefer literals), and unknown bytes become `ERROR`
tokens so recovery can proceed. Rule execution is a two-pass design: a strict
backtracking pass first (which selects the correct alternative for inputs
like `struct point { ... };` vs a function definition), and only if that fails
does the recovery pass commit to the first progressing alternative and emit
`ERROR` nodes for unexpected tokens or `MISSING` nodes when a required
closing delimiter/separator is absent. `ctreesitter check-grammar FILE
[--dump]` validates a spec (undefined symbols, duplicate definitions, bad
regexes, unknown extras) and prints its symbol table.

## Query language

```scheme
; fields, nested patterns and captures
(pair key: (STRING) @key value: (value (NUMBER)) @val)

; alternation, quantifiers and wildcards (quantifiers may skip non-matching siblings)
[ (NUMBER) (STRING) ] @atom
(array (value)+ @item)
(object (_) @child)

; predicates: #eq? #not-eq? #match? #not-match? #any-of?
((STRING) @s (#eq? @s "\"ctreesitter\""))
((STRING) @s (#match? @s "^\"[a-z]+\"$"))
((STRING) @s (#any-of? @s "\"name\"" "\"version\""))
```

Patterns match any node in the tree; children are a subsequence of the
node's direct children (so anonymous tokens can be omitted), quantified
children capture every matching sibling, and captures are reported with
node kind, byte range and 1-based line/column. `CT_BUILTINS` embeds
`queries/<grammar>/highlights.scm` and `symbols.scm` for `highlight` and
`symbols`; `--query FILE` (or `-Q` for `query`) runs a custom `.scm`.
Highlighting paints capture spans with a style table (`comment`, `keyword`,
`type`, `property`, `function`, `string`, `number`, `constant`, `operator`,
`punctuation`, `variable`, ...), where inner/nested spans and higher-weight
capture names win overlaps; `--json` prints spans, `--no-color` strips ANSI.

## Testing

```sh
python3 -m pytest tests/ctreesitter -q          # 78 tests + 22 subtests, all passing
./apps/ctreesitter/bin/ctreesitter selftest     # 64 in-binary checks
scripts/test-all.sh ctreesitter
```

The suite covers CLI/unit behaviour, grammar validation, s-expression and
JSON trees with range invariants, query semantics and errors, highlighting,
symbols, error recovery, and incremental correctness:

- **Incremental correctness.** Every `reparse --verify` edit compares the
  incremented tree node-for-node against a fresh parse of the edited text;
  deterministic fuzz suites run 30-40 random insert/delete/replace edits per
  seed on JSON and C documents (five seeds in pytest plus 240 edits inside
  `selftest`), including edits that break quotes/braces and force the error
  recovery path. All match.
- **Reuse measurements.** `--stats` reports `reused`, `reparsed`,
  `reparsed_bytes`, `levels` and `full`; tests assert a local edit in a
  400-record JSON array reuses >95% of nodes and reparses <200 bytes.
- **Negative tests.** Malformed JSON (9 inputs) and C produce `ERROR`/`MISSING`
  nodes, `--check` exits 1 with line:column diagnostics, and recovery keeps
  the whole document in one tree; unknown grammars, invalid grammar specs,
  bad regexes, unknown query node types/fields, malformed edit specs and
  missing files all fail with exit code 2 (or 1 for I/O) and a message.

## Feature and compatibility matrix (tree-sitter comparison)

| Capability | ctreesitter | tree-sitter | Notes / honest gaps |
| --- | --- | --- | --- |
| Grammar definition | `.grammar` DSL (rules, regex tokens, keywords, literals, fields, extras) | JS/JSON grammar DSL (also compiled) | No external scanners, no `prec`/`prec.left`/`prec.right`/`prec.dynamic`, no conflict declarations. Precedence is expressed by stratified rules (see the C expression ladder). |
| Parsing algorithm | Order-choice recursive descent (PEG-like), two-pass with recovery | GLR/LR with conflict resolution | Ambiguity is resolved by alternative order; left-recursive rules are not supported (documented; grammars are written left-recursion-free). A 400-call depth cap and step budget guard pathological specs. |
| CST | Flat preorder node array, byte ranges, row/col points, fields, extra (comment) nodes | Subtree array with same node model | No incremental node reuse by content hash; no `alias`/`supertype` symbols. |
| Incremental parse | Smallest affected node reparsed lazily, upward escalation with exact-span verification, full fallback | Incremental LR + subtree reuse driven by parse states | Our reparse validates the fragment's end boundary and error-freeness; the repaired node is chosen by range containment (tree-sitter uses changed-ranges + LR state reuse). No incremental lexer cache across edits: the fragment's tokens are lexed on demand, so untouched regions are never re-lexed. |
| Error recovery | `ERROR` nodes for unexpected tokens, `MISSING` nodes for absent delimiters, heuristic synchronization | `ERROR`/`MISSING` nodes with LR recovery | Recovery is heuristic (sync set `} ) ] , ;`, closer swallowing, list junk skipping); not guaranteed minimal, and a badly broken document can escalate to a full reparse. |
| Query language | S-expression patterns, fields, alternation, wildcards, `? * +` quantifiers, captures, 5 predicates | Full query language | No anchors `.`, no `#strip!`/`#select-adjacent!`/`#offset!`, no `#lua-match?`/`#gsub!`, no `range` predicates, no pattern-level `priority`/`offset` metadata; regex syntax is our NFA dialect (no lookarounds). |
| Highlighting | Built-in style table, nested/priority painting, JSON span output | Theme/query driven | Style table is fixed in the binary (no theme files); `@capture.sub` names resolve by base capture. |
| Grammars shipped | JSON (full RFC 8259 + JSONC comments), C subset | hundreds of community grammars | C subset gaps below. |
| Library / embedding | Single translation unit (`src/ct_*.hp`) compiled into the CLI; no shared library build | C library with bindings | The modules (`ct_regex.hp`, `ct_grammar.hp`, `ct_tree.hp`, `ct_parse.hp`, `ct_query.hp`, `ct_highlight.hp`) are self-contained headers and can be included directly from C+. |

### C subset coverage

Supported: comments, `#...` preprocessor lines (kept as raw `preproc` tokens),
`struct` definitions (with fields) as types or standalone declarations,
function definitions, parameter lists (including `(void)`), pointer/array
declarators (`int *p`, `int a[10]`), declarations with single or brace
initializers, `if`/`else`, `while`, `for`, `do`/`while`, `return`, `break`,
`continue`, compound statements, calls, indexing, member access (`.`/`->`),
unary and postfix operators, `sizeof`, casts are **not** supported (no cast
expression), and the full binary precedence ladder up to assignment and the
ternary conditional. Not supported (honest gaps): `typedef`, `enum`, `union`,
`switch`/`case`, `goto`/labels, function pointers and function-pointer
declarators, varargs `...` in declarations, bitfields, designated
initializers, `_Static_assert`/`_Atomic`, K&R definitions, multi-line macro
continuations (`\` at EOL inside `#define`), and detecting casts vs
parenthesised expressions. Preprocessor directives are opaque lines and are
not parsed as expressions. The grammar has 49 rules, 7 tokens, 66 literals
and 12 fields; `ctreesitter grammars --json` reports live counts.

## Benchmarks

Measured with `python3 benchmarks/ctreesitter/bench.py` on this Apple Silicon
MacBook Pro (arm64, macOS) using the C+ v0.3.3-alpha `--release` binary. The
script builds deterministic corpora (6,000 JSON records ≈ 0.8 MB; 1,200 C
functions ≈ 0.4 MB), runs repeated full parses, applies local edits inside
identifier/number/string tokens, and compares JSON with CPython's
`json.loads` on the same file. Full table and method:
[benchmarks/ctreesitter/results.md](../../benchmarks/ctreesitter/results.md).

| Corpus | Size | Full parse | Incremental edit | Reuse |
| --- | ---: | ---: | ---: | ---: |
| JSON (6,000 records, 438k nodes) | 872 KB | **53.5 ms** (15.6 MB/s) | **1.40 ms** (38× faster) | 100% |
| C (1,200 functions, 404k nodes) | 205 KB | **77.8 ms** (2.5 MB/s) | **0.59 ms** (131× faster) | 100% |

CPython `json.loads` parses the same JSON file in 12.8 ms, so ctreesitter's full
parse + CST is **4.18x slower** than CPython there (CPython builds Python objects
with no syntax tree); incremental edits are still 9x faster than CPython's full
`json.loads`.

## Source layout

```
apps/ctreesitter/
  src/ct_regex.hp         Thompson NFA regex compiler/matcher (tokens + #match?)
  src/ct_grammar.hp       .grammar lexer/parser, symbol table, FIRST sets
  src/ct_tree.hp          node array, s-expression and JSON serializers, points
  src/ct_parse.hp         lazy token cache, ordered-choice parser, recovery, incremental splice
  src/ct_query.hp         query parser + matcher
  src/ct_highlight.hp     capture styles, priority painting, span JSON
  src/ctreesitter.cp      CLI, built-in grammars wiring, bench, selftest
  src/ct_embedded.hp      generated by tools/embed.py (committed)
  grammars/*.grammar      json and c grammars
  queries/<g>/*.scm       highlights and symbols queries
  tools/embed.py          embeds grammars/queries into src/ct_embedded.hp
  build.sh / build.ps1    build scripts
  dist/ctreesitter-macos-arm64   release binary
tests/ctreesitter/        pytest/unittest end-to-end suite (see its README)
benchmarks/ctreesitter/   bench.py + results.md
docs/screenshots/ctreesitter/ screenshots used above
```
