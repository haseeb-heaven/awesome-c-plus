"""End-to-end tests for cleveldb (LSM-tree ordered key-value database).

Run with pytest (``python3 -m pytest tests/cleveldb -q``) or unittest
(``python3 -m unittest discover -s tests/cleveldb -p 'test_*.py'``).
The suite builds the binary through apps/cleveldb/build.sh when it is missing
or older than the sources, then exercises the real CLI end to end.
"""
import json
import os
import random
import shutil
import signal
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cleveldb"
BIN = PROJECT / "bin" / "cleveldb"
SRC = PROJECT / "src"


def ensure_binary():
    need = not BIN.exists()
    if not need:
        bin_mtime = BIN.stat().st_mtime
        for p in SRC.glob("cldb.*"):
            if p.stat().st_mtime > bin_mtime:
                need = True
                break
    if need:
        env = dict(os.environ)
        sdk = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin")
        env["PATH"] = sdk + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=str(PROJECT))


def run(args, input_bytes=None, timeout=120):
    return subprocess.run(
        [str(BIN)] + [str(a) for a in args],
        input=input_bytes,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
    )


def run_text(args, input_bytes=None, timeout=120):
    p = run(args, input_bytes=input_bytes, timeout=timeout)
    return p.returncode, p.stdout.decode("utf-8", "replace"), p.stderr.decode("utf-8", "replace")


def unescape(token):
    out = bytearray()
    i = 0
    while i < len(token):
        c = token[i]
        if c != "\\":
            out.extend(c.encode("latin-1"))
            i += 1
            continue
        i += 1
        e = token[i]
        if e == "n":
            out.append(10)
        elif e == "r":
            out.append(13)
        elif e == "t":
            out.append(9)
        elif e == "\\":
            out.append(92)
        elif e == "x":
            out.append(int(token[i + 1:i + 3], 16))
            i += 2
        else:
            raise ValueError("bad escape " + token)
        i += 1
    return bytes(out).decode("latin-1")


def parse_export(text):
    items = {}
    order = []
    for line in text.splitlines():
        if not line.strip():
            continue
        kind, rest = line.split(" ", 1)
        assert kind == "put", line
        key_tok, _, val_tok = rest.partition(" ")
        key = unescape(key_tok)
        val = unescape(val_tok) if val_tok else ""
        if key not in items:
            order.append(key)
        items[key] = val
    return items, order


def scan_lines(text):
    rows = []
    for line in text.splitlines():
        k, _, v = line.partition("\t")
        rows.append((k, v))
    return rows


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_binary()

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cleveldb-test-")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def db(self, name="db"):
        path = os.path.join(self.tmp, name)
        rc, out, err = run_text(["init", path])
        self.assertEqual(rc, 0, err)
        return path

    def put(self, db, k, v, *extra):
        rc, out, err = run_text(["put", db, k, v] + list(extra))
        self.assertEqual(rc, 0, err)

    def get(self, db, k, *extra):
        p = run(["get", db, k] + list(extra))
        return p.returncode, p.stdout, p.stderr


