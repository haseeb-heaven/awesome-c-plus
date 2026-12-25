# Worked example — slugify (Python → C+)

| File | Role |
| --- | --- |
| `slugify.py` | Original Python function |
| `slugify.cp` | C+ port: `class Slug` owns its buffer and frees it in `drop()`; inputs and results are `Slice` views (pointer + length); stdio line loop for the harness protocol |
| `cases.json` | 16 differential-test cases (empty, punctuation-only, unicode, repeated dashes, numbers, mixed case, tabs, trailing dashes) |
| `build.sh` | `c+ build slugify.cp --release -o ../../bin/slugify-port` (full safe mode, no warnings) |

Run the differential test from the repository root:

```sh
sh ai-agents/cplus-anything/examples/slugify/build.sh
python3 ai-agents/cplus-anything/scripts/difftest.py \
  --python ai-agents/cplus-anything/examples/slugify/slugify.py --function slugify \
  --cplus-src ai-agents/cplus-anything/examples/slugify/slugify.cp \
  --cases ai-agents/cplus-anything/examples/slugify/cases.json
```

Result on this machine: **16 cases · 16 passed · 0 failed**.
