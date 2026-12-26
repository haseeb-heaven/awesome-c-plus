# cbash — a Bash-inspired shell in Modern C+

cbash is a fully working POSIX-flavoured, Bash-inspired shell written from
scratch in Modern C+ (`.cp` entry point plus `.hp` modules). It parses and runs
real shell scripts — arrays, brace expansion, arithmetic, `[[ ]]`, functions
with `local`, here-docs, process substitution, pipelines, traps and an
interactive line editor with tab completion and history — with no dependency on
Bash or a C shell library.

![cbash terminal session](../../docs/screenshots/cbash/session.png)

## Why C+

- The whole shell (lexer, recursive-descent parser, expander, executor and
  builtins) is ~12k lines of Modern C+ across seven headers, compiled in the
  compiler's **default safe mode** (`--default`, runtime safety checks on) —
  no `--legacy-c`, no `-Wno-*` escapes.
- Strings and containers use the C+ ownership style (`CbBuf`, `CbStrs`, explicit
  drop) so the interpreter stays free of raw pointer bookkeeping while still
  forking, dup2-ing and exec-ing like a real shell.
- As a benchmark, cbash matches or beats the macOS system bash on pure shell
  work and ships as a ~300 KB binary (one sixth of bash's size) — see
  [Benchmark](#benchmark).

## Build and run

Requires the C+ compiler (`c+` 0.4.0-alpha). Build from the repo root:

```sh
bash apps/cbash/build.sh --debug     # fast build   -> apps/cbash/bin/cbash
bash apps/cbash/build.sh --release   # optimised    -> apps/cbash/bin/cbash
                                     #              + apps/cbash/dist/cbash-macos-arm64
```

The build script looks for `c+` in `$CPLUS`, `~/.capy/work/cplus-sdk-0.4.0/bin/c+`
and on `PATH`. It uses `c+ build src/cbash.cp <mode> --default --no-werror
--sanitize=none -I src -o bin/cbash` so the shell is always compiled in Modern
C+ safe mode.

Run it:

```sh
apps/cbash/bin/cbash                    # interactive shell (line editing, history, completion)
apps/cbash/bin/cbash -c 'echo hello'    # one command
apps/cbash/bin/cbash script.sh a b c    # run a script file ($0=script, $1.. = args)
apps/cbash/bin/cbash -n script.sh       # syntax-check only
apps/cbash/bin/cbash --selftest         # built-in unit checks (47 assertions)
apps/cbash/bin/cbash --dump-ast -c 'a | b && c'
```

Options: `-c command`, `-i` force interactive, `-n`, `-e` (errexit), `-u`
(nounset), `-x` (xtrace), `-o pipefail`, `-s` (read stdin), `--norc`,
`--rcfile FILE`, `--dump-ast`, `--selftest`, `--version`, `-h/--help`.

### Windows

`build.ps1` builds `bin/cbash.exe` with the C+ Windows SDK; the source is
POSIX-only (it uses `fork`, `waitpid`, `pipe`, `dup2`, `termios`, `st_mtimespec`)
so a native Windows build is not supported — the script documents this and
exits with a clear message. Use WSL or a Linux/macOS host.

## Usage examples

```sh
# arrays (indexed and associative), slices, keys
nums=(5 3 9 1 7)
sorted=$(printf '%s\n' "${nums[@]}" | sort -n)
declare -A pop; pop[uk]=67; pop[fr]=68
for k in uk fr; do echo "$k=${pop[$k]}"; done

# arithmetic, loops, functions with local and recursion
fib() { local n=$1; if (( n < 2 )); then echo $n; return; fi
        local a=$(fib $((n-1))); local b=$(fib $((n-2))); echo $((a+b)); }
fib 10                      # 55

# [[ ]] conditionals with globs and regex, brace expansion
[[ "cbash 1.1.0" =~ ^cbash\ [0-9.]+$ ]] && echo "looks like a cbash version"
[[ $USER == h* ]] && echo "glob matched"
echo {a,b}{1..3}            # a1 a2 a3 b1 b2 b3

# pipelines, here-docs, process substitution, redirections
diff <(printf 'a\n') <(printf 'a\n') && echo same
while read -r line; do echo "L:$line"; done < <(printf 'x\ny\n')
cat <<'EOF'
literal $HOME stays
EOF

# traps, options, source, aliases
trap 'echo bye' EXIT; trap 'echo ERR' ERR; set -o pipefail
shopt -s expand_aliases; alias say='echo aliased'; say hi
```

## Interactive features

- Line editing: arrow keys, `Ctrl-A/E` (start/end), `Ctrl-K/U/W` (kill), `Ctrl-C`
  (cancel line), backspace; `PS1`/`PS2` expansion (`\u \h \w \W \$ \d \t` and
  `$(...)`); `PROMPT_COMMAND`.
- History: recalled with the up/down arrows, persisted to `~/.cbash_history`,
  `history` builtin.
- Completion: commands (builtins, functions, `PATH`), files, variables, and
  programmable completion via `complete -W`.
- `~/.cbashrc` (or `--rcfile FILE`) is sourced on startup; `--norc` skips it.

## Compatibility matrix

| Area | Supported | Notes / gaps |
| --- | --- | --- |
| Grammar | pipelines, `&&`/`||`, `;`, `&`, lists, `{}` groups, `( )` subshells, `if/elif/else/fi`, `for` (list and `(( ))` forms), `while`/`until`, `case` (`;;`, `;&`, `;;&`), functions (`name() {}` and `function name {}`), `[[ ]]`, `(( ))`, comments, line continuations | no `select`, no `{1..}` brace-in-for special cases beyond normal expansion |
| Quoting | `'...'`, `"..."`, `\`, `$'...'` ANSI-C strings, `$"..."` | — |
| Expansions | `$var`, `${var}`, `${#var}`, `${var:-word}` `:=` `:+` `:?` (with and without colon), `${var:off:len}` (negative offsets), `${var#pat}` `${var##pat}` `${var%pat}` `${var%%pat}`, `${var/pat/rep}` `${var//pat/rep}` `${var/#pat/rep}` `${var/%pat/rep}`, `${var^^}` `${var,,}` `${var^}`, `${!ref}`, `${!prefix*}`, `$@` `$*` `$#` `$?` `$$` `$!` `$0..$9`, `$(( ))`, `$( )`, backticks, `$RANDOM` | `$'...'` escapes are the common subset; `${var@Q}`-style transforms are rejected as bad substitution; `BASH_REMATCH` is not populated after `=~`; an unquoted `(` inside a `=~` regex is a syntax error (quote the regex) |
| Arrays | indexed `a=(...)`, `a+=()`, `a[i]=v`, `a[i]+=v`, `${a[i]}`, `${a[@]}`, `${a[*]}`, `${#a[@]}`, `${!a[@]}`, slices `${a[@]:1:3}`, negative index, associative `declare -A` with quoted or expanded keys | sparse array display skips holes like bash, but `${#a[@]}` counts the highest index + 1 (bash counts set elements); `declare -a x=(...)` literal form is not accepted — write `x=(...)` |
| Arithmetic | `$(( ))`, `(( ))`, `let`, precedence, `**`, `%`, bitwise, comparisons, `&&`/`||`, `?:`, `++`/`--`, `+=` etc., hex/octal/`base#n`, variable-as-expression | division by zero is a runtime error (exit 1) |
| Conditionals | `[[ ... ]]` with `==`/`!=` globs, `=~` regex, `-eq -ne -lt -le -gt -ge`, `&&`/`||`/`!`/`( )`, `-f -d -e -r -w -x -s -z -n -v`; plain `test`/`[` builtin | file tests are the common set |
| Expansions/globs | `*`, `?`, `[a-z]`, `{a,b}`, `{1..5}`, `{1..10..2}`, `{a..d}`, nested braces, `nullglob`, `dotglob` | no `extglob` (`?(...)`, `*(...)`, `+(...)`, `@(...)`, `!(...)`), no `globstar` (`**/`) |
| I/O redirection | `<`, `>`, `>>`, `<>`, `>|`, `2>`, `n>&m`, `>&2`, `&>`, `&>>`, here-strings `<<<`, here-docs `<<EOF`/`<<'EOF'`/`<<-`, process substitution `<(...)` `>(...)` | `exec {fd}>file` variable fd syntax is not supported |
| Pipelines | `|`, `|&`, multi-stage, `pipefail`, `!` negation, background `&` jobs, `$!`, `jobs`, `wait` | no full job control: `fg` waits for the last background job, `bg` has no suspended jobs to resume, no `%n` job specs, no stopped (`SIGTSTP`) job tracking |
| Traps/signals | `EXIT`, `ERR`, `DEBUG`, `INT`, `TERM`, `USR1`, `USR2`, `HUP`, `ALRM`, `trap -p`, `trap - SIG` | `trap -l` does not print the full signal table |
| Options | `set -e`, `-u`, `-x`, `-o pipefail`, `-n`, `$-`, `shopt -s nullglob`, `dotglob`, `expand_aliases`, `nocasematch` | `+e/+u/+x` toggling is partial; `set -o` combination listing is minimal; no `globstar` option |
| Builtins | `: true false echo printf read test [ cd pwd export readonly unset local declare typeset set shift eval source . exec trap jobs wait fg bg kill pushd popd dirs let mapfile readarray getopts complete compgen shopt history alias unalias type command builtin help umask times hash exit return break continue` | no `time`, `ulimit`, `bind`, `hash -r` cache management, `caller` |
| Interactive | line editor (emacs keys), history + `~/.cbash_history`, tab completion (commands/files/variables/`complete -W`), `PS1`/`PS2`/`PROMPT_COMMAND`, `~/.cbashrc`, `Ctrl-C` | no default readline `vi` mode, no menu completion |
| Platform | macOS arm64 (verified), Linux (POSIX APIs; `build.sh` selects the dist name), Windows: unsupported (documented in `build.ps1`) | POSIX-only by design (`fork`, `waitpid`, `pipe`, `dup2`, `termios`, `kill`, `struct stat`); a native Windows build is not possible |

## Tests

```sh
python3 -m pytest tests/cbash -q          # 222 end-to-end tests
python3 tests/cbash/test_cbash.py         # same suite, unittest runner
```

The suite builds `apps/cbash/bin/cbash` if missing and runs:

- `--selftest` (47 built-in unit checks: parser, arithmetic, expansion),
- ~200 end-to-end CLI tests (`-c`, script files, stdin) covering quoting,
  variables, parameter expansion, arrays, brace expansion, arithmetic,
  conditionals, functions, `printf`/`read`, here-docs, command/process
  substitution, pipelines and redirections, control flow, globbing, traps and
  options, builtins, a script corpus and negative/error cases,
- 17 interactive tests driven through a real pty (prompt expansion, PS2
  continuation, history recall + history file, tab completion, programmable
  completion, line editing keys, Ctrl-C).

Partial runs: `python3 -m pytest tests/cbash -q -k "arrays or arithmetic"`.
The repo-wide runners discover it automatically via `scripts/test-all.sh cbash`
and `scripts/bench-all.sh cbash`.

## Benchmark

Against the macOS system bash (3.2.57) on an Apple M2 MacBook Pro, release
build. Outputs are SHA-256 checked to be identical before timing; numbers are
medians of 7 process runs. Full table and method:
[benchmarks/cbash/results.md](../../benchmarks/cbash/results.md).

| Workload | bash | cbash | cbash / bash |
| --- | ---: | ---: | ---: |
| startup | 9.57 ms | 9.77 ms | 1.02x |
| arith-loop (20k `(( ))`) | 134.98 ms | 88.83 ms | 0.66x |
| string-ops (4k `${v#..}`/`${v%..}`/`${v/a/b}`) | 52.51 ms | 53.53 ms | 1.02x |
| functions-arrays (500 `$()` calls + array appends) | 1039.64 ms | 779.77 ms | 0.75x |
| builtin-printf (3k calls) | 32.19 ms | 33.75 ms | 1.05x |
| external-pipe (`seq \| grep \| wc`) | 16.83 ms | 30.71 ms | 1.82x slower |

| Binary | Bytes |
| --- | ---: |
| `/bin/bash` (macOS 3.2.57) | 1,961,872 |
| C+ `cbash` release | 305,368 (0.16x) |

Peak RSS is 1.8–2.3 MiB, below bash's 2.2–2.4 MiB on every workload. The one
place cbash is slower is pipeline startup: it `fork()`s each stage instead of
using `vfork()`.

## Source layout

```
apps/cbash/
  src/cbash.cp        entry point: CLI, --selftest harness, --dump-ast
  src/cb_core.hp      shell state, variables, buffers/string lists, pattern matching
  src/cb_ast.hp       lexer + parser (AST), heredoc capture, incomplete-input detection
  src/cb_arith.hp     arithmetic evaluator (( ))
  src/cb_expand.hp    word/parameter/command/process expansion, globbing
  src/cb_exec.hp      executor: pipelines, redirections, functions, traps, jobs, cmdsubst
  src/cb_builtins.hp  builtins and the `test`/`[[ ]]` operators
  src/cb_line.hp      interactive line editor, completion, history, prompts
  build.sh            build script (macOS/Linux)
  build.ps1           Windows build script (documented unsupported)
  dist/               release binaries (c/bash-macos-arm64)
```
