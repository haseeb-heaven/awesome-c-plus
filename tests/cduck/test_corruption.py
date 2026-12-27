"""Corruption, invalid-UTF-8 and large-input tests for cduck.

Complements test_cduck.py by mutating Parquet files deterministically,
feeding binary CSV data through the JSON/NDJSON writers and aggregating a
larger CSV file.
"""
import json
import os
import random
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cduck" / "bin" / "cduck"
FIX = Path(__file__).resolve().parent / "fixtures"


def run(*args, timeout=60):
    return subprocess.run([str(BIN), *map(str, args)], capture_output=True,
                          text=True, timeout=timeout)


def run_bytes(*args, timeout=60):
    return subprocess.run([str(BIN), *map(str, args)], capture_output=True,
                          timeout=timeout)


def test_json_output_is_valid_utf8_for_binary_csv_data(tmp_path):
    csv_path = tmp_path / "bin.csv"
    csv_path.write_bytes(b"a,b\n1,\x00\xff\xfe\n2,ok\n")
    for fmt in ("json", "ndjson"):
        p = run_bytes("-F", fmt, f"SELECT * FROM '{csv_path}'")
        assert p.returncode == 0, p.stderr
        text = p.stdout.decode("utf-8")  # must be valid UTF-8
        if fmt == "json":
            rows = json.loads(text)
        else:
            rows = [json.loads(line) for line in text.splitlines() if line.strip()]
        assert rows[0]["b"] == "\x00\u00ff\u00fe", rows
        assert rows[1]["b"] == "ok"


def test_valid_utf8_passes_through_json_unchanged(tmp_path):
    csv_path = tmp_path / "u.csv"
    csv_path.write_text("name\nCafé λ ✓\n", encoding="utf-8")
    p = run_bytes("-F", "json", f"SELECT * FROM '{csv_path}'")
    assert p.returncode == 0, p.stderr
    rows = json.loads(p.stdout.decode("utf-8"))
    assert rows == [{"name": "Café λ ✓"}]


def test_parquet_truncated_at_many_offsets_fails_cleanly(tmp_path):
    src = (FIX / "employees.parquet").read_bytes()
    assert len(src) > 1000
    cuts = [0, 1, 4, 8, 16, 64, 512, len(src) // 2, len(src) - 12, len(src) - 4, len(src) - 1]
    for cut in cuts:
        p = tmp_path / f"cut{cut}.parquet"
        p.write_bytes(src[:cut])
        r = run(f"SELECT count(*) FROM '{p}'")
        assert r.returncode == 1, (cut, r.returncode, r.stderr)
        assert "parquet" in r.stderr.lower(), (cut, r.stderr)


def test_seeded_parquet_mutation_never_crashes(tmp_path):
    src = (FIX / "employees.parquet").read_bytes()
    rng = random.Random(20261227)
    path = tmp_path / "mut.parquet"
    for i in range(30):
        data = bytearray(src)
        for _ in range(rng.randint(1, 3)):
            data[rng.randrange(len(data))] = rng.randrange(256)
        path.write_bytes(bytes(data))
        r = run(f"SELECT count(*) FROM '{path}'")
        assert r.returncode in (0, 1), (i, r.returncode, r.stderr[:200])


def test_large_csv_group_by_matches_python(tmp_path):
    csv_path = tmp_path / "big.csv"
    n = 100000
    with open(csv_path, "w") as f:
        f.write("id,grp,val\n")
        for i in range(n):
            f.write("%d,g%d,%d\n" % (i, i % 10, i * 3))
    p = run(f"SELECT grp, count(*), sum(val) FROM '{csv_path}' GROUP BY grp ORDER BY grp")
    assert p.returncode == 0, p.stderr
    got = {}
    for line in p.stdout.splitlines():
        if "|" in line and "grp" not in line and not line.startswith("---") and not line.startswith("+--"):
            parts = [c.strip() for c in line.strip("|").split("|")]
            if parts[0].startswith("g"):
                got[parts[0]] = (int(parts[1]), int(parts[2]))
    assert len(got) == 10
    for g in range(10):
        ids = range(g, n, 10)
        assert got["g%d" % g] == (len(ids), sum(i * 3 for i in ids)), g


def test_csv_quoted_newlines_and_commas_roundtrip(tmp_path):
    csv_path = tmp_path / "q.csv"
    csv_path.write_text('id,text\n1,"line1\nline2, with comma"\n2,"quote ""inside"""\n', encoding="utf-8")
    p = run(f"SELECT id, text FROM '{csv_path}' ORDER BY id")
    assert p.returncode == 0, p.stderr
    assert "line1\nline2, with comma" in p.stdout or "line1\\nline2, with comma" in p.stdout
    out = run("-F", "json", f"SELECT id, text FROM '{csv_path}' ORDER BY id")
    rows = json.loads(out.stdout)
    assert rows[0]["text"] == "line1\nline2, with comma"
    assert rows[1]["text"] == 'quote "inside"'


def test_group_by_with_nulls_and_empty_csv(tmp_path):
    empty = tmp_path / "empty.csv"
    empty.write_text("a,b\n")
    p = run(f"SELECT count(*) FROM '{empty}'")
    assert p.returncode == 0, p.stderr
    assert "0" in p.stdout
    one = tmp_path / "one.csv"
    one.write_text('a,b\n1,""\n2,\n', encoding="utf-8")
    p = run("-F", "json", f"SELECT a FROM '{one}' WHERE b IS NULL OR b = '' ORDER BY a")
    assert p.returncode == 0, p.stderr
    assert len(json.loads(p.stdout)) == 2
