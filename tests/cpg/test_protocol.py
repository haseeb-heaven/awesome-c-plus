"""Wire-protocol tests for cpg: handshake, simple + extended query, errors."""
import socket
import struct
import unittest

from harness import CpgServer, PgClient, PgError


class ProtocolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = CpgServer().start()

    @classmethod
    def tearDownClass(cls):
        cls.server.cleanup()

    def setUp(self):
        self.c = self.server.connect()

    def tearDown(self):
        self.c.close()

    def test_startup_reports_parameters(self):
        self.assertEqual(self.c.params.get("server_version"), "16.0")
        self.assertEqual(self.c.params.get("client_encoding"), "UTF8")
        self.assertEqual(self.c.params.get("standard_conforming_strings"), "on")
        self.assertTrue(self.c.params.get("cpg_version", "").startswith("cpg-"))

    def test_ssl_request_refused_then_plaintext(self):
        c = self.server.connect(ssl_request=True)
        self.assertEqual(c.scalar("SELECT 42"), "42")
        c.close()

    def test_select_constant(self):
        cols, rows, tag = self.c.query("SELECT 1")
        self.assertEqual(cols, ["?column?"])
        self.assertEqual(rows, [["1"]])
        self.assertEqual(tag, "SELECT 1")

    def test_ready_for_query_status(self):
        self.assertEqual(self.c.ready_status, "I")
        self.c.simple("BEGIN")
        self.assertEqual(self.c.ready_status, "T")
        self.c.simple("COMMIT")
        self.assertEqual(self.c.ready_status, "I")

    def test_empty_query(self):
        res = self.c.simple("   ")
        self.assertEqual(len(res), 1)
        self.assertTrue(res[0].get("empty"))

    def test_multiple_statements_simple_query(self):
        res = self.c.simple("CREATE TABLE proto_a (id INT); INSERT INTO proto_a VALUES (1); INSERT INTO proto_a VALUES (2); SELECT count(*) FROM proto_a;")
        tags = [r["tag"] for r in res]
        self.assertEqual(tags[0], "CREATE TABLE")
        self.assertEqual(tags[1], "INSERT 0 1")
        self.assertEqual(tags[2], "INSERT 0 1")
        self.assertEqual(res[3]["rows"], [["2"]])
        self.c.simple("DROP TABLE proto_a")

    def test_simple_query_error_stops_batch(self):
        with self.assertRaises(PgError) as ctx:
            self.c.simple("SELECT 1; SELECT * FROM nope; SELECT 2;")
        self.assertEqual(ctx.exception.code, "42P01")
        self.assertEqual(self.c.ready_status, "I")
        # connection still usable
        self.assertEqual(self.c.scalar("SELECT 7"), "7")

    def test_syntax_error_sqlstate(self):
        with self.assertRaises(PgError) as ctx:
            self.c.simple("SELEC 1")
        self.assertEqual(ctx.exception.code, "42601")

    def test_extended_query_roundtrip(self):
        self.c.simple("CREATE TABLE proto_ext (id INT PRIMARY KEY, name TEXT)")
        self.c.simple("INSERT INTO proto_ext VALUES (1,'one'),(2,'two')")
        out = self.c.extended("SELECT name FROM proto_ext WHERE id = $1", params=["2"])
        self.assertEqual(out["columns"], ["name"])
        self.assertEqual(out["rows"], [["two"]])
        self.assertEqual(out["completed"], ["SELECT 1"])
        # Describe on the prepared statement returns ParameterDescription + RowDescription
        self.c.parse("desc_s", "SELECT name FROM proto_ext WHERE id = $1")
        self.c.describe("S", "desc_s")
        self.c.close_stmt("S", "desc_s")
        self.c.sync()
        saw_param_desc = None
        saw_row_desc = False
        while True:
            t, b = self.c._read_msg()
            if t == "t":
                n = struct.unpack("!H", b[:2])[0]
                saw_param_desc = n
            elif t == "T":
                saw_row_desc = True
            elif t == "Z":
                break
        self.assertEqual(saw_param_desc, 1)
        self.assertTrue(saw_row_desc)
        self.c.simple("DROP TABLE proto_ext")

    def test_extended_parse_describe_only(self):
        out = self.c.extended("SELECT $1", params=["hello"])
        self.assertEqual(out["rows"], [["hello"]])
        self.assertTrue(out["columns"])  # RowDescription from Describe

    def test_extended_no_describe_returns_rows_without_rowdesc(self):
        self.c.parse("s1", "SELECT 5")
        self.c.bind("", "s1", [])
        self.c.execute("")
        self.c.close_stmt("S", "s1")
        self.c.sync()
        rows = []
        cols = []
        while True:
            t, b = self.c._read_msg()
            if t == "D":
                rows.append(b)
            elif t == "T":
                cols.append(b)
            elif t == "Z":
                break
        self.assertEqual(cols, [])
        self.assertEqual(len(rows), 1)

    def test_extended_error_ignored_until_sync(self):
        self.c.parse("bad", "SELECT * FROM does_not_exist")
        self.c.bind("", "bad", [])
        self.c.execute("")
        self.c.parse("good", "SELECT 1")
        self.c.bind("", "good", [])
        self.c.execute("")
        self.c.sync()
        messages = []
        while True:
            t, b = self.c._read_msg()
            messages.append(t)
            if t == "Z":
                break
        self.assertEqual(messages.count("E"), 1)
        self.assertNotIn("C", messages)  # good statement was skipped while in error
        # after Sync the session is usable again
        self.assertEqual(self.c.scalar("SELECT 3"), "3")

    def test_extended_binary_format_rejected(self):
        self.c.simple("CREATE TABLE proto_bin (id INT)")
        self.c.parse("s", "SELECT id FROM proto_bin WHERE id = $1")
        self.c.bind("", "s", ["1"], param_formats=[1])
        self.c.sync()
        err = None
        while True:
            t, b = self.c._read_msg()
            if t == "E":
                err = self.c._parse_error(b)
            if t == "Z":
                break
        self.assertIsNotNone(err)
        self.assertEqual(err["C"], "0A000")
        self.assertIn("binary", err["M"].lower())
        self.c.simple("DROP TABLE proto_bin")

    def test_extended_unknown_statement_and_portal(self):
        self.c.parse("nope", "SELECT 1")
        self.c.bind("", "missing", [])
        self.c.sync()
        err = None
        while True:
            t, b = self.c._read_msg()
            if t == "E":
                err = self.c._parse_error(b)
            if t == "Z":
                break
        self.assertIsNotNone(err)
        self.assertEqual(err["C"], "26000")

        self.c.describe("P", "missing")
        self.c.sync()
        err = None
        while True:
            t, b = self.c._read_msg()
            if t == "E":
                err = self.c._parse_error(b)
            if t == "Z":
                break
        self.assertEqual(err["C"], "34000")

    def test_extended_close_missing_statement_is_noop(self):
        # PostgreSQL: Close against a nonexistent statement is not an error
        self.c.close_stmt("S", "does_not_exist")
        self.c.sync()
        msgs = []
        while True:
            t, b = self.c._read_msg()
            msgs.append(t)
            if t == "Z":
                break
        self.assertIn("3", msgs)  # CloseComplete
        self.assertNotIn("E", msgs)
        self.assertEqual(self.c.scalar("SELECT 1"), "1")

    def test_extended_empty_query(self):
        out = self.c.extended("")
        self.assertEqual(out["rows"], [])

    def test_unknown_message_type_yields_error(self):
        self.c._send(b"?", b"")
        self.c.sock.settimeout(5)
        t, b = self.c._read_msg()
        # Server answers with an error and then a ReadyForQuery, or closes.
        self.assertEqual(t, "E")
        fields = self.c._parse_error(b)
        self.assertEqual(fields["C"], "08P01")

    def test_bad_protocol_version_rejected(self):
        s = socket.create_connection(("127.0.0.1", self.server.port), timeout=5)
        params = b"user\x00cpg\x00\x00"
        s.sendall(struct.pack("!II", len(params) + 8, 2 << 16) + params)
        data = s.recv(4096)
        s.close()
        self.assertTrue(data.startswith(b"E"))
        self.assertIn(b"0A000", data)

    def test_terminate_closes_connection(self):
        c = self.server.connect()
        c._send(b"X", b"")
        c.sock.settimeout(5)
        self.assertEqual(c.sock.recv(16), b"")
        c.sock.close()

    def test_parameter_status_keys_present(self):
        for k in ("server_version", "server_encoding", "client_encoding", "DateStyle", "standard_conforming_strings"):
            self.assertIn(k, self.c.params)


if __name__ == "__main__":
    unittest.main()
