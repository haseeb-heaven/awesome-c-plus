# python-parser tests

```sh
python3 -m pytest tests/python-parser -q
```

The suite builds `compilers-infra/python-parser/bin/python-parser` through `build.sh` if
the binary is missing, then runs the binary end-to-end.

* `test_python_parser.py` — 39 tests: JSON AST shape, S-expressions, token mode, stdin
  and `-e`, the error corpus (each file must report the right `line:col`), and a
  structural comparison against CPython 3.15's `ast.parse` (node-type histogram and
  every function/class name + line number).
* `corpus/` — hand-written Python files covering statements, expressions, classes,
  functions, comprehensions and `match`, plus `corpus/errors/` with deliberately broken
  files.
* `corpus/sample_1000.py` — the ~790-line generated sample used by the benchmark; rebuild
  it with `python3 tests/python-parser/gen_sample.py tests/python-parser/corpus/sample_1000.py`.

No network access is required.
