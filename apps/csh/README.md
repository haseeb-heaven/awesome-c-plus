# csh — a POSIX-compatible shell in Modern C+

`csh` is a complete, working command shell written in Modern C+ (C+ 0.3.3-alpha,
default safe mode, `.cp` + `.hp` sources). It parses and runs POSIX shell
scripts, supports interactive line editing with history and tab completion, and
implements real job control (foreground/background process groups, `Ctrl-Z`,
`jobs`, `fg`, `bg`, `wait`).

The shell is built around a reusable parser and AST: a quote-aware lexer with
here-document collection, a recursive-descent parser for the full POSIX shell
grammar, an expansion engine (parameters, command substitution, arithmetic,
IFS field splitting, globbing), and an executor with pipelines, redirections
and process-group job control.

![csh interactive session](../../docs/screenshots/csh/session.png)

## Why C+

C+ keeps the direct POSIX syscall surface (`fork`, `execv`, `pipe`, `dup2`,
`waitpid`, `tcsetpgrp`, `termios`) while giving the shell C+'s default safe mode
and `.cp`/`.hp` source layout. The shell needs no external libraries: it is one
statically laid out program built with `c+ build`.

## Architecture

| File | Role |
| --- | --- |
| `src/csh_base.hp` | Portable includes, string buffers, string vectors, shell state (variables, functions, jobs) |
| `src/csh_lex.hp` | Tokenizer: raw words (quotes preserved), operators, IO numbers, here-document bodies, alias expansion, source stack |
| `src/csh_parse.hp` | AST node types and recursive-descent parser for the POSIX shell grammar |
| `src/csh_var.hp` | Variable table, export, locals, positional parameters, functions, aliases, options |
| `src/csh_expand.hp` | Word expansion: tilde, parameter operators, command substitution, arithmetic, IFS splitting, globbing |
| `src/csh_exec.hp` | Executor: lists, `&&`/`||`, pipelines, redirections, subshells, control flow, functions, job table |
| `src/csh_builtin.hp` | Builtins: `cd`, `echo`, `printf`, `export`, `read`, `test`/`[`, `exit`, `eval`, `set`, and more |
| `src/csh_line.hp` | Interactive line editor: raw-mode editing, history, filename/command completion, prompt expansion |
| `src/csh_main.cp` | CLI, script execution, REPL and `--selftest` |

The parser is deliberately independent of the executor: `parse_next_command`
returns an AST that can be reused (for example by other C+ shells or a shell
parser library) and the executor only walks the AST.

## Features

- **Grammar**: simple commands, assignments, redirections, pipelines (with `!`),
  `&&` / `||` lists, `;` and `&` separators, `( subshell )`, `{ group; }`,
  `if`/`elif`/`else`/`fi`, `for ... in ... do ... done`, `while`, `until`,
  `case ... esac` (with `|` alternatives and `(pattern)` form), function
  definitions, newline-aware compound commands.
- **Quoting**: single quotes, double quotes, backslash escapes, quote removal.
- **Word expansion**: `$name`, `${name}`, positional and special parameters
  (`$?`, `$$`, `$!`, `$#`, `$0`–`$9`, `$@`, `$*`, `$-`), `${#name}`,
  `${name:-word}`, `${name-word}`, `${name:=word}`, `${name=word}`,
  `${name:?word}`, `${name?word}`, `${name:+word}`, `${name+word}`,
  `${name#pat}`, `${name##pat}`, `${name%pat}`, `${name%%pat}`, command
  substitution `$(...)` and backticks, arithmetic `$((...))` (integer
  precedence, assignment operators, `++`/`--`, ternary, logical/bitwise),
  tilde expansion, IFS field splitting, pathname expansion (`*`, `?`,
  `[a-z]`, `[!a]`, literal fallback when nothing matches, hidden-file rules).
- **Redirections**: `<`, `>`, `>>`, `>|`, `<>`, `2>`, `2>&1`, `<&`, `>&-`,
  `&>`, `&>>`, here-documents `<<` and `<<-` (quoted delimiters suppress
  expansion), plus `set -C` noclobber.
- **Variables**: shell variables, `export`, `unset`, `readonly`, `local`
  scopes in functions, `+=` append, prefix assignments for external commands.