class TestCliSurface(Base):
    def test_help_lists_commands_and_options(self):
        rc, out, err = run_text(["--help"])
        self.assertEqual(rc, 0)
        for word in ["put", "get", "scan", "compact", "verify", "session", "bench", "snapshot"]:
            self.assertIn(word, out)
        self.assertIn("LSM-tree", out)

    def test_version(self):
        rc, out, err = run_text(["--version"])
        self.assertEqual(rc, 0)
        self.assertTrue(out.startswith("cleveldb 1.0.0"), out)

    def test_selftest(self):
        rc, out, err = run_text(["--selftest"], timeout=180)
        self.assertEqual(rc, 0, out + err)
        self.assertIn("selftest:", out)
        self.assertNotIn("FAIL", out)
        self.assertRegex(out, r"selftest: (\d+)/\1 checks passed")

    def test_no_args_is_usage(self):
        rc, out, err = run_text([])
        self.assertEqual(rc, 2)

    def test_unknown_command(self):
        rc, out, err = run_text(["frobnicate", "x"])
        self.assertEqual(rc, 2)
        self.assertIn("unknown command", err)

    def test_unknown_option(self):
        rc, out, err = run_text(["stats", "/tmp/nope", "--bogus"])
        self.assertEqual(rc, 2)
        self.assertIn("unknown option", err)

    def test_put_usage_errors(self):
        rc, out, err = run_text(["put", "onlydb"])
        self.assertEqual(rc, 2)
        self.assertIn("usage", err)
        rc, out, err = run_text(["get"])
        self.assertEqual(rc, 2)
        rc, out, err = run_text(["scan", "a", "b"])
        self.assertEqual(rc, 2)
        rc, out, err = run_text(["destroy"])
        self.assertEqual(rc, 2)
        rc, out, err = run_text(["destroy", "/tmp/whatever"])
        self.assertEqual(rc, 1)

    def test_bad_option_values(self):
        with tempfile.TemporaryDirectory() as tmp:
            db = os.path.join(tmp, "x")
            for args in [
                ["init", db, "--write-buffer", "0"],
                ["init", db, "--write-buffer", "abc"],
                ["init", db, "--block-size", "8"],
                ["init", db, "--bloom-bits", "99"],
                ["init", db, "--max-l0", "0"],
                ["scan", db, "--snapshot", "xx"],
                ["scan", db, "--limit", "-3"],
            ]:
                rc, out, err = run_text(args)
                self.assertEqual(rc, 2, f"{args} -> {rc} {err}")
            self.assertFalse(os.path.exists(db))


class TestBasicKv(Base):
    def test_put_get_overwrite_delete(self):
        db = self.db()
        self.put(db, "alpha", "one")
        rc, out, err = self.get(db, "alpha")
        self.assertEqual(rc, 0)
        self.assertEqual(out, b"one\n")
        self.put(db, "alpha", "two")
        rc, out, err = self.get(db, "alpha")
        self.assertEqual(out, b"two\n")
        rc, out, err = run_text(["del", db, "alpha"])
        self.assertEqual(rc, 0)
        rc, out, err = self.get(db, "alpha")
        self.assertEqual(rc, 3)
        self.assertIn(b"not found", err)
        # deleting a missing key is idempotent
        rc, out, err = run_text(["del", db, "alpha"])
        self.assertEqual(rc, 0)

    def test_raw_output_has_no_newline(self):
        db = self.db()
        self.put(db, "k", "value")
        rc, out, err = self.get(db, "k", "--raw")
        self.assertEqual(rc, 0)
        self.assertEqual(out, b"value")

    def test_many_keys_and_unicode_and_large_value(self):
        db = self.db()
        big = "x" * 100000
        self.put(db, "big", big)
        self.put(db, "unicode-key-é", "héllo wörld")
        for i in range(50):
            self.put(db, f"k{i:03d}", f"value-{i}")
        rc, out, err = run_text(["get", db, "big", "--raw"])
        self.assertEqual(rc, 0)
        self.assertEqual(len(out), 100000)
        rc, out, err = run_text(["get", db, "unicode-key-é", "--raw"])
        self.assertEqual(out, "héllo wörld")
        rc, out, err = run_text(["scan", db, "--limit", "5"])
        self.assertEqual(rc, 0)
        rows = scan_lines(out)
        self.assertEqual([r[0] for r in rows], ["big", "k000", "k001", "k002", "k003"])

    def test_empty_value(self):
        db = self.db()
        self.put(db, "empty", "")
        rc, out, err = self.get(db, "empty")
        self.assertEqual(rc, 0)
        self.assertEqual(out, b"\n")

    def test_init_twice_fails(self):
        db = self.db()
        rc, out, err = run_text(["init", db])
        self.assertEqual(rc, 1)
        self.assertIn("already exists", err)

    def test_commands_on_missing_database(self):
        missing = os.path.join(self.tmp, "nope")
        for args in [["get", missing, "k"], ["put", missing, "k", "v"], ["scan", missing],
                     ["stats", missing], ["verify", missing], ["compact", missing]]:
            rc, out, err = run_text(args)
            self.assertEqual(rc, 1, f"{args}: {rc}")
            self.assertIn("does not exist", err)

    def test_database_path_is_a_file(self):
        f = os.path.join(self.tmp, "afile")
        Path(f).write_text("x")
        rc, out, err = run_text(["init", f])
        self.assertNotEqual(rc, 0)


