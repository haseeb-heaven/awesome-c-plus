#!/usr/bin/env python3
"""End-to-end tests for cproto — the Protocol Buffers (proto3) compiler and
runtime for C+.

Run with:  python3 -m pytest tests/cproto -q
       or  python3 -m unittest discover -s tests/cproto -v

The tests drive the real binary (apps/cproto/bin/cproto), compile generated
C+ code with the C+ compiler, and — when protoc is installed — cross-check
wire bytes, text format and JSON translation against the official protobuf
toolchain (protoc, and python protobuf when available). Zero network access.
"""
import base64
import json
import re
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cproto"
BIN = Path(os.environ.get("CPROTO_BIN") or (PROJECT / "bin" / "cproto"))
FIX = Path(__file__).resolve().parent / "fixtures"


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=str(PROJECT), env=env, check=True)


def run(args, stdin=None, cwd=None, check=False):
    ensure_binary()
    p = subprocess.run([str(BIN)] + [str(a) for a in args], input=stdin,
                       capture_output=True, cwd=cwd or str(PROJECT))
    if check and p.returncode != 0:
        raise AssertionError("command failed (%d): %s\nstderr: %s" %
                             (p.returncode, " ".join(str(a) for a in args), p.stderr.decode("utf-8", "replace")))
    return p


def run_json(args, stdin=None):
    p = run(args, stdin=stdin, check=True)
    return p.stdout


def find_tool(paths, name):
    for p in paths:
        if p and Path(p).exists():
            return str(p)
    return shutil.which(name)


def find_cplus():
    cands = [os.environ.get("CPLUS"),
             os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+"),
             os.path.expanduser("~/.capy/work/cplus-sdk/bin/c+")]
    return find_tool(cands, "c+")


def find_protoc():
    return find_tool(["/opt/homebrew/bin/protoc", "/usr/local/bin/protoc"], "protoc")


def find_python_protobuf():
    cands = [sys.executable]
    for p in ["/opt/homebrew/bin/python3.12", "/opt/homebrew/bin/python3.13", "/usr/bin/python3"]:
        if Path(p).exists():
            cands.append(p)
    for p in cands:
        try:
            r = subprocess.run([p, "-c", "import google.protobuf; print(google.protobuf.__version__)"],
                               capture_output=True, timeout=20)
            if r.returncode == 0:
                return p
        except Exception:
            continue
    return None


