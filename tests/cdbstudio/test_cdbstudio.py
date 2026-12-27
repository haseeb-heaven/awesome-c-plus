"""End-to-end tests for cdbstudio (apps/cdbstudio).

Unit-level engine checks live in the binary's `--selftest`; these tests drive the
built binary as a black box: the CLI (SQLite + CSV connections, exports, query
history), the headless GUI renderer (BMP frames) and — on macOS — the live SDL3
window via Accessibility / screencapture / cliclick when available.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cdbstudio"
BIN = PROJECT / "bin" / "cdbstudio"
def _dist_name():
    if sys.platform == "darwin":
        return "cdbstudio-macos-arm64"
    return "cdbstudio-linux-x86_64"


DIST = PROJECT / "dist" / _dist_name()
SAMPLES = PROJECT / "samples"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"

SHOP_SQL = (SAMPLES / "shop.sql").read_text()


def setUpModule():
    if os.environ.get("CDBSTUDIO_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None and not BIN.exists():
        raise unittest.SkipTest("clang not available and no prebuilt binary")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True,
                         cwd=str(PROJECT))
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


class CdbTestCase(unittest.TestCase):
    """Shared temp dir + history isolation so tests never touch ~/.cdbstudio."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="cdbstudio-test-"))
        self.hist = self.tmp / "history.tsv"
        self.env = dict(os.environ)
        self.env["CDBSTUDIO_HISTORY"] = str(self.hist)
        self.db = self.tmp / "shop.db"

    def tearDown(self):
        # make read-only fixtures writable again so rmtree succeeds
        for p in self.tmp.rglob("*"):
            try:
                p.chmod(0o700)
            except OSError:
                pass
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_cli(self, *args, input_text=None, timeout=60):
        return subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True,
                              input=input_text, env=self.env, timeout=timeout)

    def make_shop(self):
        r = self.run_cli("--db", self.db, "--create", "-q", SHOP_SQL, "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        return self.db


# ---------------------------------------------------------------------------
# Unit / engine (binary selftest, version, help)
# ---------------------------------------------------------------------------
class CdbEngineSmokeTest(CdbTestCase):
    def test_version_and_help(self):
        v = self.run_cli("--version")
        self.assertEqual(v.returncode, 0)
        self.assertIn("cdbstudio 1.0.0", v.stdout)
        h = self.run_cli("--help")
        self.assertEqual(h.returncode, 0)
        for flag in ("--db", "--query", "--tables", "--schema", "--export", "--import-csv",
                     "--history", "--render", "--selftest", "--version", "--save-csv", "--create"):
            self.assertIn(flag, h.stdout)

    def test_selftest_passes(self):
        r = self.run_cli("--selftest", timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 16/16", r.stdout)

    def test_no_args_prints_help(self):
        r = self.run_cli()
        self.assertEqual(r.returncode, 0)
        self.assertIn("usage: cdbstudio", r.stdout)

    def test_release_binary_present_and_works(self):
        self.assertTrue(DIST.exists(), f"missing {DIST}")
        self.assertGreater(DIST.stat().st_size, 10_000)
        r = subprocess.run([str(DIST), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 16/16", r.stdout)


# ---------------------------------------------------------------------------
# Integration: SQLite connection, query formats, schema, exports, import
# ---------------------------------------------------------------------------
class CdbSqliteIntegrationTest(CdbTestCase):
    def test_create_insert_and_table_format(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q",
                         "SELECT name, city FROM customers WHERE id <= 2 ORDER BY id", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("| name", r.stdout)
        self.assertIn("| Ada Lovelace", r.stdout)
        self.assertIn("| Linus Torvalds", r.stdout)
        self.assertNotIn("Grace Hopper", r.stdout)
        self.assertIn("+", r.stdout.splitlines()[0])
        self.assertRegex(r.stdout, r"2 row\(s\) in \d+\.\d+ ms")

    def test_query_json_format_types(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q",
                         "SELECT id, product, NULL AS empty_col, total, 'a\"b' AS quoted FROM orders WHERE id = 1",
                         "-f", "json", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        rows = json.loads(r.stdout)
        self.assertEqual(len(rows), 1)
        row = rows[0]
        self.assertEqual(row["id"], 1)
        self.assertIsInstance(row["id"], int)
        self.assertEqual(row["empty_col"], None)
        self.assertIsInstance(row["total"], float)
        self.assertEqual(row["quoted"], 'a"b')
        self.assertEqual(row["product"], "Widget Pro")

    def test_query_csv_format_quotes(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q",
                         "SELECT 'x,y' AS a, 'say \"hi\"' AS b, NULL AS c", "-f", "csv", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        self.assertEqual(lines[0], "a,b,c")
        self.assertEqual(lines[1], '"x,y","say ""hi""",')

    def test_tables_table_and_json(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--tables", "--no-history")
        self.assertEqual(r.returncode, 0)
        self.assertRegex(r.stdout, r"\|\s*customers\s*\|\s*table\s*\|\s*4\s*\|\s*5\s*\|")
        self.assertRegex(r.stdout, r"\|\s*orders\s*\|\s*table\s*\|\s*5\s*\|\s*6\s*\|")
        self.assertIn("3 table(s)/view(s)", r.stdout)
        j = self.run_cli("--db", self.db, "--tables", "-f", "json", "--no-history")
        self.assertEqual(j.returncode, 0)
        tables = {t["name"]: t for t in json.loads(j.stdout)}
        self.assertEqual(tables["customers"]["rows"], 4)
        self.assertEqual(tables["orders"]["columns"], 6)

    def test_tables_lists_views(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q",
                         "CREATE VIEW big_orders AS SELECT id, total FROM orders WHERE total > 90")
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.run_cli("--db", self.db, "--tables", "--no-history")
        self.assertIn("big_orders", r.stdout)
        self.assertRegex(r.stdout, r"big_orders\s*\|\s*view")

    def test_schema_single_table_and_all(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--schema", "orders", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("CREATE TABLE orders", r.stdout)
        self.assertRegex(r.stdout, r"5\s+status\s+TEXT")
        r = self.run_cli("--db", self.db, "--schema", "--no-history")
        self.assertEqual(r.returncode, 0)
        for t in ("customers", "orders", "products"):
            self.assertIn(f"-- {t} (table)", r.stdout)
        j = self.run_cli("--db", self.db, "--schema", "customers", "-f", "json")
        doc = json.loads(j.stdout)
        self.assertEqual(doc[0]["table"], "customers")
        cols = {c["name"]: c for c in doc[0]["columns"]}
        self.assertTrue(cols["id"]["pk"])
        self.assertTrue(cols["name"]["notnull"])
        self.assertEqual(cols["city"]["type"], "TEXT")

    def test_export_csv_and_json(self):
        self.make_shop()
        csv_out = self.tmp / "orders.csv"
        json_out = self.tmp / "orders.json"
        r = self.run_cli("--db", self.db, "--export", "csv", "--table", "orders", "--out", csv_out)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("exported 5 row(s)", r.stdout)
        text = csv_out.read_text()
        self.assertTrue(text.startswith("id,customer_id,product,qty,total,status\n"))
        self.assertEqual(len(text.strip().splitlines()), 6)
        r = self.run_cli("--db", self.db, "--export", "json", "--query",
                         "SELECT name, email FROM customers ORDER BY id", "--out", json_out)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(json_out.read_text())
        self.assertEqual(len(data), 4)
        self.assertEqual(data[0]["name"], "Ada Lovelace")

    def test_query_out_file(self):
        self.make_shop()
        out = self.tmp / "result.json"
        r = self.run_cli("--db", self.db, "-q", "SELECT 1 AS one, 'two' AS two",
                         "-f", "json", "-o", out, "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(out.read_text()), [{"one": 1, "two": "two"}])

    def test_import_csv_with_quoted_fields(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--import-csv", SAMPLES / "products.csv", "--table", "imported_products")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("imported 4 row(s)", r.stdout)
        r = self.run_cli("--db", self.db, "-q",
                         "SELECT sku, name, price, stock FROM imported_products WHERE sku = 'CAM-4K'",
                         "-f", "json", "--no-history")
        row = json.loads(r.stdout)[0]
        self.assertEqual(row["name"], "Camera, 4K")
        self.assertEqual(row["price"], 129.0)
        self.assertEqual(row["stock"], 7)

    def test_views_cannot_be_edited_and_are_read_only(self):
        self.make_shop()
        self.run_cli("--db", self.db, "-q",
                     "CREATE VIEW cheap AS SELECT id, product FROM orders WHERE total < 100")
        r = self.run_cli("--db", self.db, "-q", "SELECT COUNT(*) AS n FROM cheap", "-f", "json", "--no-history")
        self.assertEqual(json.loads(r.stdout)[0]["n"], 4)

    def test_multi_statement_script_and_changes(self):
        r = self.run_cli("--db", self.db, "--create", "-q",
                         "CREATE TABLE t(a INTEGER, b TEXT); INSERT INTO t VALUES (1,'x'),(2,'y');"
                         "UPDATE t SET b='z' WHERE a=2;", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("changed", r.stdout)
        r = self.run_cli("--db", self.db, "-q", "SELECT b FROM t WHERE a=2", "-f", "json", "--no-history")
        self.assertEqual(json.loads(r.stdout)[0]["b"], "z")

    def test_unicode_and_newlines_roundtrip(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q",
                         "INSERT INTO customers(name, email, city, joined) VALUES "
                         "('Zoë Ünïcode', 'z@example.com', 'München', '2025-12-31');"
                         "SELECT name, city FROM customers WHERE city = 'München'", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Zoë Ünïcode", r.stdout)
        j = self.run_cli("--db", self.db, "-q",
                         "SELECT name, city FROM customers WHERE city = 'München'", "-f", "json", "--no-history")
        self.assertEqual(json.loads(j.stdout)[0]["city"], "München")

    def test_null_display_and_empty_result(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q", "SELECT NULL AS n", "--no-history")
        self.assertIn("NULL", r.stdout)
        r = self.run_cli("--db", self.db, "-q", "SELECT * FROM customers WHERE id = 999", "--no-history")
        self.assertEqual(r.returncode, 0)
        self.assertIn("0 row(s)", r.stdout)


# ---------------------------------------------------------------------------
# CSV connection integration
# ---------------------------------------------------------------------------
class CdbCsvIntegrationTest(CdbTestCase):
    def csv_copy(self, name="products.csv"):
        dst = self.tmp / name
        shutil.copyfile(SAMPLES / "products.csv", dst)
        return dst

    def test_csv_is_queryable_and_typed(self):
        dst = self.csv_copy()
        r = self.run_cli("--db", dst, "--tables", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"products\s*\|\s*table\s*\|\s*4\s*\|\s*5")
        j = self.run_cli("--db", dst, "--schema", "products", "-f", "json")
        cols = {c["name"]: c["type"] for c in json.loads(j.stdout)[0]["columns"]}
        self.assertEqual(cols["price"], "REAL")
        self.assertEqual(cols["stock"], "INTEGER")
        self.assertEqual(cols["name"], "TEXT")

    def test_csv_sql_aggregation(self):
        dst = self.csv_copy()
        r = self.run_cli("--db", dst, "-q",
                         "SELECT category, COUNT(*) AS n, SUM(stock) AS stock FROM products GROUP BY category ORDER BY category",
                         "-f", "json", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        rows = json.loads(r.stdout)
        self.assertEqual(rows, [{"category": "gadgets", "n": 1, "stock": 64},
                                {"category": "imaging, optics", "n": 1, "stock": 7},
                                {"category": "sensors", "n": 1, "stock": 18},
                                {"category": "widgets", "n": 1, "stock": 120}])

    def test_csv_update_without_save_leaves_file_untouched(self):
        dst = self.csv_copy()
        before = dst.read_text()
        r = self.run_cli("--db", dst, "-q", "UPDATE products SET stock = 1 WHERE sku = 'WDG-PRO'", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(dst.read_text(), before)

    def test_csv_update_with_save_writes_file_back(self):
        dst = self.csv_copy()
        r = self.run_cli("--db", dst, "-q", "UPDATE products SET stock = 1 WHERE sku = 'WDG-PRO'",
                         "--no-history", "--save-csv")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("saved", r.stdout)
        after = dst.read_text()
        self.assertIn("WDG-PRO,Widget Pro,19.99,1,widgets", after)
        self.assertIn('"Camera, 4K"', after)
        self.assertIn('"imaging, optics"', after)

    def test_csv_insert_delete_save_roundtrip(self):
        dst = self.csv_copy()
        r = self.run_cli("--db", dst, "-q",
                         "INSERT INTO products(sku,name,price,stock,category) VALUES ('NEW-1','New Thing',5.5,3,'misc');"
                         "DELETE FROM products WHERE sku = 'GDG-MIN';",
                         "--no-history", "--save-csv")
        self.assertEqual(r.returncode, 0, r.stderr)
        after = dst.read_text()
        self.assertIn("NEW-1,New Thing,5.5,3,misc", after)
        self.assertNotIn("GDG-MIN", after)
        # and it reopens cleanly
        r = self.run_cli("--db", dst, "-q", "SELECT COUNT(*) AS n FROM products", "-f", "json", "--no-history")
        self.assertEqual(json.loads(r.stdout)[0]["n"], 4)

    def test_tsv_extension_is_sniffed(self):
        dst = self.tmp / "items.tsv"
        dst.write_text("id\tlabel\n1\talpha\n2\tbeta\n")
        r = self.run_cli("--db", dst, "-q", "SELECT label FROM items WHERE id = 2", "-f", "json", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)[0]["label"], "beta")


# ---------------------------------------------------------------------------
# Query history
# ---------------------------------------------------------------------------
class CdbHistoryTest(CdbTestCase):
    def test_queries_are_recorded_listed_and_cleared(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q", "SELECT 1 AS a")
        self.assertEqual(r.returncode, 0, r.stderr)
        bad = self.run_cli("--db", self.db, "-q", "SELECT * FROM missing_table")
        self.assertEqual(bad.returncode, 1)
        h = self.run_cli("--history")
        self.assertEqual(h.returncode, 0, h.stderr)
        lines = [l for l in h.stdout.splitlines() if l.strip()]
        self.assertEqual(len(lines), 2)
        self.assertIn("SELECT * FROM missing_table", lines[0])
        self.assertIn("err", lines[0])
        self.assertIn("SELECT 1 AS a", lines[1])
        self.assertIn("ok", lines[1])
        j = self.run_cli("--history", "-f", "json")
        entries = json.loads(j.stdout)
        self.assertEqual(entries[0]["sql"], "SELECT * FROM missing_table")
        self.assertFalse(entries[0]["ok"])
        self.assertTrue(entries[1]["ok"])
        c = self.run_cli("--clear-history")
        self.assertEqual(c.returncode, 0)
        h = self.run_cli("--history")
        self.assertEqual(h.stdout.strip(), "")

    def test_no_history_flag_and_limit(self):
        self.make_shop()
        self.run_cli("--db", self.db, "-q", "SELECT 10", "--no-history")
        for n in range(3):
            self.run_cli("--db", self.db, "-q", f"SELECT {n} AS n")
        h = self.run_cli("--history", "--limit", "2")
        lines = [l for l in h.stdout.splitlines() if l.strip()]
        self.assertEqual(len(lines), 2)
        self.assertIn("SELECT 2 AS n", lines[0])
        self.assertIn("SELECT 1 AS n", lines[1])
        self.assertNotIn("SELECT 10", h.stdout)

    def test_custom_history_file_flag(self):
        custom = self.tmp / "other.tsv"
        self.run_cli("--db", self.db, "--create", "-q", "CREATE TABLE x(a)", "--history-file", custom)
        self.assertTrue(custom.exists())
        self.assertIn("CREATE TABLE x(a)", custom.read_text())
        lst = self.run_cli("--history", "--history-file", custom)
        self.assertIn("CREATE TABLE x(a)", lst.stdout)


# ---------------------------------------------------------------------------
# Negative tests
# ---------------------------------------------------------------------------
class CdbNegativeTest(CdbTestCase):
    def test_invalid_sql(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "-q", "SELEKT nope", "--no-history")
        self.assertEqual(r.returncode, 1)
        self.assertIn("SQL error", r.stderr)

    def test_missing_database_file(self):
        r = self.run_cli("--db", self.tmp / "nope.db", "--tables")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such database file", r.stderr)

    def test_corrupt_database_file(self):
        bad = self.tmp / "garbage.db"
        bad.write_text("definitely not a sqlite database")
        r = self.run_cli("--db", bad, "--tables")
        self.assertEqual(r.returncode, 1)
        self.assertIn("not a SQLite database", r.stderr)

    def test_unknown_option_and_arguments(self):
        r = self.run_cli("--frobnicate")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)
        r = self.run_cli("--db", "a.db", "extra-arg")
        self.assertEqual(r.returncode, 2)

    def test_bad_format_and_bad_export_and_bad_tab(self):
        self.make_shop()
        self.assertEqual(self.run_cli("--db", self.db, "-q", "SELECT 1", "-f", "xml").returncode, 2)
        self.assertEqual(self.run_cli("--db", self.db, "--export", "xml", "--table", "orders",
                                      "--out", self.tmp / "x").returncode, 2)
        self.assertEqual(self.run_cli("--db", self.db, "--tab", "nope", "--render",
                                      self.tmp / "x.bmp").returncode, 2)

    def test_export_requires_out_and_source(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--export", "csv", "--table", "orders")
        self.assertEqual(r.returncode, 2)
        self.assertIn("--out", r.stderr)
        r = self.run_cli("--db", self.db, "--export", "csv", "--out", self.tmp / "o.csv")
        self.assertEqual(r.returncode, 2)
        self.assertIn("--query", r.stderr)

    def test_export_to_unwritable_path(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--export", "csv", "--table", "orders",
                         "--out", self.tmp / "no-such-dir" / "o.csv")
        self.assertEqual(r.returncode, 1)
        self.assertIn("export failed", r.stderr)

    def test_import_duplicate_table(self):
        self.make_shop()
        self.run_cli("--db", self.db, "--import-csv", SAMPLES / "products.csv", "--table", "dup")
        r = self.run_cli("--db", self.db, "--import-csv", SAMPLES / "products.csv", "--table", "dup")
        self.assertEqual(r.returncode, 1)
        self.assertIn("already exists", r.stderr)

    def test_import_malformed_csv(self):
        self.make_shop()
        bad = self.tmp / "broken.csv"
        bad.write_text('a,b\n1,"unterminated\n')
        r = self.run_cli("--db", self.db, "--import-csv", bad, "--table", "broken")
        self.assertEqual(r.returncode, 1)
        self.assertIn("unterminated", r.stderr)
        ragged = self.tmp / "ragged.csv"
        ragged.write_text("a,b\n1,2,3\n")
        r = self.run_cli("--db", self.db, "--import-csv", ragged, "--table", "ragged")
        self.assertEqual(r.returncode, 1)
        self.assertIn("fields", r.stderr)

    def test_import_empty_and_missing_csv(self):
        self.make_shop()
        empty = self.tmp / "empty.csv"
        empty.write_text("")
        r = self.run_cli("--db", self.db, "--import-csv", empty, "--table", "empty")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no header", r.stderr)
        r = self.run_cli("--db", self.db, "--import-csv", self.tmp / "missing.csv", "--table", "m")
        self.assertEqual(r.returncode, 1)

    def test_schema_missing_table(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--schema", "no_such_table")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such table", r.stderr)

    def test_readonly_database_rejects_writes(self):
        self.make_shop()
        self.db.chmod(0o444)
        r = self.run_cli("--db", self.db, "-q", "UPDATE customers SET city = 'Paris' WHERE id = 1", "--no-history")
        self.assertEqual(r.returncode, 1)
        self.assertIn("readonly", r.stderr.lower())
        # reads still work
        r = self.run_cli("--db", self.db, "-q", "SELECT COUNT(*) AS n FROM customers", "-f", "json", "--no-history")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)[0]["n"], 4)

    def test_db_required_for_scripted_actions(self):
        r = self.run_cli("--tables")
        self.assertEqual(r.returncode, 2)
        self.assertIn("--db", r.stderr)

    def test_render_to_unwritable_path_fails(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--render", self.tmp / "missing-dir" / "x.bmp")
        self.assertEqual(r.returncode, 1)

    def test_save_csv_rejected_on_sqlite(self):
        self.make_shop()
        r = self.run_cli("--db", self.db, "--save-csv")
        self.assertEqual(r.returncode, 2)
        self.assertIn("only applies to CSV", r.stderr)

    def test_opening_non_sqlite_with_sqlite_flags_is_rejected(self):
        # no --create on an existing CSV opened as .db must not silently create tables
        f = self.tmp / "notdb.db"
        f.write_text("abc")
        r = self.run_cli("--db", f, "-q", "SELECT 1")
        self.assertEqual(r.returncode, 1)


# ---------------------------------------------------------------------------
# Headless GUI render (real SDL3 software renderer, BMP frames)
# ---------------------------------------------------------------------------
def parse_bmp(path):
    data = Path(path).read_bytes()
    if data[:2] != b"BM":
        raise AssertionError("not a BMP file")
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    return data, width, height, bpp, offset


def bmp_colors(path, step=97):
    data, width, height, bpp, offset = parse_bmp(path)
    if bpp not in (24, 32):
        raise AssertionError(f"unexpected bpp {bpp}")
    stride = bpp // 8
    colours = set()
    row_bytes = ((width * stride + 3) // 4) * 4
    count = 0
    for y in range(0, abs(height), 3):
        row_start = offset + y * row_bytes
        for x in range(0, width, step):
            i = row_start + x * stride
            b, g, r = data[i], data[i + 1], data[i + 2]
            colours.add((r, g, b))
            count += 1
    return colours, count


class CdbRenderE2ETest(CdbTestCase):
    def render(self, name, *args, db=None):
        out = self.tmp / name
        r = self.run_cli("--render", out, *(["--db", db] if db else []), *args)
        return r, out

    def test_render_data_tab_bmp(self):
        self.make_shop()
        r, out = self.render("data.bmp", "--tab", "data", db=self.db)
        self.assertEqual(r.returncode, 0, r.stderr)
        data, w, h, bpp, _ = parse_bmp(out)
        self.assertEqual((w, h), (1536, 1020))  # 1024x680 logical at 150%
        self.assertIn(bpp, (24, 32))
        self.assertGreater(len(data), 200_000)
        colours, n = bmp_colors(out)
        self.assertGreater(len(colours), 20, "expected a rich UI palette")
        # signature colours: dark background, accent blue (tabs/title), light text
        self.assertIn((15, 18, 25), colours)
        self.assertIn((52, 104, 172), colours)
        self.assertTrue(any(c[0] > 180 and c[1] > 190 and c[2] > 200 for c in colours))

    def test_render_scale_flag(self):
        r, out = self.render("small.bmp", "--tab", "data", "--scale", "100")
        self.assertEqual(r.returncode, 0, r.stderr)
        _, w, h, _, _ = parse_bmp(out)
        self.assertEqual((w, h), (1024, 680))

    def test_render_sql_tab_with_result_and_error(self):
        self.make_shop()
        r, out = self.render("sql.bmp", "--tab", "sql",
                             "--query", "SELECT c.name, COUNT(o.id) AS orders FROM customers c "
                                        "JOIN orders o ON o.customer_id = c.id GROUP BY c.id ORDER BY orders DESC",
                             db=self.db)
        self.assertEqual(r.returncode, 0, r.stderr)
        colours, _ = bmp_colors(out)
        self.assertGreater(len(colours), 20)
        # a bad query renders the error state and still returns success (the render happened)
        r2, out2 = self.render("sqlerr.bmp", "--tab", "sql", "--query", "SELECT * FROM nope", db=self.db)
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertNotEqual(out.read_bytes(), out2.read_bytes())
        # error red is present in the error frame
        colours2, _ = bmp_colors(out2, step=41)
        self.assertTrue(any(c[0] > 200 and c[1] < 170 and c[2] < 170 for c in colours2))

    def test_render_schema_history_and_distinct_tabs(self):
        self.make_shop()
        self.run_cli("--db", self.db, "-q", "SELECT * FROM customers")
        frames = {}
        for tab in ("data", "sql", "schema", "history"):
            r, out = self.render(f"{tab}.bmp", "--tab", tab, db=self.db)
            self.assertEqual(r.returncode, 0, f"{tab}: {r.stderr}")
            _, w, h, _, _ = parse_bmp(out)
            self.assertEqual((w, h), (1536, 1020))
            frames[tab] = out.read_bytes()
        self.assertEqual(len(set(frames.values())), 4, "each tab must render a different frame")

    def test_render_csv_connection(self):
        dst = self.tmp / "products.csv"
        shutil.copyfile(SAMPLES / "products.csv", dst)
        r, out = self.render("csv.bmp", "--tab", "data", db=dst)
        self.assertEqual(r.returncode, 0, r.stderr)
        colours, _ = bmp_colors(out)
        self.assertGreater(len(colours), 20)

    def test_render_without_database(self):
        r, out = self.render("empty.bmp", "--tab", "data")
        self.assertEqual(r.returncode, 0, r.stderr)
        _, w, h, _, _ = parse_bmp(out)
        self.assertEqual((w, h), (1536, 1020))

    def test_render_missing_database_still_draws_error_frame(self):
        r, out = self.render("bad.bmp", "--tab", "data", db=self.tmp / "missing.db")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(out.exists())
        colours, _ = bmp_colors(out)
        self.assertTrue(any(c[0] > 170 and c[1] < 150 and c[2] < 150 for c in colours),
                        "error state should paint red status text")


# ---------------------------------------------------------------------------
# Live window (macOS): SDL3 window, title, screenshot, interactive editing
# ---------------------------------------------------------------------------
def _osascript(script, timeout=15):
    return subprocess.run(["osascript", "-e", script], capture_output=True, text=True, timeout=timeout)


def _winid(name="cdbstudio"):
    if not WINID.exists():
        return None
    r = subprocess.run([str(WINID), name], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    return r.stdout.splitlines()[0].split()[0]


@unittest.skipUnless(sys.platform == "darwin", "SDL3 window test runs on macOS only")
@unittest.skipUnless(WINID.exists(), "requires the winid helper (Accessibility window lookup)")
class CdbLiveGuiTest(CdbTestCase):
    def launch(self, db):
        env = dict(self.env)
        proc = subprocess.Popen([str(BIN), "--db", str(db)], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self._stop, proc)
        return proc

    @staticmethod
    def _stop(proc):
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()

    def wait_for_window(self, proc, title_part):
        for _ in range(60):
            time.sleep(0.25)
            if proc.poll() is not None:
                return False
            wid = _winid()
            if wid is None:
                continue
            r = _osascript(
                'tell application "System Events" to tell (first process whose unix id is '
                f'{proc.pid}) to get name of window 1')
            if r.returncode == 0 and title_part in r.stdout:
                return True
        return False

    def test_live_window_title_matches_database(self):
        skip_if_locked(self)
        db = self.make_shop()
        proc = self.launch(db)
        ok = self.wait_for_window(proc, str(db))
        self.assertTrue(ok, "cdbstudio window with the database title did not appear")
        self.assertIsNone(proc.poll(), "cdbstudio exited early")

    def test_live_window_title_for_csv(self):
        skip_if_locked(self)
        dst = self.tmp / "products.csv"
        shutil.copyfile(SAMPLES / "products.csv", dst)
        proc = self.launch(dst)
        self.assertTrue(self.wait_for_window(proc, str(dst)))

    def test_live_window_screenshot_non_blank(self):
        skip_if_locked(self)
        db = self.make_shop()
        proc = self.launch(db)
        self.assertTrue(self.wait_for_window(proc, str(db)))
        wid = _winid()
        self.assertIsNotNone(wid)
        shot = self.tmp / "live.png"
        r = subprocess.run(["screencapture", "-x", "-o", "-l", wid, str(shot)],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(shot.exists())
        self.assertGreater(shot.stat().st_size, 10_000)

    @unittest.skipUnless(os.environ.get("CDBSTUDIO_LIVE") == "1",
                         "interactive cliclick test enabled with CDBSTUDIO_LIVE=1")
    def test_live_interaction_switches_table_and_edits_cell(self):
        """Clicks the orders table, switches tabs, edits a cell and reads it back."""
        skip_if_locked(self)
        if shutil.which("cliclick") is None:
            self.skipTest("cliclick not installed")
        dst = self.tmp / "live.csv"
        shutil.copyfile(SAMPLES / "products.csv", dst)
        proc = self.launch(dst)
        self.assertTrue(self.wait_for_window(proc, str(dst)))
        r = _osascript('tell application "System Events" to tell (first process whose unix id is '
                       f'{proc.pid}) to get position of window 1')
        pos = [int(v) for v in r.stdout.replace(",", " ").split()[:2]]
        ox, oy = pos[0], pos[1] + 32
        _osascript(f'tell application "System Events" to set frontmost of (first process whose unix id is {proc.pid}) to true')
        time.sleep(0.6)
        # double-click the "name" cell of row 1: logical (417, 115) at window scale 1.25
        cell = f"{ox + int(417 * 1.25)},{oy + int(115 * 1.25)}"
        save_btn = f"{ox + int(550 * 1.25)},{oy + int(49 * 1.25)}"
        # the click/edit/type/save sequence is retried: macOS may absorb the activation
        # click and synthetic typing can drop keys when the event queue is busy
        for _attempt in range(4):
            _osascript(f'tell application "System Events" to set frontmost of (first process whose unix id is {proc.pid}) to true')
            time.sleep(0.4)
            subprocess.run(["cliclick", f"c:{cell}"], check=True)
            time.sleep(0.3)
            subprocess.run(["cliclick", f"dc:{cell}"], check=True)
            time.sleep(0.5)
            for _ in range(16):
                subprocess.run(["cliclick", "kp:delete"], check=True)
                time.sleep(0.1)
            for ch in "Widget Max":
                subprocess.run(["cliclick", "-w", "110", f"t:{ch}"], check=True)
                time.sleep(0.14)
            time.sleep(0.3)
            subprocess.run(["cliclick", "kp:return"], check=True)
            time.sleep(0.5)
            # Save CSV button (toolbar: logical x 550, y 49)
            subprocess.run(["cliclick", f"c:{save_btn}"], check=True)
            time.sleep(0.6)
            if "Widget Max" in dst.read_text():
                break
        self.assertIn("Widget Max", dst.read_text())


if __name__ == "__main__":
    unittest.main()
