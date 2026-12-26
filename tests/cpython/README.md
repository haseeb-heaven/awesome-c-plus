# cpython tests

```sh
python3 -m pytest tests/cpython -q
```

The suite builds `apps/cpython/bin/cpython` through `build.sh` if
the binary is missing, then runs the binary end-to-end.

* `test_cpython.py` — 47 tests: JSON AST shape, S-expressions, token mode, stdin
  and `-e`, the error corpus (each file must report the right `line:col`), and a
  structural comparison against CPython 3.15's `ast.parse` (node-type histogram and
  every function/class name + line number).
* `corpus/` — hand-written Python files covering statements, expressions, classes,
  functions, comprehensions and `match`, plus `corpus/errors/` with deliberately broken
  files.
* `corpus/sample_1000.py` — the ~790-line generated sample used by the benchmark; rebuild
  it with `python3 tests/cpython/gen_sample.py tests/cpython/corpus/sample_1000.py`.

No network access is required.