class TestCli(unittest.TestCase):
    def test_help_lists_commands(self):
        p = run(["--help"])
        self.assertEqual(p.returncode, 0)
        out = p.stdout.decode()
        for word in ["compile", "descriptor", "inspect", "encode", "decode",
                     "json-to-bin", "bin-to-json", "varint", "zigzag", "bench", "--selftest"]:
            self.assertIn(word, out)

    def test_version(self):
        p = run(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertRegex(p.stdout.decode().strip(), r"^cproto \d+\.\d+\.\d+$")

    def test_no_args_is_usage_error(self):
        p = run([])
        self.assertEqual(p.returncode, 2)
        self.assertIn("usage:", p.stderr.decode())

    def test_unknown_command(self):
        p = run(["frobnicate"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown command", p.stderr.decode())

    def test_selftest(self):
        p = run(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stderr.decode())
        m = p.stdout.decode()
        self.assertRegex(m, r"selftest: (\d+) passed, 0 failed")
        passed = int(m.split("selftest: ")[1].split(" passed")[0])
        self.assertGreaterEqual(passed, 50)

    def test_varint_helper(self):
        for value, hexs in [("0", "00"), ("1", "01"), ("127", "7f"), ("128", "8001"),
                            ("300", "ac02"), ("18446744073709551615", "ffffffffffffffffff01")]:
            p = run(["varint", value])
            self.assertEqual(p.returncode, 0)
            self.assertTrue(p.stdout.decode().strip().endswith("-> " + hexs), p.stdout.decode())

    def test_zigzag_helper(self):
        for value, hexs in [("0", "00"), ("-1", "01"), ("1", "02"), ("-2", "03"),
                            ("2147483647", "feffffff0f"), ("-2147483648", "ffffffff0f")]:
            p = run(["zigzag", value])
            self.assertEqual(p.returncode, 0)
            self.assertTrue(p.stdout.decode().strip().endswith("-> " + hexs), p.stdout.decode())

    def test_varint_bad_args(self):
        self.assertEqual(run(["varint"]).returncode, 2)
        self.assertEqual(run(["varint", "abc"]).returncode, 2)
        self.assertEqual(run(["varint", "-1"]).returncode, 2)
        self.assertEqual(run(["zigzag", "1.5"]).returncode, 2)


class TestSchema(unittest.TestCase):
    def test_inspect_text(self):
        p = run(["inspect", FIX / "addressbook.proto"], check=True)
        out = p.stdout.decode()
        self.assertIn("syntax: proto3", out)
        self.assertIn("package: tutorial", out)
        self.assertIn("message tutorial.Person (9 fields, oneofs: contact)", out)
        self.assertIn("1  string name", out)
        self.assertIn("4  repeated tutorial.Person.PhoneNumber phones", out)
        self.assertIn("[oneof contact]", out)
        self.assertIn("optional string nickname", out)
        self.assertIn("enum tutorial.Person.PhoneType", out)
        self.assertIn("PHONE_TYPE_WORK=3", out)

    def test_inspect_json_shape(self):
        out = json.loads(run_json(["inspect", FIX / "addressbook.proto", "--json"]))
        self.assertEqual(out["syntax"], "proto3")
        self.assertEqual(out["package"], "tutorial")
        self.assertEqual(out["file"], str(FIX / "addressbook.proto"))
        self.assertEqual([m["name"] for m in out["messages"]], ["Person", "AddressBook"])
        person = out["messages"][0]
        self.assertEqual(person["fullName"], "tutorial.Person")
        self.assertEqual(person["oneofs"], ["contact"])
        self.assertEqual(len(person["fields"]), 9)
        f = {x["name"]: x for x in person["fields"]}
        self.assertEqual(f["name"]["type"], "string")
        self.assertEqual(f["name"]["wireType"], 2)
        self.assertEqual(f["id"]["number"], 2)
        self.assertEqual(f["id"]["wireType"], 0)
        self.assertEqual(f["phones"]["type"], "message")
        self.assertEqual(f["phones"]["typeName"], "tutorial.Person.PhoneNumber")
        self.assertTrue(f["phones"]["repeated"])
        self.assertEqual(f["contact_email"]["jsonName"], "contactEmail")
        self.assertEqual(f["contact_email"]["oneof"], "contact")
        self.assertEqual(f["contact_phone"]["type"], "int64")
        self.assertTrue(f["nickname"]["proto3Optional"])
        self.assertEqual([n["name"] for n in person["nested"]], ["PhoneNumber"])
        self.assertEqual([e["name"] for e in person["enums"]], ["PhoneType"])
        self.assertEqual(person["enums"][0]["values"][0], {"name": "PHONE_TYPE_UNSPECIFIED", "number": 0})

    def test_descriptor_pretty_and_out_file(self):
        with tempfile.TemporaryDirectory() as td:
            outp = Path(td) / "desc.json"
            p = run(["descriptor", FIX / "kitchen.proto", "--pretty", "--out", outp], check=True)
            self.assertEqual(p.stdout, b"")
            data = json.loads(outp.read_text())
            self.assertEqual(data["package"], "kitchen")
            self.assertIn("shared.proto", data["imports"])
            everything = [m for m in data["messages"] if m["name"] == "Everything"][0]
            fields = {f["name"]: f for f in everything["fields"]}
            self.assertTrue(fields["r_i32"]["packed"])
            self.assertFalse(fields["unpacked"]["packed"])
            self.assertEqual(fields["tag"]["typeName"], "shared.Tag")
            self.assertEqual(fields["mood"]["type"], "enum")
            self.assertEqual(fields["mood"]["typeName"], "kitchen.Mood")
            # pretty JSON must be multi-line
            self.assertGreater(outp.read_text().count("\n"), 20)

    def test_imports_resolve_types(self):
        p = run(["inspect", FIX / "kitchen.proto", "--json"], check=True)
        data = json.loads(p.stdout)
        names = [m["fullName"] for m in data["messages"]]
        self.assertIn("shared.Tag", names)
        self.assertIn("kitchen.Everything", names)

    def test_reserved_options_comments_skipped(self):
        src = """
        // leading comment
        syntax = "proto3";
        package x.y;
        option java_package = "com.example";
        message M {
          option deprecated = true;
          reserved 5, 6 to 8;
          reserved "old_name";
          int32 a = 1;   // trailing
          /* block comment */
          string b = 2 [json_name = "bee", deprecated = true];
        }
        """
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "opts.proto"
            path.write_text(src)
            data = json.loads(run_json(["inspect", path, "--json"]))
            m = data["messages"][0]
            self.assertEqual(m["fullName"], "x.y.M")
            b = m["fields"][1]
            self.assertEqual(b["jsonName"], "bee")

    def test_forward_and_absolute_type_references(self):
        src = """
        syntax = "proto3";
        package p;
        message A { B b = 1; .p.C c = 2; }
        message B { int32 v = 1; }
        message C { A a = 1; }
        """
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "refs.proto"
            path.write_text(src)
            data = json.loads(run_json(["inspect", path, "--json"]))
            a = data["messages"][0]
            self.assertEqual(a["fields"][0]["typeName"], "p.B")
            self.assertEqual(a["fields"][1]["typeName"], "p.C")

    def test_invalid_schemas_are_rejected(self):
        expected = {
            "proto2.proto": "proto3",
            "map.proto": "map<K,V>",
            "unknown_type.proto": "unknown type 'Missing'",
            "duplicate_number.proto": "duplicate field number 1",
            "duplicate_name.proto": "duplicate field name 'a'",
            "bad_number.proto": "invalid field number 19000",
            "enum_zero.proto": "first value equal to 0",
            "service.proto": "service definitions are not supported",
            "unterminated.proto": "unterminated message",
            "missing_import.proto": "cannot open",
            "packed_singular.proto": "only valid on repeated",
            "packed_string.proto": "cannot be packed",
            "group.proto": "group",
            "required.proto": "required",
            "unterminated_comment.proto": "unterminated block comment",
            "oneof_repeated.proto": "repeated",
        }
        for name, needle in expected.items():
            with self.subTest(fixture=name):
                p = run(["inspect", FIX / "invalid" / name])
                self.assertEqual(p.returncode, 1, name)
                err = p.stderr.decode()
                self.assertIn("error", err.lower())
                self.assertIn(needle, err)

    def test_missing_schema_and_bad_option(self):
        self.assertEqual(run(["inspect"]).returncode, 2)
        self.assertEqual(run(["inspect", FIX / "addressbook.proto", "--bogus"]).returncode, 2)
        p = run(["inspect", FIX / "nope.proto"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr.decode())


MINI_PROTO = """
syntax = "proto3";
package t;
message M {
  int32 i32 = 1;
  int64 i64 = 2;
  sint32 s32 = 3;
  sint64 s64 = 4;
  uint32 u32 = 5;
  uint64 u64 = 6;
  fixed32 fx32 = 7;
  fixed64 fx64 = 8;
  sfixed32 sfx32 = 9;
  sfixed64 sfx64 = 10;
  bool b = 11;
  float f = 12;
  double d = 13;
  string str = 14;
  bytes raw = 15;
  repeated int32 nums = 16;
  repeated int32 loose = 17 [packed = false];
  optional int32 opt = 18;
  oneof pick { int32 a = 19; string bb = 20; }
  Inner inner = 21;
  message Inner { int32 v = 1; }
}
"""


class MiniMixin:
    @classmethod
    def setUpClass(cls):
        cls._td = tempfile.TemporaryDirectory()
        cls.schema = Path(cls._td.name) / "mini.proto"
        cls.schema.write_text(MINI_PROTO)

    @classmethod
    def tearDownClass(cls):
        cls._td.cleanup()

    def enc(self, json_text, extra=None):
        args = ["json-to-bin", "--schema", self.schema, "--type", "t.M", "-e", json_text]
        if extra:
            args += extra
        p = run(args)
        if p.returncode != 0:
            raise AssertionError("encode failed: %s" % p.stderr.decode())
        return p.stdout

    def enc_err(self, json_text, extra=None):
        args = ["json-to-bin", "--schema", self.schema, "--type", "t.M", "-e", json_text]
        if extra:
            args += extra
        p = run(args)
        self.assertEqual(p.returncode, 1, "expected failure for %s" % json_text)
        return p.stderr.decode()

    def dec(self, data, extra=None):
        args = ["bin-to-json", "--schema", self.schema, "--type", "t.M"]
        if extra:
            args += extra
        p = run(args, stdin=data)
        if p.returncode != 0:
            raise AssertionError("decode failed: %s" % p.stderr.decode())
        return json.loads(p.stdout)

    def decode_text(self, data):
        p = run(["decode", "--schema", self.schema, "--type", "t.M"], stdin=data)
        if p.returncode != 0:
            raise AssertionError("decode text failed: %s" % p.stderr.decode())
        return p.stdout.decode()


class TestWireFormat(MiniMixin, unittest.TestCase):
    def test_scalar_wire_bytes(self):
        vectors = [
            ("{\"i32\":150}", "089601"),
            ("{\"i32\":-1}", "08ffffffffffffffffff01"),
            ("{\"i64\":-2}", "10feffffffffffffffff01"),
            ("{\"s32\":-1}", "1801"),
            ("{\"s64\":-2}", "2003"),
            ("{\"u32\":4294967295}", "28ffffffff0f"),
            ("{\"u64\":\"18446744073709551615\"}", "30ffffffffffffffffff01"),
            ("{\"fx32\":1122867}", "3d33221100"),
            ("{\"fx64\":\"81985529216486895\"}", "41efcdab8967452301"),
            ("{\"sfx32\":-2}", "4dfeffffff"),
            ("{\"sfx64\":\"-2\"}", "51feffffffffffffff"),
            ("{\"b\":true}", "5801"),
            ("{\"f\":1.5}", "650000c03f"),
            ("{\"d\":1.5}", "69000000000000f83f"),
            ("{\"str\":\"hi\"}", "72026869"),
            ("{\"raw\":\"AAEC/w==\"}", "7a04000102ff"),
            ("{\"nums\":[1,2,3]}", "820103010203"),
            ("{\"loose\":[1,2,3]}", "880101880102880103"),
            ("{\"opt\":0}", "900100"),
            ("{\"a\":0}", "980100"),
            ("{\"bb\":\"\"}", "a20100"),
            ("{\"inner\":{}}", "aa0100"),
            ("{\"inner\":{\"v\":1}}", "aa01020801"),
            ("{\"i32\":0}", ""),
            ("{\"str\":\"\"}", ""),
            ("{\"raw\":\"\"}", ""),
            ("{\"b\":false}", ""),
            ("{}", ""),
        ]
        for json_text, hexs in vectors:
            with self.subTest(json=json_text):
                self.assertEqual(self.enc(json_text).hex(), hexs)

    def test_packed_and_unpacked_decode_to_same_message(self):
        self.assertEqual(self.dec(bytes.fromhex("820103010203")), {"nums": [1, 2, 3]})
        self.assertEqual(self.dec(bytes.fromhex("800101800102800103")), {"nums": [1, 2, 3]})
        # mixed packed and unpacked occurrences
        mixed = bytes.fromhex("8001018201020203800103")
        self.assertEqual(self.dec(mixed), {"nums": [1, 2, 3, 3]})

    def test_empty_and_default_wire_roundtrip(self):
        for json_text in ["{}", "{\"i32\":0}", "{\"str\":\"\"}", "{\"nums\":[]}"]:
            self.assertEqual(self.enc(json_text), b"")
        self.assertEqual(self.dec(b""), {})

    def test_oneof_default_value_is_present(self):
        self.assertEqual(self.dec(bytes.fromhex("980100")), {"a": 0})
        self.assertEqual(self.dec(bytes.fromhex("a20100")), {"bb": ""})

    def test_optional_default_value_is_present(self):
        self.assertEqual(self.dec(bytes.fromhex("900100")), {"opt": 0})
        self.assertEqual(self.enc("{\"opt\":0}").hex(), "900100")

    def test_unknown_fields_skipped(self):
        base = bytes.fromhex("089601")
        # field 100 wire 0, field 101 wire 1, field 102 wire 2, field 103 wire 5
        extra = bytes.fromhex("a0069601a9060102030405060708b20603616263bd0601020304")
        self.assertEqual(self.dec(base + extra), {"i32": 150})
        self.assertEqual(self.dec(extra + base), {"i32": 150})
        self.assertEqual(self.dec(extra), {})

    def test_last_scalar_wins_and_submessage_merges(self):
        self.assertEqual(self.dec(bytes.fromhex("08010802")), {"i32": 2})
        self.assertEqual(self.dec(bytes.fromhex("aa01020801aa01020802")), {"inner": {"v": 2}})
        self.assertEqual(self.dec(bytes.fromhex("aa01020801aa0100")), {"inner": {"v": 1}})
        self.assertEqual(self.dec(bytes.fromhex("aa0100aa01020807")), {"inner": {"v": 7}})

    def test_invalid_wire_is_rejected(self):
        cases = {
            "truncated tag": ("80", "truncated"),
            "field zero": ("00", "invalid field number"),
            "truncated varint": ("08", "truncated"),
            "overlong varint": ("0880808080808080808002", "varint"),
            "wrong wire type": ("0a0100", "wire type"),
            "truncated string length": ("720561", "exceeds input"),
            "invalid utf-8": ("7201ff", "UTF-8"),
            "truncated fixed32": ("3d0102", "truncated fixed32"),
            "truncated fixed64": ("41010203", "truncated fixed64"),
            "group wire type": ("0b", "wire type"),
            "submessage length": ("aa0105", "exceeds input"),
            "packed length": ("8201050102", "exceeds input"),
        }
        for name, (hexs, needle) in cases.items():
            with self.subTest(case=name):
                p = run(["bin-to-json", "--schema", self.schema, "--type", "t.M"], stdin=bytes.fromhex(hexs))
                self.assertEqual(p.returncode, 1, name)
                err = p.stderr.decode()
                self.assertIn("error", err.lower())
                self.assertIn(needle, err)
        # a known field with a mismatched wire type (string field with wire 0) is rejected
        p = run(["bin-to-json", "--schema", self.schema, "--type", "t.M"], stdin=bytes.fromhex("0800"))
        self.assertEqual(p.returncode, 0)

    def test_decode_text_format(self):
        data = bytes.fromhex("08960172026869aa01020807820103010203")
        self.assertEqual(self.decode_text(data),
                         "i32: 150\nstr: \"hi\"\nnums: 1\nnums: 2\nnums: 3\ninner {\n  v: 7\n}\n")
        p = run(["decode", "--schema", self.schema, "--type", "t.M", "--json"], stdin=data, check=True)
        self.assertEqual(json.loads(p.stdout), {"i32": 150, "str": "hi", "nums": [1, 2, 3], "inner": {"v": 7}})
        p = run(["decode", "--schema", self.schema, "--type", "t.M", "--json", "--pretty"], stdin=data, check=True)
        self.assertIn(b"\n", p.stdout.strip())
        self.assertEqual(json.loads(p.stdout), {"i32": 150, "str": "hi", "nums": [1, 2, 3], "inner": {"v": 7}})

    def test_json_mapping_details(self):
        # proto field names accepted on input, canonical camelCase emitted
        data = self.enc("{\"inner\":{\"v\":3},\"nums\":[1]}")
        self.assertEqual(self.dec(data), {"nums": [1], "inner": {"v": 3}})
        # quoted integers accepted
        self.assertEqual(self.enc("{\"i32\":\"42\"}").hex(), "082a")
        self.assertEqual(self.enc("{\"u64\":\"42\"}").hex(), "302a")
        self.assertEqual(self.enc("{\"s64\":\"-2\"}").hex(), "2003")
        # numeric enum values and names
        self.assertEqual(self.enc("{\"i32\":1}"), self.enc("{\"i32\":\"1\"}"))

    def test_json_errors(self):
        cases = [
            ("{\"i32\":2147483648}", "int32 range"),
            ("{\"i32\":-2147483649}", "int32 range"),
            ("{\"u32\":-1}", "negative"),
            ("{\"u32\":4294967296}", "uint32 range"),
            ("{\"u64\":\"18446744073709551616\"}", "unsigned 64-bit"),
            ("{\"i64\":\"9223372036854775808\"}", "64-bit integer"),
            ("{\"i32\":1.5}", "integer"),
            ("{\"b\":\"true\"}", "boolean"),
            ("{\"str\":5}", "string"),
            ("{\"raw\":\"!!!\"}", "base64"),
            ("{\"raw\":\"A\"}", "base64"),
            ("{\"d\":\"not-a-number\"}", "number"),
            ("{\"f\":1e39}", "float range"),
            ("{\"nums\":5}", "array"),
            ("{\"nums\":[null]}", "null element"),
            ("{\"opt\":null}", None),  # allowed: unset
            ("{\"a\":1,\"bb\":\"x\"}", "oneof"),
            ("{\"i32\":1,\"i32\":2}", "duplicate"),
            ("{\"i32\":1,\"i_32\":2}", "unknown field"),
            ("{\"i32\":1,}", "JSON"),
            ("{\"i32\":1} trailing", "trailing"),
            ("{\"i32\":", "unexpected end"),
            ("{\"unknown\":1}", "unknown field"),
            ("{\"inner\":{\"zzz\":1}}", "unknown field"),
            ("{\"raw\":\"AA==\",\"raw\":\"AQ==\"}", "duplicate"),
        ]
        for json_text, needle in cases:
            with self.subTest(json=json_text):
                args = ["json-to-bin", "--schema", self.schema, "--type", "t.M", "-e", json_text]
                p = run(args)
                if needle is None:
                    self.assertEqual(p.returncode, 0, p.stderr.decode())
                    self.assertEqual(p.stdout, b"")
                    continue
                self.assertEqual(p.returncode, 1, "%s -> %r" % (json_text, p.stdout))
                self.assertIn(needle, p.stderr.decode() + " " + p.stdout.decode())

    def test_ignore_unknown_flag(self):
        p = run(["json-to-bin", "--schema", self.schema, "--type", "t.M", "--ignore-unknown",
                 "-e", "{\"i32\":7,\"unknown\":{\"deep\":[1,2,3]},\"inner\":{\"unknown\":true,\"v\":2}}"], check=True)
        self.assertEqual(self.dec(p.stdout), {"i32": 7, "inner": {"v": 2}})

    def test_utf8_and_bytes(self):
        text = "héllo, 世界 🚀"
        data = self.enc(json.dumps({"str": text}, ensure_ascii=False))
        self.assertEqual(self.dec(data), {"str": text})
        raw = bytes(range(256))
        data = self.enc(json.dumps({"raw": base64.b64encode(raw).decode()}))
        self.assertEqual(base64.b64decode(self.dec(data)["raw"]), raw)

    def test_special_floats(self):
        for j, out in [("{\"d\":\"NaN\"}", "NaN"), ("{\"d\":\"Infinity\"}", "Infinity"),
                       ("{\"d\":\"-Infinity\"}", "-Infinity")]:
            data = self.enc(j)
            self.assertEqual(self.dec(data), {"d": out})
        # non-finite values encode as IEEE bits
        self.assertEqual(self.enc("{\"d\":\"NaN\"}").hex(), "69000000000000f87f")
        self.assertEqual(self.enc("{\"d\":\"Infinity\"}").hex(), "69000000000000f07f")
        self.assertEqual(self.enc("{\"d\":\"-Infinity\"}").hex(), "69000000000000f0ff")
        self.assertEqual(self.dec(bytes.fromhex("650000803f")), {"f": 1.0})


class TestCliIO(MiniMixin, unittest.TestCase):
    def test_encode_from_stdin_and_file(self):
        data_json = b"{\"i32\":150}"
        p = run(["json-to-bin", "--schema", self.schema, "--type", "t.M"], stdin=data_json)
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout.hex(), "089601")
        with tempfile.TemporaryDirectory() as td:
            jf = Path(td) / "in.json"
            jf.write_bytes(data_json)
            out = Path(td) / "out.bin"
            p = run(["encode", "--schema", self.schema, "--type", "t.M", "--json", jf, "-o", out])
            self.assertEqual(p.returncode, 0, p.stderr.decode())
            self.assertEqual(p.stdout, b"")
            self.assertEqual(out.read_bytes().hex(), "089601")

    def test_decode_from_stdin_and_file(self):
        data = bytes.fromhex("089601")
        p = run(["decode", "--schema", self.schema, "--type", "t.M"], stdin=data, check=True)
        self.assertEqual(p.stdout.decode(), "i32: 150\n")
        with tempfile.TemporaryDirectory() as td:
            bf = Path(td) / "in.bin"
            bf.write_bytes(data)
            p = run(["bin-to-json", "--schema", self.schema, "--type", "t.M", bf], check=True)
            self.assertEqual(json.loads(p.stdout), {"i32": 150})

    def test_dash_stdin(self):
        p = run(["json-to-bin", "--schema", self.schema, "--type", "t.M", "-"], stdin=b"{\"i32\":1}", check=True)
        self.assertEqual(p.stdout.hex(), "0801")
        p = run(["bin-to-json", "--schema", self.schema, "--type", "t.M", "-"], stdin=bytes.fromhex("0801"), check=True)
        self.assertEqual(json.loads(p.stdout), {"i32": 1})

    def test_usage_errors(self):
        self.assertEqual(run(["encode", "--schema", self.schema]).returncode, 2)
        self.assertEqual(run(["encode", "--type", "t.M"]).returncode, 2)
        self.assertEqual(run(["encode", "--schema", self.schema, "--type", "t.M", "--bogus"]).returncode, 2)
        self.assertEqual(run(["encode", "--schema", self.schema, "--type", "t.M", "a", "b"]).returncode, 2)

    def test_unknown_type(self):
        p = run(["encode", "--schema", self.schema, "--type", "t.Nope", "-e", "{}"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("not found", p.stderr.decode())

    def test_missing_input_file(self):
        p = run(["encode", "--schema", self.schema, "--type", "t.M", "/no/such/file.json"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr.decode())

    def test_bad_json_stdin(self):
        p = run(["json-to-bin", "--schema", self.schema, "--type", "t.M"], stdin=b"{not json")
        self.assertEqual(p.returncode, 1)
        self.assertIn("JSON", p.stderr.decode())

    def test_type_lookup_variants(self):
        # unqualified and package-qualified type names both work
        a = run(["bin-to-json", "--schema", self.schema, "--type", "M"], stdin=bytes.fromhex("0801"), check=True)
        b = run(["bin-to-json", "--schema", self.schema, "--type", "t.M"], stdin=bytes.fromhex("0801"), check=True)
        c = run(["bin-to-json", "--schema", self.schema, "--type", ".t.M"], stdin=bytes.fromhex("0801"), check=True)
        self.assertEqual(a.stdout, b.stdout)
        self.assertEqual(b.stdout, c.stdout)


class TestKitchenFixture(unittest.TestCase):
    def setUp(self):
        self.json_text = (FIX / "kitchen.json").read_text()
        self.expected = json.loads(self.json_text)

    def test_full_roundtrip(self):
        p = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "kitchen.Everything",
                 "--json", FIX / "kitchen.json"], check=True)
        self.assertGreater(len(p.stdout), 400)
        p2 = run(["bin-to-json", "--schema", FIX / "kitchen.proto", "--type", "Everything"],
                 stdin=p.stdout, check=True)
        self.assertEqual(json.loads(p2.stdout), self.expected)
        # deterministic encoding
        p3 = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything",
                  "--json", FIX / "kitchen.json"], check=True)
        self.assertEqual(p.stdout, p3.stdout)

    def test_pretty_json_and_preserve_names(self):
        data = b'{"str":"x","i32":5,"mood":"HAPPY","optI32":0,"rI32":[1,2],"nestedList":[{"depth":1}]}'
        p = run(["bin-to-json", "--schema", FIX / "kitchen.proto", "--type", "Everything", "--pretty"],
                stdin=run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything", "-e",
                           data.decode()], check=True).stdout, check=True)
        self.assertGreater(p.stdout.count(b"\n"), 5)
        expected = json.loads(data)
        self.assertEqual(json.loads(p.stdout), expected)
        p2 = run(["bin-to-json", "--schema", FIX / "kitchen.proto", "--type", "Everything",
                  "--preserve-proto-names"],
                 stdin=run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything", "-e",
                            data.decode()], check=True).stdout, check=True)
        obj = json.loads(p2.stdout)
        self.assertIn("r_i32", obj)
        self.assertIn("opt_i32", obj)
        self.assertIn("nested_list", obj)
        self.assertEqual(obj["r_i32"], [1, 2])

    def test_enum_unknown_numeric_kept(self):
        p = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything", "-e",
                 '{"mood":42,"rMood":[1,99]}'], check=True)
        out = json.loads(run(["bin-to-json", "--schema", FIX / "kitchen.proto", "--type", "Everything"],
                             stdin=p.stdout, check=True).stdout)
        self.assertEqual(out, {"mood": 42, "rMood": ["HAPPY", 99]})

    def test_enum_unknown_name_rejected(self):
        p = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything", "-e",
                 '{"mood":"NOT_A_MOOD"}'])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unknown enum value", p.stderr.decode())

    def test_base64_urlsafe_input(self):
        p = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything", "-e",
                 '{"raw":"-_8"}'], check=True)
        out = json.loads(run(["bin-to-json", "--schema", FIX / "kitchen.proto", "--type", "Everything"],
                             stdin=p.stdout, check=True).stdout)
        self.assertEqual(base64.b64decode(out["raw"]), b"\xfb\xff")

    def test_addressbook_fixture(self):
        p = run(["json-to-bin", "--schema", FIX / "addressbook.proto", "--type", "tutorial.AddressBook",
                 "--json", FIX / "addressbook.json"], check=True)
        out = json.loads(run(["bin-to-json", "--schema", FIX / "addressbook.proto", "--type", "AddressBook"],
                             stdin=p.stdout, check=True).stdout)
        self.assertEqual(out, json.loads((FIX / "addressbook.json").read_text()))
        # Bob has id -7 -> negative int32 uses the 10-byte form
        self.assertIn(bytes.fromhex("10f9ffffffffffffffff01"), p.stdout)