- **Builtins**: `:`, `.`/`source`, `alias`/`unalias` (with lexer-level alias
  expansion), `bg`, `break`, `cd` (with `CDPATH`, `-`, `OLDPWD`), `command`,
  `continue`, `echo`, `eval`, `exec`, `exit`, `export`, `false`, `fg`, `jobs`,
  `kill`, `local`, `printf`, `pwd`, `read`, `readonly`, `return`, `set`,
  `shift`, `test`/`[`, `times`, `true`, `type`, `umask`, `unset`, `wait`.
- **Functions**: arguments in `$1..$n`, `return`, recursion, local variables.
- **Options**: `-c`, `-s`, `-i`, `-e` (errexit), `-u` (nounset), `-x` (xtrace),
  `-n` (noexec), `-f` (noglob), `-C` (noclobber), `-a` (allexport), plus
  `set -o` names.
- **Job control**: process groups per foreground pipeline, `Ctrl-Z` stops,
  `jobs` (Running/Stopped), `fg`, `bg`, `%n`/`%%`/`%+`/`%-` job specs, `wait`,
  terminal ownership hand-off and termios save/restore.
- **Interactive line editing**: cursor movement (arrows, Home/End, Ctrl-A/E/B/F),
  backspace/delete, Ctrl-U/Ctrl-K/Ctrl-W, Ctrl-L clear, Ctrl-C cancel,
  Ctrl-D EOF, Up/Down history with persistence (`~/.csh_history` or
  `$HISTFILE`), Tab completion for commands/builtins/functions and paths,
  multi-line continuation with `PS2`, prompt escapes (`\u \h \H \w \$ \n \t`).
- **Scripts**: `#!/usr/bin/env csh` shebang, `$0`, positional arguments,
  `--help`, `--version`, `--selftest`.

## Compatibility matrix (honest gaps)

| Area | Status | Notes |
| --- | --- | --- |
| Quoting, expansion, IFS splitting, globbing | ✅ Full | Matches `/bin/sh` on the fixture suite |
| Parameter expansion (`:-`, `:=`, `:?`, `:+`, `#`, `##`, `%`, `%%`, length) | ✅ Full | `${x:offset:len}` (Bash substring) is not supported → `bad substitution` |
| Arithmetic `$((...))` | ✅ Full (POSIX integer set) | `**` exponentiation is not supported |
| Pipelines / `&&` / `||` / `!` / lists | ✅ Full | Pipeline stages run in forked children |
| Redirections and here-documents | ✅ Full | `{fd}>file` automatic fd allocation is not supported |
| Functions, loops, `case`, `if`, groups, subshells | ✅ Full | |
| Job control (fg/bg/jobs, Ctrl-Z, process groups) | ✅ Full | Interactive TTY sessions only |
| Interactive line editing, history, completion | ✅ Full | Emacs-style keys listed above; no vi mode |
| Alias expansion | ✅ Full | Lexer-level, next-command-scope like POSIX shells |
| `trap` | ⚠️ Gap | Listed by `type`; setting a trap prints "not supported" and returns 1 (no trap action listing) |
| `getopts` | ❌ Not implemented | Not in the builtin table; scripts using `getopts` fail with command not found |
| `hash`, `fc`, `ulimit`, `type -a`, `pushd`/`popd`/`dirs` | ❌ Not implemented | |
| `[[ ... ]]`, arrays, `select`, `;&` / `;;&`, `$'...'` ANSI-C quotes, process substitution `<(...)` | ❌ Not implemented | Bash extensions outside POSIX |
| `read -t` timeout, `read -s` silent | ⚠️ Partial | `read -r`, `read -p` work; `-s` is accepted without echo control; `-t` is not supported |
| `cd -L` logical path tracking | ⚠️ Partial | `PWD` is updated from `getcwd(3)` (physical path) |
| `set -o vi` / command-line editing modes | ❌ Not implemented | Only the built-in Emacs-style editor |
| Signal handling beyond job control | ⚠️ Partial | Shell ignores `SIGINT`/`SIGQUIT`/`SIGTSTP`; foreground children get default handlers and terminal-generated signals |
| Windows native build | ❌ Not supported | POSIX process model; run under WSL (`build.ps1` exits with the instruction) |

