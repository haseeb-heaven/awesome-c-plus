# cplus-anything tests

End-to-end tests for `ai-agents/cplus-anything`.

```sh
sh ai-agents/cplus-anything/build.sh
python3 tests/cplus-anything/test_cplus_anything.py -v
```

- Uses the checker at `ai-agents/cplus-anything/bin/cplus-anything` if present,
  otherwise `dist/cplus-anything/cplus-anything-macos-arm64`.
- The checker tests write small fixture files to a temp directory for every
  supported language (Python, JS, TS, Ruby, Go, Rust, C) and assert the exact
  rule ids, line numbers, severities, formats and exit codes.
- The differential-harness tests run `scripts/difftest.py` on the worked
  slugify example (needs the `c+` compiler for the build+run case) and use
  `/bin/cat` as a deliberately wrong port to prove mismatches are caught.
- 20 tests, standard library `unittest` only, no network.