class TestBatchAndExport(Base):
    def test_batch_atomic_and_ordered(self):
        db = self.db()
        batch = "put a 1\nput b 2\nput a 3\n"
        rc, out, err = run_text(["batch", db, "-"], input_bytes=batch.encode())
        self.assertEqual(rc, 0, err)
        rc, out, err = run_text(["export", db])
        self.assertEqual(out, "put a 3\nput b 2\n")

    def test_batch_from_file_with_escapes_and_comments(self):
        db = self.db()
        f = os.path.join(self.tmp, "in.txt")
        Path(f).write_text(
            "# comment\n"
            "\n"
            "put key\\x20with\\x20space value\\nwith\\nnewlines\n"
            "put tabkey a\\tb\n"
            "put delme bye\n"
            "del delme\n"
        )
        rc, out, err = run_text(["batch", db, f])
        self.assertEqual(rc, 0, err)
        p = run(["get", db, "key with space", "--raw"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, b"value\nwith\nnewlines")
        p = run(["get", db, "tabkey", "--raw"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, b"a\tb")
        rc, out, err = self.get(db, "delme")
        self.assertEqual(rc, 3)

    def test_invalid_batch_applies_nothing(self):
        db = self.db()
        self.put(db, "existing", "yes")
        batch = "put a 1\nbogus line\nput b 2\n"
        rc, out, err = run_text(["batch", db, "-"], input_bytes=batch.encode())
        self.assertEqual(rc, 2)
        self.assertIn("no changes applied", err)
        rc, out, err = run_text(["export", db])
        self.assertEqual(out, "put existing yes\n")

    def test_batch_negative_escapes(self):
        db = self.db()
        for bad in ["put k \\q\n", "del\n", "put\n", "put \\xZZ v\n", "del k extra\n"]:
            rc, out, err = run_text(["batch", db, "-"], input_bytes=bad.encode())
            self.assertEqual(rc, 2, f"{bad!r}: {rc} {err}")

    def test_export_import_roundtrip(self):
        db1 = self.db("db1")
        batch = "".join(f"put k{i:04d} value-{i}\n" for i in range(200))
        rc, out, err = run_text(["batch", db1, "-"], input_bytes=batch.encode())
        self.assertEqual(rc, 0, err)
        rc, exported, err = run_text(["export", db1])
        self.assertEqual(rc, 0)
        db2 = self.db("db2")
        rc, out, err = run_text(["import", db2, "-", "--chunk", "30"],
                                input_bytes=exported.encode())
        self.assertEqual(rc, 0, err)
        rc, exported2, err = run_text(["export", db2])
        self.assertEqual(exported, exported2)

    def test_import_chunked_with_deletes(self):
        db = self.db()
        lines = []
        for i in range(120):
            lines.append(f"put k{i:03d} v{i}")
        for i in range(0, 120, 2):
            lines.append(f"del k{i:03d}")
        rc, out, err = run_text(["import", db, "-", "--chunk", "25"],
                                input_bytes=("\n".join(lines) + "\n").encode())
        self.assertEqual(rc, 0, err)
        items, _ = parse_export(run_text(["export", db])[1])
        self.assertEqual(len(items), 60)
        self.assertEqual(sorted(items)[:3], ["k001", "k003", "k005"])


class TestScan(Base):
    def _fill(self, db, n=200):
        batch = "".join(f"put k{i:04d} v{i:04d}\n" for i in range(n))
        rc, out, err = run_text(["batch", db, "-"], input_bytes=batch.encode())
        self.assertEqual(rc, 0, err)

    def test_forward_reverse_and_filters(self):
        db = self.db()
        self._fill(db)
        rc, out, err = run_text(["scan", db])
        rows = scan_lines(out)
        self.assertEqual(len(rows), 200)
        self.assertEqual([r[0] for r in rows], sorted(r[0] for r in rows))
        self.assertEqual(rows[0], ("k0000", "v0000"))
        rc, out, err = run_text(["scan", db, "--reverse"])
        rrows = scan_lines(out)
        self.assertEqual([r[0] for r in rrows], list(reversed([r[0] for r in rows])))
        rc, out, err = run_text(["scan", db, "--from", "k0050", "--to", "k0060"])
        rows = scan_lines(out)
        self.assertEqual([r[0] for r in rows], [f"k{i:04d}" for i in range(50, 60)])
        rc, out, err = run_text(["scan", db, "--from", "k0050", "--to", "k0055", "--reverse"])
        self.assertEqual([r[0] for r in scan_lines(out)],
                         [f"k{i:04d}" for i in range(54, 49, -1)])
        rc, out, err = run_text(["scan", db, "--limit", "3"])
        self.assertEqual(len(scan_lines(out)), 3)
        rc, out, err = run_text(["scan", db, "--reverse", "--limit", "2"])
        self.assertEqual([r[0] for r in scan_lines(out)], ["k0199", "k0198"])
        rc, out, err = run_text(["scan", db, "--keys-only", "--limit", "2"])
        self.assertEqual(out, "k0000\nk0001\n")
        rc, out, err = run_text(["scan", db, "--json", "--limit", "2"])
        objs = [json.loads(l) for l in out.splitlines()]
        self.assertEqual(objs[0]["key"], "k0000")
        self.assertEqual(objs[0]["value"], "v0000")
        self.assertIn("seq", objs[0])

    def test_scan_json_escapes(self):
        db = self.db()
        rc, out, err = run_text(["batch", db, "-"],
                                input_bytes=b'put k "quote"\\x20and\\x20\\x01ctrl\n')
        self.assertEqual(rc, 0, err)
        rc, out, err = run_text(["scan", db, "--json"])
        obj = json.loads(out)
        self.assertEqual(obj["value"], '"quote" and \x01ctrl')

    def test_dump_shows_internal_versions(self):
        db = self.db()
        self.put(db, "k", "v1")
        self.put(db, "k", "v2")
        rc, out, err = run_text(["dump", db])
        self.assertEqual(rc, 0)
        lines = [l for l in out.splitlines() if l.startswith("PUT ")]
        self.assertEqual(len(lines), 2)
        self.assertTrue(lines[0].startswith("PUT 2 k\tv2"), lines[0])
        self.assertTrue(lines[1].startswith("PUT 1 k\tv1"), lines[1])


class TestOrderingProperty(Base):
    def _oracle_check(self, db, expected):
        rc, out, err = run_text(["scan", db])
        self.assertEqual(rc, 0, err)
        rows = scan_lines(out)
        want = sorted(expected.items())
        self.assertEqual(rows, want)
        rc, out, err = run_text(["scan", db, "--reverse"])
        self.assertEqual(scan_lines(out), list(reversed(want)))

    def test_randomized_ops_match_dict(self):
        for seed in (1, 7, 42):
            rng = random.Random(seed)
            db = self.db(f"prop{seed}")
            expected = {}
            ops = []
            for step in range(400):
                k = f"key{rng.randrange(120):03d}"
                if rng.random() < 0.25:
                    ops.append(f"del {k}")
                    expected.pop(k, None)
                else:
                    v = f"val-{seed}-{step}-{rng.randrange(10000)}"
                    ops.append(f"put {k} {v}")
                    expected[k] = v
                if len(ops) >= 50:
                    rc, out, err = run_text(["batch", db, "-"],
                                            input_bytes=("\n".join(ops) + "\n").encode())
                    self.assertEqual(rc, 0, err)
                    ops = []
            if ops:
                rc, out, err = run_text(["batch", db, "-"],
                                        input_bytes=("\n".join(ops) + "\n").encode())
                self.assertEqual(rc, 0, err)
            self._oracle_check(db, expected)
            # compact and re-check
            rc, out, err = run_text(["compact", db, "--verbose"])
            self.assertEqual(rc, 0, err)
            self._oracle_check(db, expected)

    def test_random_ordering_across_flushes(self):
        rng = random.Random(99)
        db = self.db()
        expected = {}
        keys = [f"{rng.randrange(10**9):09d}" for _ in range(300)]
        batch = []
        for i, k in enumerate(keys):
            batch.append(f"put {k} value-{i}")
            expected[k] = f"value-{i}"
        rc, out, err = run_text(["import", db, "-", "--chunk", "20", "--write-buffer", "2048"],
                                input_bytes=("\n".join(batch) + "\n").encode())
        self.assertEqual(rc, 0, err)
        rc, stats_out, err = run_text(["stats", db, "--json"])
        stats = json.loads(stats_out)
        self.assertGreater(stats["persisted"]["flushes"], 1)
        self._oracle_check(db, expected)


class TestCompaction(Base):
    def test_flush_and_compaction_metrics(self):
        db = self.db()
        n = 1500
        lines = [f"put key{i:06d} payload-{i:06d}-{'x' * 40}" for i in range(n)]
        rc, out, err = run_text(
            ["import", db, "-", "--chunk", "100", "--write-buffer", "8k", "--base-level", "16k",
             "--target-file", "16k"],
            input_bytes=("\n".join(lines) + "\n").encode())
        self.assertEqual(rc, 0, err)
        rc, sout, err = run_text(["stats", db, "--json"])
        self.assertEqual(rc, 0, err)
        st = json.loads(sout)
        self.assertGreater(st["persisted"]["flushes"], 2)
        self.assertGreater(st["persisted"]["compactions"], 0)
        self.assertGreater(st["entries"], 0)
        rc, out, err = run_text(["verify", db])
        self.assertEqual(rc, 0, out + err)

        rc, out, err = run_text(["compact", db])
        self.assertEqual(rc, 0, err)
        rc, sout2, err = run_text(["stats", db, "--json"])
        st2 = json.loads(sout2)
        self.assertEqual(st2["levels"][0]["files"], 0)
        self.assertGreaterEqual(st2["levels"][1]["files"], 1)
        files_after = st2["files"]
        # all keys still readable and ordered
        rc, out, err = run_text(["scan", db, "--keys-only"])
        got = out.splitlines()
        self.assertEqual(len(got), n)
        self.assertEqual(got, sorted(got))
        rc, out, err = run_text(["get", db, f"key{n - 1:06d}"])
        self.assertTrue(out.startswith(f"payload-{n - 1:06d}"))
        self.assertLess(files_after, 20)
        rc, out, err = run_text(["verify", db, "--json"])
        self.assertEqual(rc, 0)
        self.assertTrue(json.loads(out)["ok"])

    def test_tombstone_compaction_drops_deleted_keys(self):
        db = self.db()
        lines = [f"put k{i:04d} value{i}" for i in range(100)]
        lines += [f"del k{i:04d}" for i in range(0, 100, 2)]
        rc, out, err = run_text(["import", db, "-", "--chunk", "20", "--write-buffer", "2k"],
                                input_bytes=("\n".join(lines) + "\n").encode())
        self.assertEqual(rc, 0, err)
        rc, out, err = run_text(["compact", db])
        self.assertEqual(rc, 0, err)
        rc, out, err = run_text(["scan", db, "--keys-only"])
        got = out.splitlines()
        self.assertEqual(got, [f"k{i:04d}" for i in range(1, 100, 2)])
        # after compaction the deleted keys have no live versions left
        rc, out, err = run_text(["dump", db])
        self.assertEqual(len([l for l in out.splitlines() if l.startswith("PUT ")]), 50)

    def test_manual_compact_on_empty_db(self):
        db = self.db()
        rc, out, err = run_text(["compact", db])
        self.assertEqual(rc, 0, err)
        rc, out, err = run_text(["flush", db])
        self.assertEqual(rc, 0, err)
        rc, sout, err = run_text(["stats", db, "--json"])
        self.assertEqual(json.loads(sout)["files"], 0)


class TestRecovery(Base):
    def _log_files(self, db):
        return sorted(Path(db).glob("*.log"))

    def _sst_files(self, db):
        return sorted(Path(db).glob("*.sst"))

    def test_put_no_flush_recovers_from_wal(self):
        db = self.db()
        self.put(db, "wal:a", "from-wal", "--no-flush")
        logs = self._log_files(db)
        self.assertTrue(any(p.stat().st_size > 0 for p in logs), "expected a non-empty WAL")
        rc, out, err = self.get(db, "wal:a", "--raw")
        self.assertEqual(rc, 0)
        self.assertEqual(out, b"from-wal")

    def test_torn_wal_tail_is_truncated(self):
        db = self.db()
        self.put(db, "a", "1", "--no-flush")
        self.put(db, "b", "2", "--no-flush")
        log = max(self._log_files(db), key=lambda p: p.stat().st_mtime)
        size_before = log.stat().st_size
        with open(log, "ab") as f:
            f.write(b"\xAB" * 23)
        # a read-only lookup reports the damaged tail without modifying the file
        rc, out, err = run_text(["get", db, "a", "--raw"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "1")
        self.assertIn("recovered", err)
        self.assertEqual(log.stat().st_size, size_before + 23)
        # the next writable open truncates the torn tail and keeps prior records
        rc, out, err = run_text(["put", db, "b", "2", "--no-flush"])
        self.assertEqual(rc, 0, err)
        self.assertIn("recovered", err)
        # junk removed (back to size_before) plus the new 32-byte WAL record
        self.assertEqual(log.stat().st_size, size_before + 32)
        rc, out, err = run_text(["get", db, "a", "--raw"])
        self.assertEqual(out, "1")
        self.assertNotIn("recovered", err)
        rc, out, err = run_text(["get", db, "b", "--raw"])
        self.assertEqual(out, "2")

    def test_split_wal_record_fragments_roundtrip(self):
        db = self.db()
        big = "z" * 100000
        self.put(db, "bigkey", big, "--no-flush")
        log = max(self._log_files(db), key=lambda p: p.stat().st_mtime)
        self.assertGreater(log.stat().st_size, 100000)
        p = run(["get", db, "bigkey", "--raw"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(len(p.stdout), 100000)
        self.assertTrue(p.stdout.startswith(b"zzzz"))

    def test_kill_during_session_keeps_acknowledged_puts(self):
        db = self.db()
        proc = subprocess.Popen(
            [str(BIN), "session", db],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        acked = []
        try:
            for i in range(40):
                line = f"put k{i:03d} v{i:03d}\n".encode()
                proc.stdin.write(line)
                proc.stdin.flush()
                ack = proc.stdout.readline()
                self.assertEqual(ack.strip(), b"OK")
                acked.append((f"k{i:03d}", f"v{i:03d}"))
            # hard kill without letting the process close / flush
            proc.send_signal(signal.SIGKILL)
            proc.wait(timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.stdin.close()
            proc.stdout.close()
            proc.stderr.close()
        rc, out, err = run_text(["export", db])
        self.assertEqual(rc, 0, err)
        items, _ = parse_export(out)
        for k, v in acked:
            self.assertEqual(items.get(k), v, f"acked key {k} lost after kill")
        self.assertEqual(len(items), len(acked))

    def test_corrupt_wal_record_stops_replay_and_verify_flags(self):
        db = self.db()
        self.put(db, "first", "1", "--no-flush")
        self.put(db, "second", "2", "--no-flush")
        self.put(db, "third", "3", "--no-flush")
        log = max(self._log_files(db), key=lambda p: p.stat().st_mtime)
        data = bytearray(log.read_bytes())
        # corrupt the first record's payload (after its 9-byte header)
        data[12] ^= 0xFF
        log.write_bytes(bytes(data))
        rc, out, err = run_text(["get", db, "first"])
        self.assertEqual(rc, 3)
        self.assertIn("recovered", err)
        # verify must report the damaged WAL
        rc, out, err = run_text(["verify", db, "--json"])
        self.assertEqual(rc, 4)
        self.assertFalse(json.loads(out)["ok"])

    def test_corrupt_sst_block_detected(self):
        db = self.db()
        for i in range(60):
            self.put(db, f"s{i:03d}", f"sst-value-{i}")
        ssts = self._sst_files(db)
        self.assertTrue(ssts, "expected an SSTable after clean close")
        target = ssts[0]
        data = bytearray(target.read_bytes())
        data[8] ^= 0xFF  # inside the first data block
        target.write_bytes(bytes(data))
        rc, out, err = run_text(["verify", db, "--json"])
        self.assertEqual(rc, 4, out + err)
        self.assertFalse(json.loads(out)["ok"])
        # a lookup that touches the damaged block must fail loudly, not return junk
        codes = set()
        for i in range(60):
            rc, out, err = run_text(["get", db, f"s{i:03d}"])
            codes.add(rc)
            if rc not in (0, 3):
                break
        self.assertIn(4, codes)

    def test_corrupt_manifest_detected(self):
        db = self.db()
        self.put(db, "k", "v")
        manifests = sorted(Path(db).glob("MANIFEST-*"))
        self.assertTrue(manifests)
        m = manifests[-1]
        data = bytearray(m.read_bytes())
        data[len(data) // 2] ^= 0xFF
        m.write_bytes(bytes(data))
        rc, out, err = run_text(["get", db, "k"])
        self.assertEqual(rc, 4, err)
        self.assertIn("corrupt", err)

    def test_missing_manifest_pointer_detected(self):
        db = self.db()
        Path(db, "CURRENT").write_text("GARBAGE\n")
        rc, out, err = run_text(["stats", db])
        self.assertEqual(rc, 4)

    def test_orphan_files_cleaned_on_open(self):
        db = self.db()
        self.put(db, "k", "v")
        orphan_sst = Path(db, "000999.sst")
        orphan_sst.write_bytes(b"junk")
        orphan_log = Path(db, "000000.log")
        orphan_log.write_bytes(b"junk")
        rc, out, err = run_text(["get", db, "k"])
        self.assertEqual(rc, 0, err)
        self.assertFalse(orphan_sst.exists())
        self.assertFalse(orphan_log.exists())


class TestSnapshots(Base):
    def test_session_snapshot_isolation(self):
        db = self.db()
        script = (
            "put k v1\n"
            "put pad0 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
            "snapshot\n"
            "put k v2\n"
            "put pad1 bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"
            "flush\n"
            "compact\n"
            "get k\n"
        )
        proc = subprocess.Popen([str(BIN), "session", db], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        out, err = proc.communicate(script.encode(), timeout=30)
        self.assertEqual(proc.returncode, 0, err.decode())
        lines = out.decode().splitlines()
        snap_lines = [l for l in lines if l.startswith("snapshot ")]
        self.assertEqual(len(snap_lines), 1)
        seq = snap_lines[0].split()[1]
        self.assertEqual(lines[-1], "v2")
        # now read at the old snapshot in a fresh process (old version still retained)
        rc, out, err = run_text(["get", db, "k", "--snapshot", seq, "--raw"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "v1")
        rc, out, err = run_text(["get", db, "k", "--raw"])
        self.assertEqual(out, "v2")

    def test_session_snapshot_scan(self):
        db = self.db()
        proc = subprocess.Popen([str(BIN), "session", db], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        out, err = proc.communicate(b"put a 1\nput b 1\nsnapshot\nput a 2\n", timeout=30)
        lines = out.decode().splitlines()
        seq = [l for l in lines if l.startswith("snapshot ")][0].split()[1]
        rc, sout, err = run_text(["scan", db, "--snapshot", seq])
        self.assertEqual(rc, 0, err)
        self.assertEqual(scan_lines(sout), [("a", "1"), ("b", "1")])

    def test_session_errors_and_commands(self):
        db = self.db()
        proc = subprocess.Popen([str(BIN), "session", db], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        out, err = proc.communicate(
            b"put x 1\nget x\nget missing\ndel x\nget x\nstats\nbogus\nquit\nput after 1\nget after\n",
            timeout=30)
        lines = out.decode().splitlines()
        self.assertEqual(lines[0], "OK")
        self.assertEqual(lines[1], "1")
        self.assertEqual(lines[2], "NOT_FOUND")
        self.assertEqual(lines[3], "OK")
        self.assertEqual(lines[4], "NOT_FOUND")
        self.assertTrue(lines[5].startswith("sequence "))
        self.assertTrue(lines[6].startswith("ERR unknown command"))
        self.assertNotIn("1", lines[-1])  # commands after quit are ignored
        rc, out, err = run_text(["get", db, "after"])
        self.assertEqual(rc, 3)

    def test_snapshot_read_of_absent_key(self):
        db = self.db()
        self.put(db, "k", "v1")
        rc, sout, err = run_text(["stats", db, "--json"])
        seq_now = json.loads(sout)["sequence"]
        self.put(db, "k", "v2")
        rc, out, err = run_text(["get", db, "k", "--snapshot", str(seq_now)])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "v1")  # snapshot at seq_now sees the first version


class TestVerifyAndDestroy(Base):
    def test_verify_ok_and_json(self):
        db = self.db()
        self.put(db, "a", "1")
        self.put(db, "b", "2")
        rc, out, err = run_text(["verify", db])
        self.assertEqual(rc, 0, out + err)
        self.assertIn("verify: OK", out)
        rc, out, err = run_text(["verify", db, "--json"])
        obj = json.loads(out)
        self.assertTrue(obj["ok"])
        self.assertGreaterEqual(obj["tables"], 1)

    def test_destroy_requires_confirmation(self):
        db = self.db()
        self.put(db, "k", "v")
        rc, out, err = run_text(["destroy", db])
        self.assertEqual(rc, 2)
        self.assertIn("--yes", err)
        self.assertTrue(os.path.isdir(db))
        rc, out, err = run_text(["destroy", db, "--yes"])
        self.assertEqual(rc, 0, err)
        self.assertFalse(os.path.exists(db))
        rc, out, err = run_text(["destroy", db, "--yes"])
        self.assertEqual(rc, 1)

    def test_destroy_refuses_non_database_directory(self):
        d = os.path.join(self.tmp, "plain")
        os.mkdir(d)
        Path(d, "keep.txt").write_text("important")
        rc, out, err = run_text(["destroy", d, "--yes"])
        self.assertEqual(rc, 1)
        self.assertTrue(Path(d, "keep.txt").exists())

    def test_stats_text_and_json(self):
        db = self.db()
        self.put(db, "k", "v")
        rc, sout, err = run_text(["stats", db, "--json"])
        self.assertEqual(rc, 0, err)
        st = json.loads(sout)
        for key in ["sequence", "levels", "persisted", "runtime", "bytes", "entries", "files"]:
            self.assertIn(key, st)
        self.assertEqual(len(st["levels"]), 7)
        self.assertEqual(st["sequence"], 1)
        rc, out, err = run_text(["stats", db])
        self.assertEqual(rc, 0)
        self.assertIn("levels:", out)
        self.assertIn("L0", out)


class TestBenchCommand(Base):
    def test_bench_json_and_cleanup(self):
        target = os.path.join(self.tmp, "benchdb")
        rc, out, err = run_text(["bench", target, "--entries", "1200", "--value-size", "32",
                                 "--gets", "300", "--json"], timeout=120)
        self.assertEqual(rc, 0, err)
        obj = json.loads(out)
        self.assertEqual(obj["entries"], 1200)
        self.assertEqual(obj["scan_entries"], 1200)
        self.assertEqual(obj["reverse_scan_entries"], 1200)
        self.assertEqual(obj["get_hits"], 270)  # 10% of lookups are deliberate misses
        self.assertEqual(obj["get_after_compact_hits"], 300)
        self.assertTrue(obj["compact_ok"])
        self.assertGreater(obj["put_ops_per_sec"], 1000)
        self.assertGreater(obj["get_ops_per_sec"], 1000)
        self.assertFalse(os.path.exists(target))  # cleaned up without --keep

    def test_bench_refuses_existing_dir(self):
        target = os.path.join(self.tmp, "existing")
        os.mkdir(target)
        rc, out, err = run_text(["bench", target, "--entries", "10"])
        self.assertEqual(rc, 1)
        self.assertIn("already exists", err)

    def test_bench_keep(self):
        target = os.path.join(self.tmp, "keepdb")
        rc, out, err = run_text(["bench", target, "--entries", "50", "--value-size", "8",
                                 "--gets", "10", "--keep"], timeout=60)
        self.assertEqual(rc, 0, err)
        self.assertIn("write (batches of 1000)", out)
        self.assertTrue(os.path.isdir(target))
        rc, out, err = run_text(["get", target, "key00000012"])
        self.assertEqual(rc, 0)


if __name__ == "__main__":
    unittest.main()
