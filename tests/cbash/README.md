# cbash tests

End-to-end tests for the C+ `cbash` — a Bash-inspired shell written in
Modern C+.

```sh
python3 -m pytest tests/cbash -q
# or directly with the unittest runner:
python3 tests/cbash/test_cbash.py
```

`test_cbash.py` builds `apps/cbash/bin/cbash` with `apps/cbash/build.sh --debug`
if the binary is missing, then runs the whole suite:

- **TestCli** — `--help`, `--version`, `--selftest` (47 built-in unit checks),
  `--dump-ast`, `-c`, script files with arguments, stdin scripts, exit codes,
  invalid options, missing scripts, parse errors, `-n`.
- **Behaviour suites** — quoting, variables and `export`, parameter expansion,
  indexed and associative arrays, brace expansion, arithmetic, `[[ ]]` and
  `test`, functions with `local` and recursion, `printf`/`read`, here-strings,
  here-docs and process substitution, pipelines and redirections, control flow,
  globbing, traps and shell options, builtins, negative/error cases, and a
  script corpus (fizzbuzz, sorting, word counting, function library, recursive
  fibonacci, associative word lookup, script file execution).
- **TestInteractive** — drives the real binary through a pty: prompt expansion
  (`\u \W \$` and `$(cmd)`), `PROMPT_COMMAND`, `PS2` continuation, history
  recall + `~/.cbash_history` persistence, tab completion of commands/files/
  variables and `complete -W`, emacs line-editing keys, `Ctrl-C` line cancel and
  the `history` builtin.

Each test that runs a shell script compares against the behaviour of bash on
macOS; the suite is self-contained (no network, no external test data) and uses
temporary directories only.

The supported feature surface and known gaps are listed in
[apps/cbash/README.md](../../apps/cbash/README.md).
