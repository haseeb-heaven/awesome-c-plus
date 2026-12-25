# mu tests

End-to-end, offline tests for `ai-agents/mu`.

```sh
# build first (or use the release binary in dist/mu/)
sh ai-agents/mu/build.sh
python3 tests/mu/test_mu.py -v
```

- Tests use the binary at `ai-agents/mu/bin/mu` if present, otherwise
  `dist/mu/mu-macos-arm64`.
- No network: the suite starts a local OpenAI-compatible SSE server on
  `127.0.0.1:0` (chunked and content-length responses, plus a 401 error mode)
  and drives the real binary against it with `MU_BASE_URL`, `MU_API_KEY`,
  `MU_MODEL` and `MU_HISTORY` pointing at a temp directory.
- `--mock` tests exercise the embedded SSE source without any socket.
- 20 tests, standard library `unittest` only.
