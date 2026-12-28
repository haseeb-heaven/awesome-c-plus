# tests/cplus-browser-agent

End-to-end tests for `apps/cplus-browser-agent` (the Modern C+ port of
context-dot-dev/blood-browser).

## Run

```bash
python3 -m pytest tests/cplus-browser-agent -q
# or through the showcase harness:
scripts/test-all.sh cplus-browser-agent
```

Zero external network: every fixture is local, and golden capture serves the
fixtures from a loopback HTTP server on `127.0.0.1:17443`.

## Layout

- `test_cplus_browser_agent.py` — CLI contract tests (help, version, doctor,
  selftest, Wave 1 command output for html/text/links/metadata/markdown/
  tables/extract/screenshot, honest "not implemented yet" exit codes for
  Wave 2+ commands), frozen header checks, and golden manifest integrity.
- `test_screenshot.py` — pixel-level screenshot tests: decoded PNGs must paint
  red backgrounds and dark text ink, and each fixture page's screenshot must
  match the committed golden's dimensions and painted-area shape over the
  loopback server (a white-only regression fails).
- `fixtures/pages/` — six offline HTML fixture pages.
- `fixtures/assets/` — shared stylesheet and a 16×16 PNG.
- `fixtures/extract-spec.json` — selector-spec used for golden `extract`.
- `fixtures/golden/` — committed golden outputs captured from the upstream
  `blood-browser` v0.1.1 release binary, one folder per page:
  `dom.html`, `text.txt`, `links.json`, `meta.json`, `md.md`, `tables.csv`,
  `extract.json`, `shot.png` (640×500), plus `manifest.json`.
- `tools/capture_goldens.py` — regenerates the goldens from the upstream
  binary.

## Regenerating goldens

The upstream binary is **not** needed to run the tests (goldens are
committed). To refresh them:

```bash
# install once (macOS arm64)
mkdir -p ~/.capy/work/blood-browser-bin
gh release download v0.1.1 -R context-dot-dev/blood-browser \
  -p 'blood-browser-macos-arm64.gz' -O ~/.capy/work/blood-browser-bin/
gunzip -kf ~/.capy/work/blood-browser-bin/blood-browser-macos-arm64.gz
chmod +x ~/.capy/work/blood-browser-bin/blood-browser-macos-arm64

python3 tests/cplus-browser-agent/tools/capture_goldens.py
```

The manifest records the upstream repo, release tag and commit, the binary
sha256, the release asset sha256, the common flags
(`--no-javascript --clock-ms 0 --seed cplus-browser-agent`), the viewport
(`640x500`) and each command line. `docs/plans/blood-browser-port.md` pinned
commit `7930f96`, while the published `v0.1.1` tag resolves to `e10f752`;
the manifest records both and the goldens were captured with the published
v0.1.1 release binary.