## Build

Requires C+ 0.3.3-alpha (`c+` on `PATH`, or set `CPLUS=/path/to/c+`).

```sh
# macOS / Apple Silicon
./build.sh --release        # -> bin/csh and dist/csh-macos-arm64

# Linux (C+ compiler must be installed)
./build.sh --release

# manual
c+ build src/csh_main.cp --release --default --no-werror --sanitize=none -I src -o bin/csh
```

The compiler resolves `csh` via `CPLUS` or the bundled SDK path
`~/.capy/work/cplus-sdk/bin/c+`.

### Windows

`csh` needs POSIX `fork`/`execv`/`waitpid`, process groups, signals and
`termios`, so it is not supported natively on Windows. Run it under WSL:

```sh
wsl bash apps/csh/build.sh --release
```

`build.ps1` exits non-zero with the same message.

## Usage

```sh
csh                                  # interactive shell
csh script.sh arg1 arg2              # run a script
csh -c 'echo "hello $((6*7))"'       # run a command string
csh -s arg1 arg2 < script.sh         # read commands from stdin
csh --help | --version | --selftest
```

Script with a shebang:

```sh
#!/usr/bin/env csh
for f in *.txt; do
  printf '%s: %s lines\n' "$f" "$(wc -l < "$f" | tr -d ' ')"
done
```

Interactive examples:

```text
$ x=hello; echo "$x world" 'literal $x' ${unset:-default} $((6*7))
hello world literal $x default 42
$ greet() { local who="$1"; echo "hello, $who ($# args)"; }; greet csh shell
hello, csh (2 args)
$ sleep 1 &
$ jobs
[1] + Running                sleep 1
$ wait; echo "status=$?"
status=0
```

## Tests

End-to-end tests live in `tests/csh/` (Python `unittest`, run with `pytest`
or directly). They cover the CLI, expansion, globbing, pipelines/redirections,
here-documents, variables, builtins, control flow, functions, exit codes,
negative/syntax-error cases, POSIX fixture scripts compared against `/bin/sh`,
and pty-driven interactive sessions (line editing, history, completion,
continuation, job control).

```sh
python3 -m pytest tests/csh/test_csh.py -q      # 141 tests
scripts/test-all.sh csh
./apps/csh/bin/csh --selftest                   # 39 in-process unit checks
```

## Benchmarks

Measured with `python3 benchmarks/csh/bench.py` on this Apple Silicon MacBook
Pro (arm64, macOS 27.2.1, C+ 0.3.3-alpha release build). Full methodology and
run-to-run range are in [benchmarks/csh/results.md](../../benchmarks/csh/results.md).

| Workload | csh | /bin/sh (bash 3.2) | bash |
| --- | ---: | ---: | ---: |
| Startup (`-c true`), median | 2.9 ms | 5.0 ms | 2.4 ms |
| `while` loop × 20,000 | 44.0 ms | 85.7 ms | 84.7 ms |
| `for` loop × 20,000 | 30.9 ms | 30.5 ms | 28.7 ms |
| 5,000 function calls | 23.7 ms | 32.5 ms | 29.4 ms |
| Arithmetic loop × 20,000 | 49.7 ms | 125.0 ms | 105.4 ms |
| 200 command substitutions | 129.0 ms | 140.4 ms | 139.6 ms |
| 200 pipelines (`echo | cat`) | 524.0 ms | 557.3 ms | 633.1 ms |
| Parse-only, 5,000-line script (`-n`) | 6.9 ms | 107.7 ms | 116.6 ms |

Pipeline timings vary with machine load — one earlier session measured csh at
1021 ms vs 502 ms for `/bin/sh` (2.0x slower); the latest two sessions put csh
at or below `/bin/sh`. The loop/arithmetic/parse gaps are consistent.

## Limitations

See the compatibility matrix above. The most visible gaps for real-world POSIX
scripts are `getopts`, `trap` actions, and Bash extensions (`[[ ]]`, arrays,
`$'...'`, process substitution). `trap` is intentionally minimal and reported
as an error instead of silently doing nothing.
