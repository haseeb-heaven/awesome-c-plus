#!/usr/bin/env python3
"""End-to-end tests for uq — the multi-format parser/converter in C+.

Run: python3 -m unittest tests/uq/test_uq.py -v
"""
import json
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "cli-devtools", "uq")
BIN = os.path.join(PROJ, "bin", "uq")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


SAMPLE_JSON = {
    "title": "roundtrip",
    "count": 42,
    "ratio": 0.25,
    "ok": True,
    "off": False,
    "tags": ["a", "b", "c"],
    "server": {"host": "localhost", "port": 8080, "tls": False},
    "users": [
        {"name": "ada", "age": 36},
        {"name": "linus", "age": 54},
    ],
}

SAMPLE_TOML = """# app config
title = "uq demo"

[server]
host = "127.0.0.1"
port = 8080
enabled = true
ratio = 0.75
ports = [80, 443, 8443]

[server.tls]
cert = "a.pem"
key = "a.key"

[[users]]
name = "ada"
age = 36

[[users]]
name = "linus"
age = 54

[database]
dsn = 'postgres://localhost/db'
opts = { retries = 3, timeout = 1.5 }
"""

SAMPLE_YAML = """# comment
---
name: demo
items:
  - first
  - second
  - key: value
    other: 42
nested:
  a: 1
  b:
    - x
    - y
flow: [1, 2, 3]
inline: {alpha: true, beta: null}
quoted: "hello: world"
single: 'it''s ok'
empty:
"""

SAMPLE_XML = """<?xml version="1.0"?>
<!-- comment -->
<catalog count="2">
  <book id="b1" lang="en">
    <title>Dune</title>
    <price>9.99</price>
    <tags><tag>sf</tag><tag>classic</tag></tags>
  </book>
  <book id="b2">
    <title>Neuromancer &amp; more</title>
    <price>8.50</price>
  </book>
  <empty/>
  <desc><![CDATA[raw <text> & stuff]]></desc>
</catalog>
"""


class UqTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.tmp = tempfile.mkdtemp(prefix="uq-test-")

    def path(self, name, content=None):
        p = os.path.join(self.tmp, name)
        if content is not None:
            with open(p, "w", encoding="utf-8") as f:
                f.write(content)
        return p

    def run_uq(self, *args, stdin=None, check=True):
        p = subprocess.run([BIN, *args], input=stdin, capture_output=True, text=True, timeout=60)
        if check and p.returncode != 0:
            self.fail(f"uq {' '.join(args)} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}")
        return p

    def convert(self, from_fmt, to_fmt, content, extra=()):
        return self.run_uq("convert", "--from", from_fmt, "--to", to_fmt, *(list(extra) + ["-"]),
                           stdin=content).stdout

    # ------------------------------------------------------------------
    def test_version_and_help(self):
        self.assertIn("uq 0.1.0", self.run_uq("--version").stdout)
        help_text = self.run_uq("--help").stdout
        self.assertIn("convert", help_text)
        self.assertIn("get", help_text)
        self.assertIn("Formats: json, yaml, toml, xml", help_text)

    def test_json_to_yaml(self):
        out = self.convert("json", "yaml", json.dumps(SAMPLE_JSON))
        self.assertIn("title: roundtrip", out)
        self.assertIn("count: 42", out)
        self.assertIn("ok: true", out)
        self.assertIn("tags:\n  - a\n  - b\n  - c", out)
        self.assertIn("server:\n  host: localhost\n  port: 8080\n  tls: false", out)
        self.assertIn("users:\n  - name: ada\n    age: 36\n  - name: linus\n    age: 54", out)

    def test_json_to_toml(self):
        out = self.convert("json", "toml", json.dumps(SAMPLE_JSON))
        self.assertIn('title = "roundtrip"', out)
        self.assertIn("count = 42", out)
        self.assertIn("ok = true", out)
        self.assertIn('tags = ["a", "b", "c"]', out)
        self.assertIn("[server]\nhost = \"localhost\"\nport = 8080\ntls = false", out)
        self.assertEqual(out.count("[[users]]"), 2)
        self.assertIn('name = "ada"', out)
        self.assertIn("age = 54", out)

    def test_json_to_xml(self):
        out = self.convert("json", "xml", json.dumps(SAMPLE_JSON))
        self.assertTrue(out.startswith('<?xml version="1.0" encoding="UTF-8"?>'))
        self.assertIn("<root>", out)
        self.assertIn("<title>roundtrip</title>", out)
        self.assertIn("<count>42</count>", out)
        self.assertIn("<tags>a</tags>", out)
        self.assertIn("<tags>b</tags>", out)
        self.assertIn("<server>", out)
        self.assertIn("<users>", out)
        self.assertIn("<name>linus</name>", out)

    def test_toml_to_json(self):
        data = json.loads(self.convert("toml", "json", SAMPLE_TOML))
        self.assertEqual(data["title"], "uq demo")
        self.assertEqual(data["server"]["host"], "127.0.0.1")
        self.assertEqual(data["server"]["port"], 8080)
        self.assertIs(data["server"]["enabled"], True)
        self.assertEqual(data["server"]["ratio"], 0.75)
        self.assertEqual(data["server"]["ports"], [80, 443, 8443])
        self.assertEqual(data["server"]["tls"], {"cert": "a.pem", "key": "a.key"})
        self.assertEqual(data["users"], [{"name": "ada", "age": 36}, {"name": "linus", "age": 54}])
        self.assertEqual(data["database"]["dsn"], "postgres://localhost/db")
        self.assertEqual(data["database"]["opts"], {"retries": 3, "timeout": 1.5})

    def test_yaml_to_json(self):
        data = json.loads(self.convert("yaml", "json", SAMPLE_YAML))
        self.assertEqual(data["name"], "demo")
        self.assertEqual(data["items"], ["first", "second", {"key": "value", "other": 42}])
        self.assertEqual(data["nested"], {"a": 1, "b": ["x", "y"]})
        self.assertEqual(data["flow"], [1, 2, 3])
        self.assertEqual(data["inline"], {"alpha": True, "beta": None})
        self.assertEqual(data["quoted"], "hello: world")
        self.assertEqual(data["single"], "it's ok")
        self.assertIsNone(data["empty"])

    def test_xml_to_json(self):
        data = json.loads(self.convert("xml", "json", SAMPLE_XML))
        self.assertEqual(data["@count"], "2")
        self.assertEqual(len(data["book"]), 2)
        self.assertEqual(data["book"][0]["@id"], "b1")
        self.assertEqual(data["book"][0]["@lang"], "en")
        self.assertEqual(data["book"][0]["title"], "Dune")
        self.assertEqual(data["book"][0]["tags"]["tag"], ["sf", "classic"])
        self.assertEqual(data["book"][1]["title"], "Neuromancer & more")
        self.assertIsNone(data["empty"])
        self.assertEqual(data["desc"], "raw <text> & stuff")

    def test_roundtrip_json_yaml_json(self):
        src = json.dumps(SAMPLE_JSON)
        yaml_text = self.convert("json", "yaml", src)
        back = self.convert("yaml", "json", yaml_text)
        self.assertEqual(json.loads(back), SAMPLE_JSON)

    def test_roundtrip_json_toml_json(self):
        src = json.dumps(SAMPLE_JSON)
        toml_text = self.convert("json", "toml", src)
        back = self.convert("toml", "json", toml_text)
        self.assertEqual(json.loads(back), SAMPLE_JSON)

    def test_roundtrip_json_xml_json_is_lossy_but_structural(self):
        src = json.dumps(SAMPLE_JSON)
        xml_text = self.convert("json", "xml", src)
        back = json.loads(self.convert("xml", "json", xml_text))
        # scalars become strings in XML, but structure and repeated elements survive
        self.assertEqual(back["title"], "roundtrip")
        self.assertEqual(back["count"], "42")
        self.assertEqual(back["ok"], "true")
        self.assertEqual(back["tags"], ["a", "b", "c"])
        self.assertEqual(back["server"], {"host": "localhost", "port": "8080", "tls": "false"})
        self.assertEqual([u["name"] for u in back["users"]], ["ada", "linus"])

    def test_xml_to_xml_is_stable(self):
        once = self.convert("xml", "xml", SAMPLE_XML)
        twice = self.convert("xml", "xml", once)
        self.assertEqual(once, twice)
        self.assertIn("<catalog count=\"2\">", once)
        self.assertIn("<empty/>", once)
        self.assertIn("<title>Neuromancer &amp; more</title>", once)

    def test_yaml_to_yaml_quotes_tricky_strings(self):
        src = 'a: "hello: world"\nb: "true"\nc: "123"\nd: "plain word"\n'
        out = self.convert("yaml", "yaml", src)
        self.assertIn('a: "hello: world"', out)
        self.assertIn('b: "true"', out)
        self.assertIn('c: "123"', out)
        self.assertIn("d: plain word", out)
        back = json.loads(self.convert("yaml", "json", out))
        self.assertEqual(back, {"a": "hello: world", "b": "true", "c": "123", "d": "plain word"})

    def test_get_queries(self):
        f = self.path("sample.json", json.dumps(SAMPLE_JSON))
        self.assertEqual(json.loads(self.run_uq("get", "users[1].name", f).stdout), "linus")
        self.assertEqual(self.run_uq("get", "users[1].name", f, "--raw").stdout.strip(), "linus")
        self.assertEqual(json.loads(self.run_uq("get", "server.port", f).stdout), 8080)
        self.assertEqual(json.loads(self.run_uq("get", "tags[2]", f).stdout), "c")
        self.assertEqual(json.loads(self.run_uq("get", "users[0]", f).stdout), {"name": "ada", "age": 36})
        self.assertEqual(self.run_uq("get", "tags[0]", f, "--raw").stdout.strip(), "a")
        out = self.run_uq("get", "server", f, "--compact").stdout
        self.assertEqual(json.loads(out), SAMPLE_JSON["server"])
        self.assertNotIn("\n  ", out)

    def test_get_errors(self):
        f = self.path("sample.json", json.dumps(SAMPLE_JSON))
        p = self.run_uq("get", "nope", f, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("key 'nope' not found", p.stderr)
        p = self.run_uq("get", "users[9]", f, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("out of range", p.stderr)
        p = self.run_uq("get", "title[0]", f, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot index non-array", p.stderr)
        p = self.run_uq("get", check=False)
        self.assertEqual(p.returncode, 2)

    def test_get_across_formats(self):
        y = self.path("conf.yaml", SAMPLE_YAML)
        self.assertEqual(self.run_uq("get", "items[2].other", y).stdout.strip(), "42")
        t = self.path("conf.toml", SAMPLE_TOML)
        self.assertEqual(self.run_uq("get", "users[1].name", t, "--raw").stdout.strip(), "linus")
        x = self.path("doc.xml", SAMPLE_XML)
        self.assertEqual(self.run_uq("get", "book[0].title", x, "--raw").stdout.strip(), "Dune")
        self.assertEqual(self.run_uq("get", "book[1].@id", x, "--raw").stdout.strip(), "b2")

    def test_format_inference_and_file_io(self):
        f = self.path("in.json", json.dumps(SAMPLE_JSON))
        out_y = self.path("out.yaml")
        self.run_uq("convert", "--to", "yaml", f)
        # conversion to stdout
        p = self.run_uq("convert", "--to", "yaml", f)
        self.assertIn("title: roundtrip", p.stdout)
        # stdin with --from
        p = self.run_uq("convert", "--from", "json", "--to", "toml", "-",
                        stdin=json.dumps({"a": 1}))
        self.assertIn("a = 1", p.stdout)
        # no --from with unknown extension -> exit 2
        g = self.path("data.txt", '{"a": 1}')
        p = self.run_uq("convert", "--to", "yaml", g, check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("cannot infer input format", p.stderr)

    def test_json_escapes_and_unicode(self):
        src = r'{"s": "tab\there \"quoted\" \\ slash \u00e9 \ud83d\ude00", "n": [1, -2, 3.5e2]}'
        data = json.loads(self.convert("json", "json", src))
        self.assertEqual(data["s"], 'tab\there "quoted" \\ slash \u00e9 \U0001f600')
        self.assertEqual(data["n"], [1, -2, 350.0])
        out = self.convert("json", "yaml", src)
        back = json.loads(self.convert("yaml", "json", out))
        self.assertEqual(back, data)

    def test_parse_errors(self):
        cases = [
            ("json", '{"a": }', "unexpected character"),
            ("json", '{"a": 1,}', "trailing comma"),
            ("json", '{"a": 1', "expected ',' or '}'"),
            ("json", '"unterminated', "unterminated string"),
            ("json", "[1, 2", "expected ',' or ']'"),
            ("json", '{"a": 1} extra', "trailing content"),
            ("json", "tru", "invalid literal"),
            ("yaml", "a: 1\n  b: 2\n", "unexpected indentation"),
            ("yaml", "- a\n  - b\n", "unexpected indentation"),
            ("toml", "a = \n", "unexpected character"),
            ("toml", "[table\n", "expected ']'"),
            ("toml", "a = 1\na = 2\n", "duplicate key"),
            ("xml", "<a><b></a>", "mismatched closing tag"),
            ("xml", "<a><b></b>", "unclosed element"),
            ("xml", "<a></a> trailing", "trailing content"),
        ]
        for fmt, text, needle in cases:
            with self.subTest(fmt=fmt, text=text):
                p = self.run_uq("convert", "--from", fmt, "--to", "json", "-", stdin=text, check=False)
                self.assertEqual(p.returncode, 1, f"{fmt} should fail: {text!r}")
                self.assertIn("parse error", p.stderr)
                self.assertIn(needle, p.stderr, f"unexpected error for {text!r}: {p.stderr}")

    def test_usage_errors(self):
        p = self.run_uq("convert", "--from", "json", "-", stdin="{}", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("requires --to", p.stderr)
        p = self.run_uq("convert", "--from", "json", "--to", "ini", "-", stdin="{}", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown format", p.stderr)
        p = self.run_uq("frobnicate", check=False)
        self.assertEqual(p.returncode, 2)
        p = self.run_uq(check=False)
        self.assertEqual(p.returncode, 2)
        p = self.run_uq("convert", "--to", "json", "/nonexistent/file.json", check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr)

    def test_toml_dotted_keys_and_multiline_array(self):
        src = """a.b.c = 1
a.b.d = "x"
nums = [
  1,
  2,
  3,
]
[[fruit]]
name = "apple"
[[fruit]]
name = "banana"
"""
        data = json.loads(self.convert("toml", "json", src))
        self.assertEqual(data["a"]["b"], {"c": 1, "d": "x"})
        self.assertEqual(data["nums"], [1, 2, 3])
        self.assertEqual(data["fruit"], [{"name": "apple"}, {"name": "banana"}])

    def test_compact_json(self):
        out = self.convert("json", "json", '{"a": [1, 2], "b": {"c": true}}', extra=("--compact",))
        self.assertEqual(out.strip(), '{"a":[1,2],"b":{"c":true}}')


if __name__ == "__main__":
    unittest.main()