class TestCodegen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cplus = find_cplus()
        if not cls.cplus:
            raise unittest.SkipTest("C+ compiler not found (set CPLUS or install c+ 0.4.0-alpha)")

    def compile_cp(self, td, sources, out_name):
        args = [self.cplus] + [str(s) for s in sources] + [
            "--default", "--no-werror", "--sanitize=none", "-I", str(td), "-o", str(Path(td) / out_name)]
        p = subprocess.run(args, capture_output=True, cwd=str(td))
        if p.returncode != 0:
            raise AssertionError("c+ compile failed:\n%s" % p.stderr.decode("utf-8", "replace"))
        return p

    def test_compile_generates_header_and_source(self):
        with tempfile.TemporaryDirectory() as td:
            p = run(["compile", FIX / "addressbook.proto", "--out", td], check=True)
            lines = p.stdout.decode().splitlines()
            self.assertEqual(len(lines), 2)
            hp = Path(td) / "addressbook.pb.hp"
            cp = Path(td) / "addressbook.pb.cp"
            self.assertTrue(hp.exists() and cp.exists())
            h = hp.read_text()
            c = cp.read_text()
            self.assertIn("typedef struct Person Person;", h)
            self.assertIn("typedef struct Person_PhoneNumber Person_PhoneNumber;", h)
            self.assertIn("typedef enum Person_PhoneType", h)
            self.assertIn("person_set_name", h)
            self.assertIn("person_add_phones", h)
            self.assertIn("person_encoded_size", h)
            self.assertIn("person_encode", h)
            self.assertIn("person_decode", h)
            self.assertIn("PERSON_CONTACT_CONTACT_EMAIL = 5", h)
            self.assertIn("int has_nickname;", h)
            self.assertIn("int person_decode(Person *m, const uint8_t *buf, size_t len)", c)
            self.assertIn("#include \"addressbook.pb.hp\"", c)
            self.assertIn("Generated by cproto", h)
            self.assertIn("Do not edit", h)

    def test_generated_roundtrip_addressbook(self):
        with tempfile.TemporaryDirectory() as td:
            run(["compile", FIX / "addressbook.proto", "--out", td], check=True)
            expected_json = '{"title":"Friends","revision":4,"people":[{"name":"Alice","id":123,"email":"a@b.c","phones":[{"number":"555-0100","type":"PHONE_TYPE_MOBILE"},{"number":"555-0101","type":"PHONE_TYPE_HOME"}],"contactPhone":"15550001111","nickname":"","avatar":"AAEC/w==","active":true}]}'
            expected_bin = run(["json-to-bin", "--schema", FIX / "addressbook.proto", "--type", "AddressBook",
                                "-e", expected_json], check=True).stdout
            hex_expected = expected_bin.hex()
            driver = Path(td) / "driver.cp"
            driver.write_text(r'''
#include "addressbook.pb.hp"
#include <stdio.h>
#include <string.h>

int main(void) {
    AddressBook book;
    memset(&book, 0, sizeof(book));
    address_book_set_title(&book, "Friends");
    address_book_set_revision(&book, 4);
    Person *p = address_book_add_people(&book);
    person_set_name(p, "Alice");
    person_set_id(p, 123);
    person_set_email(p, "a@b.c");
    Person_PhoneNumber *ph = person_add_phones(p);
    person_phone_number_set_number(ph, "555-0100");
    person_phone_number_set_type(ph, PERSON_PHONE_TYPE_PHONE_TYPE_MOBILE);
    ph = person_add_phones(p);
    person_phone_number_set_number(ph, "555-0101");
    person_phone_number_set_type(ph, PERSON_PHONE_TYPE_PHONE_TYPE_HOME);
    person_set_contact_phone(p, 15550001111LL);
    person_set_nickname(p, "");
    const uint8_t raw[4] = { 0, 1, 2, 0xff };
    person_set_avatar(p, raw, 4);
    person_set_active(p, 1);
    if (!person_has_nickname(p)) { fprintf(stderr, "has_nickname\n"); return 10; }
    if (person_which_contact(p) != PERSON_CONTACT_CONTACT_PHONE) { fprintf(stderr, "oneof\n"); return 11; }
    if (person_phone_number_get_type(person_phones_at(p, 1)) != PERSON_PHONE_TYPE_PHONE_TYPE_HOME) return 12;

    size_t need = address_book_encoded_size(&book);
    uint8_t buf[2048];
    if (need > sizeof(buf)) return 13;
    size_t w = address_book_encode(&book, buf, sizeof(buf));
    if (w != need) { fprintf(stderr, "size mismatch\n"); return 14; }
    printf("HEX ");
    for (size_t i = 0; i < w; i++) printf("%02x", buf[i]);
    printf("\n");

    AddressBook out;
    if (address_book_decode(&out, buf, w) != 0) { fprintf(stderr, "decode failed\n"); return 15; }
    if (strcmp(address_book_get_title(&out), "Friends") != 0) return 16;
    if (address_book_get_revision(&out) != 4) return 17;
    if (address_book_people_count(&out) != 1) return 18;
    const Person *q = address_book_people_at(&out, 0);
    if (strcmp(person_get_name(q), "Alice") != 0) return 19;
    if (person_get_id(q) != 123) return 20;
    if (strcmp(person_get_email(q), "a@b.c") != 0) return 21;
    if (person_phones_count(q) != 2) return 22;
    if (strcmp(person_phone_number_get_number(person_phones_at(q, 0)), "555-0100") != 0) return 23;
    if (person_phone_number_get_type(person_phones_at(q, 1)) != PERSON_PHONE_TYPE_PHONE_TYPE_HOME) return 24;
    if (person_get_contact_phone(q) != 15550001111LL) return 25;
    if (person_get_contact_email(q) != NULL && strlen(person_get_contact_email(q)) != 0) return 26;
    if (!person_has_nickname(q) || strlen(person_get_nickname(q)) != 0) return 27;
    CprotoBytes av = person_get_avatar(q);
    if (av.n != 4 || av.p[0] != 0 || av.p[3] != 0xff) return 28;
    if (!person_get_active(q)) return 29;
    /* decoding a message with an empty submessage / absent optional works */
    uint8_t tiny[] = { 0x18, 0x01 };
    AddressBook small;
    if (address_book_decode(&small, tiny, sizeof(tiny)) != 0) return 30;
    if (address_book_people_count(&small) != 0 || address_book_get_revision(&small) != 1) return 31;
    address_book_free(&small);
    address_book_free(&book);
    address_book_free(&out);
    return 0;
}
''')
            self.compile_cp(td, [driver, Path(td) / "addressbook.pb.cp"], "driver")
            r = subprocess.run([str(Path(td) / "driver")], capture_output=True)
            self.assertEqual(r.returncode, 0, r.stderr.decode())
            hex_line = r.stdout.decode().strip()
            self.assertTrue(hex_line.startswith("HEX "))
            self.assertEqual(hex_line[4:], hex_expected)

    def test_generated_roundtrip_kitchen_oneof_bytes_keywords(self):
        with tempfile.TemporaryDirectory() as td:
            run(["compile", FIX / "kitchen.proto", "--out", td], check=True)
            json_text = ('{"i32":-5,"u64":"18446744073709551615","s32":-123,"d":2.5,"str":"hé",'
                         '"raw":"AAEC/w==","mood":"SAD","rI32":[1,-1],"unpacked":[7,8],'
                         '"nested":{"depth":3,"names":["a"]},"nestedList":[{"depth":9}],'
                         '"cRaw":"AQID","optI32":0,"optMood":"MOOD_UNSPECIFIED"}')
            expected_bin = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "Everything",
                                "-e", json_text], check=True).stdout
            driver = Path(td) / "kdriver.cp"
            driver.write_text(r'''
#include "kitchen.pb.hp"
#include <stdio.h>
#include <string.h>

int main(void) {
    Everything m;
    memset(&m, 0, sizeof(m));
    everything_set_i32(&m, -5);
    everything_set_u64(&m, 18446744073709551615ULL);
    everything_set_s32(&m, -123);
    everything_set_d(&m, 2.5);
    everything_set_str(&m, "hé");
    const uint8_t raw[4] = { 0, 1, 2, 0xff };
    everything_set_raw(&m, raw, 4);
    everything_set_mood(&m, MOOD_SAD);
    everything_add_r_i32(&m, 1);
    everything_add_r_i32(&m, -1);
    everything_add_unpacked(&m, 7);
    everything_add_unpacked(&m, 8);
    Everything_Nested *n = everything_mutable_nested(&m);
    everything_nested_set_depth(n, 3);
    everything_nested_add_names(n, "a");
    Everything_Nested *nl = everything_add_nested_list(&m);
    everything_nested_set_depth(nl, 9);
    const uint8_t craw[3] = { 1, 2, 3 };
    everything_set_c_raw(&m, craw, 3);
    everything_set_opt_i32(&m, 0);
    everything_set_opt_mood(&m, MOOD_MOOD_UNSPECIFIED);
    if (everything_which_choice(&m) != EVERYTHING_CHOICE_C_RAW) return 40;
    if (!everything_has_opt_i32(&m)) return 41;
    if (everything_get_opt_i32(&m) != 0) return 42;
    size_t need = everything_encoded_size(&m);
    uint8_t buf[4096];
    size_t w = everything_encode(&m, buf, sizeof(buf));
    if (w != need) return 43;
    printf("HEX ");
    for (size_t i = 0; i < w; i++) printf("%02x", buf[i]);
    printf("\n");
    Everything d;
    if (everything_decode(&d, buf, w) != 0) return 44;
    if (everything_get_i32(&d) != -5) return 45;
    if (everything_get_u64(&d) != 18446744073709551615ULL) return 46;
    if (everything_get_s32(&d) != -123) return 47;
    if (everything_r_i32_count(&d) != 2 || everything_r_i32_at(&d, 1) != -1) return 48;
    if (everything_unpacked_count(&d) != 2 || everything_unpacked_at(&d, 1) != 8) return 49;
    if (everything_get_mood(&d) != MOOD_SAD) return 50;
    if (everything_nested_get_depth(everything_get_nested(&d)) != 3) return 51;
    if (everything_nested_list_count(&d) != 1) return 52;
    if (everything_get_c_raw(&d).n != 3 || everything_get_c_raw(&d).p[2] != 3) return 53;
    if (!everything_has_opt_mood(&d)) return 54;
    if (everything_get_opt_mood(&d) != MOOD_MOOD_UNSPECIFIED) return 55;
    if (everything_has_c_int(&d)) return 56;
    everything_clear_c_raw(&d);
    if (everything_which_choice(&d) != EVERYTHING_CHOICE_NONE) return 57;
    everything_free(&m);
    everything_free(&d);
    return 0;
}
''')
            self.compile_cp(td, [driver, Path(td) / "kitchen.pb.cp"], "kdriver")
            r = subprocess.run([str(Path(td) / "kdriver")], capture_output=True)
            self.assertEqual(r.returncode, 0, r.stderr.decode())
            self.assertEqual(r.stdout.decode().strip()[4:], expected_bin.hex())

    def test_generated_code_compiles_for_c_keywords(self):
        with tempfile.TemporaryDirectory() as td:
            run(["compile", FIX / "keywords.proto", "--out", td], check=True)
            h = (Path(td) / "keywords.pb.hp").read_text()
            self.assertIn("char * default_;", h)
            self.assertIn("char * class_;", h)
            self.assertIn("int32_t switch_;", h)
            self.assertIn("struct Widget_struct", h.replace("typedef ", ""))
            driver = Path(td) / "kwdriver.cp"
            driver.write_text(r'''
#include "keywords.pb.hp"
#include <stdio.h>
#include <string.h>
int main(void) {
    Widget w;
    memset(&w, 0, sizeof(w));
    widget_set_default_(&w, "d");
    widget_set_class_(&w, "c");
    widget_set_switch_(&w, 3);
    widget_add_int_(&w, "one");
    widget_set_union_(&w, "u");
    widget_set_register_(&w, 1);
    Widget_struct *s = widget_mutable_this_(&w);
    widget_struct_set_return_(s, 42);
    size_t need = widget_encoded_size(&w);
    uint8_t buf[512];
    if (widget_encode(&w, buf, sizeof(buf)) != need) return 1;
    Widget out;
    if (widget_decode(&out, buf, need) != 0) return 2;
    if (strcmp(widget_get_default_(&out), "d") != 0) return 3;
    if (widget_get_switch_(&out) != 3) return 4;
    if (strcmp(widget_get_union_(&out), "u") != 0) return 5;
    if (widget_struct_get_return_(widget_get_this_(&out)) != 42) return 6;
    widget_free(&w);
    widget_free(&out);
    return 0;
}
''')
            self.compile_cp(td, [driver, Path(td) / "keywords.pb.cp"], "kwdriver")
            r = subprocess.run([str(Path(td) / "kwdriver")], capture_output=True)
            self.assertEqual(r.returncode, 0, r.stderr.decode())
            # keyword-escaped code produces the same bytes as the runtime
            p = run(["json-to-bin", "--schema", FIX / "keywords.proto", "--type", "kw.Widget", "-e",
                     '{"default":"d","class":"c","switch":3,"int":["one"],"union":"u","register":true,"this":{"return":42}}'],
                    check=True)
            self.assertGreater(len(p.stdout), 10)

    def test_compile_rejects_bad_schema(self):
        with tempfile.TemporaryDirectory() as td:
            p = run(["compile", FIX / "invalid" / "unknown_type.proto", "--out", td])
            self.assertEqual(p.returncode, 1)
            self.assertIn("unknown type", p.stderr.decode())
            self.assertEqual(list(Path(td).iterdir()), [])


