# cshell-parser — POSIX shell lexer, parser, AST and pretty-printer in C+

`cshell-parser` lexes and parses POSIX shell script into a typed AST. It ships as an
embeddable C+ library (header-only `src/cshell.hp`) and a CLI that dumps the AST as
JSON or as an S-expression, prints the token stream, pretty-prints the parsed script
back to canonical shell, reports syntax errors with `file:line:col`, and runs a
built-in self test.

```
$ cshell-parser --pretty -e 'for f in *.sh; do if [ -f "$f" ]; then echo "$f" | tr a-z A-Z; fi; done'
for f in *.sh; do
    if \[ -f "$f" \]; then
        echo "$f" | tr a-z A-Z
    fi
done
```

![cshell-parser terminal session](../../docs/screenshots/cshell-parser/session.png)

## What it does

| Stage | Details |
| --- | --- |
| Lexer | words (quotes, escapes, `$` expansions kept raw for the word parser), operators (`\|`, `\|&`, `&&`, `\|\|`, `;`, `&`, `;;`, `;&`, `;;&`, `(`, `)`, `<`, `>`, `>>`, `<>`, `<\&`, `>\&`, `>\|`, `&>`, `&>>`, `<<`, `<<-`, `<<<`), newlines, `IO_NUMBER` prefixes (`2>err`), comments, `\`-newline continuation, here-document collection (`<<`, `<<-`, quoted delimiters, several on one line) |
| Words | literal runs with escape-aware re-printing, `'…'`, `"…"`, `$'…'`, `$"…"`, `$name`, `$1`, `$@`, `$?`, … , `${name}`, `${#name}`, `${name:-w}` / `-` / `:=` / `=` / `:?` / `?` / `:+` / `+`, `${name#pat}` / `##` / `%` / `%%`, `${!name}`, `${name[i]}`, `${name:off:len}`, `${name/pat/repl}`, `$(…)` (recursively parsed), `` `…` `` (recursively parsed), `$((…))` (parsed into an arithmetic AST) |
| Grammar | lists and separators (`;`, `&`, newline), `&&` / `||`, pipelines with `!` and `\|&`, simple commands (prefix assignments, words, redirects anywhere), subshells, brace groups, `if`/`elif`/`else`/`fi`, `while`/`until … do … done`, `for name [in words]`, `case … in … esac` (with `(pat)`, `;;`, `;&`, `;;&`, optional last terminator), function definitions `name() compound`, redirects on every compound command |
| Arithmetic AST | literals, variables (with `arr[i]`), unary `+ - ! ~ ++ --`, binary with C-like precedence (`,` `=`/`+=`/… `?:` `\|\|` `&&` `\|` `^` `&` `==` `!=` `<` `<=` `>` `>=` `<<` `>>` `+` `-` `*` `/` `%`), indexed variables, parentheses |
| AST nodes | `Script`, `List`, `AndOr`, `Pipeline`, `Simple`, `Subshell`, `Brace`, `If`, `While`, `For`, `Case`, `CaseItem`, `Func`, `Redirect`, `Assign`, `Word`, `Literal`, `SingleQuote`, `DoubleQuote`, `AnsiQuote`, `Param`, `CmdSub`, `Backquote`, `Arith` and arithmetic expression nodes, each with `line`/`col` where it starts |
| Emitters | JSON (stable key order), S-expression, canonical shell pretty-printer, node statistics |
| Diagnostics | `file:line:col: SyntaxError: message` on stderr, exit code 1; usage/I-O errors exit 2 |

## Compatibility matrix (honest coverage)

| Area | Status | Notes |
| --- | --- | --- |
| POSIX shell grammar (IEEE 1003.1 §2.10) | ✅ full | lists, and-or, pipelines, `!`, compound commands, function definitions, redirects, here-docs, `case` including the optional `(` before patterns and `;;&`/`;&` extensions |
| POSIX word expansions | ✅ syntax-level | parameter, command, arithmetic and backquote expansions are parsed into the AST; tilde expansion and field splitting are runtime concerns and stay literal text (`~/x` is a literal word) |
| Here-documents | ✅ | `<<`, `<<-` (tab stripping), quoted delimiters (`<<'EOF'`, `<<"EOF"`, `<<\EOF`), multiple docs on one line, pipes/redirects after the operator |
| Real-world differential check | ✅ | on this machine 118 shell scripts (`/usr/bin`, `/etc`, `/opt/homebrew/bin`, repo scripts) compare equal to `dash -n` accept/reject; 107 parse, 0 disagreements (tested) |
| Bash extensions accepted | ⚠️ parsed, not POSIX | `$'…'` ANSI-C quoting, `$"…"` (treated as a double-quoted string), `\|&`, `&>`, `&>>`, `<<<` here-strings, `${a[i]}` array subscripts, `${name:off:len}`, `${name/pat/repl}`, `${!prefix}`, `;&` / `;;&` case terminators |
| Bash extensions **not** supported | ❌ gap | `[[ … ]]`, `function name { }`, array assignments `a=(1 2)`, process substitution `<(...)`/`>(...)`, `(( … ))` standalone arithmetic commands (use `$((…))`), `coproc`, `select`, `time`, brace expansion `{a,b}`, `$(<file)`, `extglob`, here-doc inside `$(…)` combined with a `case … in a)` pattern on the same line |
| Here-document bodies | storage only | bodies are stored verbatim (and tagged quoted/unquoted); expansions inside bodies are not parsed into parts |
| AST positions | node start only | `line`/`col` of the construct; end positions and byte offsets are not recorded |
| `case` pattern ambiguity | limitation | while scanning `$(…)`, a `)` that closes a `case` pattern at paren depth 0 terminates the substitution early (documented shell-parser ambiguity) |
| Reads/Writes/frees (POSIX `declare`-style builtins) | n/a | builtins are ordinary words; the parser does not interpret commands |

## Modern C+

The parser is Modern C+ in the default compiler mode (no `--legacy-c`), built only on
the C+ SDK headers and the C standard library:

* **Arena** — every token, AST node, string copy and list lives in `ShellArena`, a
  class wrapping a `stdlib_arena` (`stdlib/arena.hp`). One `arena_reset()` rewinds it
  between parses (used by `--bench` and `--selftest`).
* **Slices** — tokens and word parts borrow `Slice {ptr, len}` views over the source
  buffer; only decoded literals and parameter names are copied into the arena.
* **Source text** — tokens keep the raw source text (quotes, escapes, expansions) and
  the word parser turns it into `Word` parts, so both raw tokens and structured parts
  are available.
* **Output** — JSON, S-expression and pretty-printed shell are assembled in an
  arena-backed `OutBuf`.
* **Lifetimes** — the arenas are created in `main` and released at exit; the library
  API (`cshell_try_parse`) is `setjmp`/`longjmp` guarded so a embedder receives an
  error struct instead of an aborted process.

## Build

Toolchain: the C+ compiler `c+` (v0.3.3-alpha). The SDK is expected on `PATH` or at
`~/.capy/work/cplus-sdk/bin`.

```sh
# macOS / Linux
./build.sh              # -> bin/cshell-parser and dist/cshell-parser-macos-arm64
./build.sh --debug      # debug build
# Windows (PowerShell; uses the Windows host build of c+)
./build.ps1             # -> bin/cshell-parser.exe
```

Only the C standard library (`stdio`, `stdlib`, `string`, `ctype`, `setjmp`, `time`)
is used, so the same sources build on each host C+ targets.

## Usage

```
cshell-parser [options] [file.sh | -]
  --json      emit the AST as JSON (default)
  --sexp      emit the AST as an S-expression
  --tokens    print the token stream (line:col KIND text)
  --pretty    pretty-print the parsed script in canonical shell syntax
  --stats     print token/node counts, tree depth and byte size
  --check     parse only: quiet on success, diagnostic on failure
  --bench N   parse the input N times in-process and print timings
  --selftest  run the built-in self tests
  -e CODE     parse CODE instead of a file
  -h --help   show this help
  --version   print the version
```

```sh
cshell-parser script.sh                # JSON AST on stdout
cshell-parser --pretty script.sh       # canonical shell
cshell-parser --sexp script.sh         # (script (list (simple ...)))
cshell-parser --tokens script.sh       # token stream
cat script.sh | cshell-parser --check  # stdin; silent on success
cshell-parser -e 'echo "$HOME" | wc -c' --stats
cshell-parser broken.sh                # broken.sh:2:12: SyntaxError: ...
```

Example JSON (one line per parse; keys ordered `type, line, col, ...`):

```json
{"type":"Script","line":1,"col":1,"commands":[{"type":"List","line":1,"col":1,
 "items":[{"type":"Pipeline","line":1,"col":1,"bang":false,"commands":[
   {"type":"Simple","line":1,"col":1,"assignments":[],
    "words":[{"type":"Word","line":1,"col":1,"parts":[{"type":"Literal","text":"echo"}]},
             {"type":"Word","line":1,"col":6,"parts":[{"type":"Literal","text":"hi"}]}],
    "redirs":[]}],"ops":[]}],"seps":["\n"]}]}
```

## Library

`src/cshell.hp` is the umbrella header. `cshell_try_parse(src, len, line, col)` returns
a `K_SCRIPT` node or `nullptr` with `g_err` (`line`, `col`, `msg`) set; `emit_json`,
`emit_sexp`, `emit_pretty` write to an `OutBuf`. See `examples/embed.cp`:

```sh
c+ build examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/embed
./bin/embed 'for f in *.c; do gcc "$f"; done'
```

```
top-level lists: 1, statements in first list: 1
first statement kind: 10
for-loop variable: f, word count: 1
for f in *.c; do
    gcc "$f"
done
```

## Tests

```sh
python3 -m pytest tests/cshell-parser -q     # or: python3 -m unittest discover -s tests/cshell-parser
```

52 tests in `tests/cshell-parser/test_cshell_parser.py`: CLI (help/version/usage errors,
stdin/file input), lexer, AST shape for every construct, golden JSON and golden pretty
output for eight grammar fixtures, pretty idempotence + AST stability, **end-to-end
execution equivalence** (the pretty-printed script is run under POSIX `dash` and must
produce the same stdout/stderr/exit code as the original for eight executable
fixtures), 24 negative syntax fixtures with exact line/column assertions (compared with
`dash -n`), differential check against `dash -n` on every script in the repository, and
the embed example built from source. See `tests/cshell-parser/README.md`.

## Benchmark

Measured on this Apple Silicon MacBook Pro (macOS 27.2.1, arm64) with the C+ 0.3.3-alpha
release build on a deterministic 328,037-byte POSIX shell corpus (12,762 lines,
81,847 AST nodes, 48,845 tokens). Full method and numbers in
[`benchmarks/cshell-parser/results.md`](../../benchmarks/cshell-parser/results.md).

| Measurement | Median | Notes |
| --- | ---: | --- |
| cshell-parser in-process lex + parse | **133.2 ms** (**2.3 MB/s**) | `--bench 25`, best of 3 |
| cshell-parser `--check` (cold process) | 281.2 ms | full parse + arena setup |
| cshell-parser `--json` (cold process) | 596.8 ms | parse + JSON emit |
| dash `-n` (syntax check baseline) | 62.1 ms | cshell-parser is **4.53x slower** |
| bash `-n` (syntax check baseline) | 34.6 ms | cshell-parser is **8.14x slower** |

`dash` and `bash` only syntax-check and build no AST, so this measures front-end
overhead, not equivalent work; on the same corpus cshell-parser produces a full
typed AST, and `--json`/`--pretty` additionally serialise it.

## Layout

```
apps/cshell-parser/
  src/cshell_core.hp     slices, arena, output buffer, diagnostics
  src/cshell_lexer.hp    tokens, here-doc table, validating lexer
  src/cshell_ast.hp      AST model, word-parts parser, arithmetic parser, grammar
  src/cshell_print.hp    JSON, S-expression, pretty-printer, statistics
  src/cshell.hp          umbrella header + parse API
  src/cshell_parser.cp   CLI + built-in self tests
  examples/embed.cp      library embedding example
  build.sh build.ps1 run.sh
  dist/cshell-parser-macos-arm64
```
