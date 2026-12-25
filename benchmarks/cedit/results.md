# cedit benchmark results

`python3 benchmarks/cedit/bench.py` measures the headless `--export` path
(markdown parsing, rendering and HTML serialisation) over a 160-block
document. Run it on this machine to record fresh numbers.

The c-plus repository recorded the editor's correctness evidence in
`app/cedit/tests/run_tests.sh` (83 core checks, 38 GUI checks); those suites
moved to `tests/cedit/` unchanged.