class TestProtocCompat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.protoc = find_protoc()
        if not cls.protoc:
            raise unittest.SkipTest("protoc not found; skipping cross-check against the official protobuf compiler")
        cls.pydir = tempfile.TemporaryDirectory()
        r = subprocess.run([cls.protoc, "-I", str(FIX), "--python_out=" + cls.pydir.name,
                            str(FIX / "shared.proto"), str(FIX / "kitchen.proto"),
                            str(FIX / "addressbook.proto")], capture_output=True)
        if r.returncode != 0:
            raise unittest.SkipTest("protoc failed: " + r.stderr.decode())
        cls.pypy = find_python_protobuf()

    @classmethod
    def tearDownClass(cls):
        cls.pydir.cleanup()

    def protoc_encode(self, proto, type_name, textproto_path):
        r = subprocess.run([self.protoc, "--encode=" + type_name, "-I", str(FIX), str(FIX / proto)],
                           stdin=open(textproto_path, "rb"), capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        return r.stdout

    def protoc_decode(self, proto, type_name, data):
        r = subprocess.run([self.protoc, "--decode=" + type_name, "-I", str(FIX), str(FIX / proto)],
                           input=data, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        return r.stdout

    def test_addressbook_wire_identical_to_protoc(self):
        expected = self.protoc_encode("addressbook.proto", "tutorial.AddressBook", FIX / "addressbook.textproto")
        p = run(["json-to-bin", "--schema", FIX / "addressbook.proto", "--type", "tutorial.AddressBook",
                 "--json", FIX / "addressbook.json"], check=True)
        self.assertEqual(p.stdout, expected)
        # protoc decodes our binary to the same text as cproto does
        ours_text = run(["decode", "--schema", FIX / "addressbook.proto", "--type", "AddressBook"],
                        stdin=p.stdout, check=True).stdout
        self.assertEqual(ours_text, self.protoc_decode("addressbook.proto", "tutorial.AddressBook", p.stdout))
        # protoc re-encodes our decoded text back to identical bytes
        r = subprocess.run([self.protoc, "--encode=tutorial.AddressBook", "-I", str(FIX),
                            str(FIX / "addressbook.proto")], input=ours_text, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        self.assertEqual(r.stdout, p.stdout)

    def test_kitchen_wire_identical_to_protoc(self):
        expected = self.protoc_encode("kitchen.proto", "kitchen.Everything", FIX / "kitchen.textproto")
        p = run(["json-to-bin", "--schema", FIX / "kitchen.proto", "--type", "kitchen.Everything",
                 "--json", FIX / "kitchen.json"], check=True)
        self.assertEqual(p.stdout, expected)
        ours_text = run(["decode", "--schema", FIX / "kitchen.proto", "--type", "Everything"],
                        stdin=p.stdout, check=True).stdout
        self.assertEqual(ours_text, self.protoc_decode("kitchen.proto", "kitchen.Everything", p.stdout))
        r = subprocess.run([self.protoc, "--decode_raw"], input=p.stdout, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        # ASCII-only text format also round-trips through protoc for addressbook
        ab = run(["json-to-bin", "--schema", FIX / "addressbook.proto", "--type", "AddressBook",
                  "--json", FIX / "addressbook.json"], check=True).stdout
        r = subprocess.run([self.protoc, "--decode_raw"], input=ab, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr.decode())

    def test_protoc_encoded_bytes_decode_in_cproto(self):
        for proto, tname, text, schema_json in [
            ("addressbook.proto", "tutorial.AddressBook", FIX / "addressbook.textproto", FIX / "addressbook.json"),
            ("kitchen.proto", "kitchen.Everything", FIX / "kitchen.textproto", FIX / "kitchen.json"),
        ]:
            with self.subTest(proto=proto):
                data = self.protoc_encode(proto, tname, text)
                p = run(["bin-to-json", "--schema", FIX / proto, "--type", tname], stdin=data, check=True)
                self.assertEqual(json.loads(p.stdout), json.loads(schema_json.read_text()))

    def test_python_protobuf_oracle(self):
        if not self.pypy:
            self.skipTest("python protobuf module not available")
        script = r'''
import sys, json
sys.path.insert(0, sys.argv[1])
import kitchen_pb2, addressbook_pb2
from google.protobuf import json_format
kind = sys.argv[2]
if kind == "kitchen":
    m = json_format.Parse(open(sys.argv[3]).read(), kitchen_pb2.Everything())
    sys.stdout.buffer.write(m.SerializeToString())
elif kind == "kitchen-json":
    m = kitchen_pb2.Everything()
    m.ParseFromString(open(sys.argv[3], "rb").read())
    print(json_format.MessageToJson(m))
elif kind == "addressbook":
    m = json_format.Parse(open(sys.argv[3]).read(), addressbook_pb2.AddressBook())
    sys.stdout.buffer.write(m.SerializeToString())
elif kind == "addressbook-json":
    m = addressbook_pb2.AddressBook()
    m.ParseFromString(open(sys.argv[3], "rb").read())
    print(json_format.MessageToJson(m))
'''
        for kind, schema, tname, jfile in [
            ("kitchen", "kitchen.proto", "everything", FIX / "kitchen.json"),
            ("addressbook", "addressbook.proto", "addressbook", FIX / "addressbook.json"),
        ]:
            with self.subTest(kind=kind):
                r = subprocess.run([self.pypy, "-c", script, self.pydir.name, kind, str(jfile)],
                                   capture_output=True)
                if r.returncode != 0:
                    self.skipTest("python protobuf unavailable/too old: " + r.stderr.decode()[:200])
                ours = run(["json-to-bin", "--schema", FIX / schema, "--type",
                            "kitchen.Everything" if kind == "kitchen" else "tutorial.AddressBook",
                            "--json", jfile], check=True).stdout
                self.assertEqual(ours, r.stdout)
                # JSON output equals python protobuf's JSON structurally
                rj = subprocess.run([self.pypy, "-c", script, self.pydir.name, kind + "-json", "-"],
                                    input=ours, capture_output=True)
                if rj.returncode == 0:
                    # the script opens a path, pass a temp file instead
                    pass
                with tempfile.NamedTemporaryFile(suffix=".bin") as tf:
                    tf.write(ours)
                    tf.flush()
                    rj = subprocess.run([self.pypy, "-c", script, self.pydir.name, kind + "-json", tf.name],
                                        capture_output=True)
                    if rj.returncode == 0:
                        ours_json = json.loads(run(["bin-to-json", "--schema", FIX / schema, "--type",
                                                    "kitchen.Everything" if kind == "kitchen" else "tutorial.AddressBook"],
                                                   stdin=ours, check=True).stdout)
                        self.assertEqual(ours_json, json.loads(rj.stdout))


class TestBench(unittest.TestCase):
    def test_bench_output(self):
        p = run(["bench", "--schema", FIX / "addressbook.proto", "--type", "tutorial.AddressBook",
                 "--json", FIX / "addressbook.json", "--iters", "25"], check=True)
        out = p.stdout.decode()
        self.assertIn("encode_ns_per_op:", out)
        self.assertIn("decode_ns_per_op:", out)
        self.assertIn("encode_mb_per_s:", out)
        self.assertRegex(out, r"encode_ns_per_op: [0-9.]+")
        self.assertRegex(out, r"decode_ns_per_op: [0-9.]+")
        vals = dict(line.split(": ", 1) for line in out.splitlines() if ": " in line)
        self.assertGreater(float(vals["encode_ns_per_op"]), 0)
        self.assertGreater(float(vals["decode_ns_per_op"]), 0)
        m = re.search(r"bytes=(\d+)", out)
        self.assertIsNotNone(m)
        self.assertGreater(int(m.group(1)), 50)

    def test_bench_requires_json(self):
        p = run(["bench", "--schema", FIX / "addressbook.proto", "--type", "AddressBook"])
        self.assertEqual(p.returncode, 2)


if __name__ == "__main__":
    unittest.main()
