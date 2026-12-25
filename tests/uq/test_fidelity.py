#!/usr/bin/env python3
"""Fidelity tests for uq: jq-style CLI, expressions, exact -i edits, merge/load,
INI/CSV/JSONC support and the original's exit codes.

Run: python3 -m unittest tests/uq/test_fidelity.py -v
"""
import json
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "uq")
BIN = os.path.join(PROJ, "bin", "uq")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


APP_YAML = """# the shop
name: shop
port: 8080
tags: [web, eu]
db:
  host: localhost # only for tests
  port: 5432
users:
  - name: ana
    age: 31
    admin: true
  - name: ben
    age: 25
"""

PROD_YAML = """port: 80
db:
  host: db.example.com
tags: [prod]
"""


class FidelityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.tmp = tempfile.mkdtemp(prefix="uq-fid-")

    def path(self, name, content=None):
        p = os.path.join(self.tmp, name)
        if content is not None:
            with open(p, "w", encoding="utf-8") as f:
                f.write(content)
        return p

    def read(self, p):
        with open(p, encoding="utf-8") as f:
            return f.read()

    def run_uq(self, *args, stdin=None, check=True, cwd=None):
        p = subprocess.run([BIN, *args], input=stdin, capture_output=True, text=True, timeout=60, cwd=cwd)
        if check and p.returncode != 0:
            self.fail(f"uq {' '.join(args)} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}")
        return p

    # ------------------------------------------------------------------
    def test_read_paths_and_pipes(self):
        app = self.path("app.yaml", APP_YAML)
        self.assertEqual(self.run_uq(".db.host", app).stdout.strip(), "localhost")
        self.assertEqual(self.run_uq(".users[0].name", app).stdout.strip(), "ana")
        self.assertEqual(self.run_uq(".tags[-1]", app).stdout.strip(), "eu")
        self.assertEqual(self.run_uq(".users[].name", app).stdout.split(), ["ana", "ben"])
        self.assertIn("- name: ana", self.run_uq(".users[0:1]", app).stdout)
        self.assertEqual(self.run_uq(".db.*o*", app).stdout.split(), ["localhost", "5432"])
        self.assertEqual(self.run_uq(".name, .db.port", app).stdout.split(), ["shop", "5432"])
        self.assertEqual(self.run_uq(".cache", app).stdout.strip(), "null")

    def test_select_has_and_recurse(self):
        app = self.path("app2.yaml", APP_YAML)
        out = self.run_uq(".users[] | select(.age > 30) | .name", app).stdout.strip()
        self.assertEqual(out, "ana")
        out = self.run_uq(".. | select(has(\"port\")) | .port", app).stdout.split()
        self.assertEqual(out, ["8080", "5432"])
        out = self.run_uq('.users[] | select(.name == "b*") | .age', app).stdout.strip()
        self.assertEqual(out, "25")

    def test_assignment_and_update(self):
        app = self.path("app3.yaml", APP_YAML)
        out = self.run_uq(".version = \"2.0\"", app).stdout
        self.assertIn('version: "2.0"', out)
        out = self.run_uq(".db.host = \"db.example.com\" | .db", app).stdout
        self.assertIn("host: db.example.com", out)
        out = self.run_uq(".cache.size = 100 | .cache", app).stdout
        self.assertIn("size: 100", out)
        out = self.run_uq(".users[].age |= . + 1 | .users", app).stdout
        self.assertIn("age: 32", out)
        self.assertIn("age: 26", out)
        out = self.run_uq('.tags += "new" | .tags', app).stdout
        self.assertEqual(out.split(), ["-", "web", "-", "eu", "-", "new"])
        out = self.run_uq('(.users[] | select(.name == "ben") | .admin) = true | .users[1]', app).stdout
        self.assertIn("admin: true", out)
        out = self.run_uq("del(.users, .db.port)", app).stdout
        self.assertNotIn("users:", out)
        self.assertNotIn("port: 5432", out)
        self.assertIn("host: localhost", out)

    def test_make_new_objects_and_text(self):
        app = self.path("app4.yaml", APP_YAML)
        out = self.run_uq('{"app": .name, "admins": [.users[] | select(.admin) | .name]}', app).stdout
        self.assertIn("app: shop", out)
        self.assertIn("- ana", out)
        self.assertNotIn("# the shop", out.splitlines()[0])
        out = self.run_uq("-n", ".name = \"new\" | .ports = [80, 443]").stdout
        self.assertIn("name: new", out)
        self.assertIn("- 443", out)
        self.assertEqual(self.run_uq(".cache.size // 50", app).stdout.strip(), "50")
        out = self.run_uq('.users[] | if .admin then .name + " can edit" else .name + " can read" end', app).stdout
        self.assertIn("ana can edit", out)
        self.assertIn("ben can read", out)
        self.assertEqual(self.run_uq('"\\(.name) listens on \\(.port)"', app).stdout.strip(),
                         "shop listens on 8080")
        self.assertEqual(self.run_uq('.tags | join(", ")', app).stdout.strip(), "web, eu")
        self.assertEqual(self.run_uq('.db.host | sub("local", "my")', app).stdout.strip(), "myhost")
        self.assertEqual(self.run_uq('.name | test("^sh")', app).stdout.strip(), "true")
        self.assertEqual(self.run_uq('.db.host | line_comment', app).stdout.strip(), "only for tests")
        out = self.run_uq('.db | with_entries(.key |= "db_" + .)', app).stdout
        self.assertIn("db_host:", out)
        self.assertIn("db_port: 5432", out)

    def test_list_and_map_functions(self):
        app = self.path("app5.yaml", APP_YAML)
        out = self.run_uq(".users | map(.name)", app).stdout
        self.assertIn("- ana", out)
        out = self.run_uq(".users | sort_by(.age) | map(.name)", app).stdout
        self.assertEqual([l.strip()[2:] for l in out.splitlines()], ["ben", "ana"])
        self.assertEqual(self.run_uq(".users | length", app).stdout.strip(), "2")
        self.assertEqual(self.run_uq(".db | keys", app).stdout.split(), ["-", "host", "-", "port"])
        out = self.run_uq(".db | to_entries", app).stdout
        self.assertIn("key: host", out)
        out = self.run_uq("[1, 2, 2, 3] | unique", app).stdout
        self.assertEqual([l.strip()[2:] for l in out.splitlines()], ["1", "2", "3"])
        out = self.run_uq(".db | pick([\"host\"])", app).stdout
        self.assertIn("host: localhost", out)
        self.assertNotIn("port", out)
        out = self.run_uq(".users | map(.age) | max", app).stdout.strip()
        self.assertEqual(out, "31")

    def test_merge_and_load(self):
        app = self.path("app6.yaml", APP_YAML)
        self.path("prod.yaml", PROD_YAML)
        out = self.run_uq('. * load("prod.yaml") | del(.users)', app, cwd=self.tmp).stdout
        self.assertIn("port: 80", out)
        self.assertIn("host: db.example.com", out)
        self.assertIn("port: 5432", out)
        self.assertNotIn("users:", out)
        out = self.run_uq('. *+ load("prod.yaml") | .tags', app, cwd=self.tmp).stdout
        self.assertEqual([l.strip()[2:] for l in out.splitlines()], ["web", "eu", "prod"])

    def test_yaml_anchors_and_comments(self):
        p = self.path("anchors.yaml", """base: &base
  cpu: 1
  memory: 2
big:
  <<: *base
  memory: 16
""")
        self.assertEqual(self.run_uq(".big.cpu", p).stdout.strip(), "1")
        out = self.run_uq(".big.memory", p).stdout.strip()
        self.assertEqual(out, "16")
        out = self.run_uq("explode(.)", p).stdout
        self.assertNotIn("*base", out)
        self.assertIn("cpu: 1", out)

    def test_multidoc(self):
        p = self.path("all.yaml", """kind: Service
name: web
---
kind: Deployment
name: web
replicas: 2
""")
        self.assertEqual(self.run_uq('select(.kind == "Deployment") | .replicas', p).stdout.strip(), "2")
        out = self.run_uq("select(di == 0)", p).stdout
        self.assertIn("kind: Service", out)
        self.assertNotIn("replicas", out)
        out = self.run_uq(".name", p).stdout
        self.assertIn("---", out)

    def test_formats_flags(self):
        app = self.path("app7.yaml", APP_YAML)
        data = json.loads(self.run_uq("-o", "json", ".", app).stdout)
        self.assertEqual(data["db"]["port"], 5432)
        out = self.run_uq("-o", "json", "-c", ".db", app).stdout
        self.assertEqual(json.loads(out), {"host": "localhost", "port": 5432})
        self.assertEqual(out.count("\n"), 1)
        self.assertEqual(self.run_uq("-r", ".db.host", app).stdout.strip(), "localhost")
        self.assertEqual(self.run_uq("--to", "json", "--from", "yaml", "-r", ".name", app).stdout.strip(), "shop")
        # compact YAML lists sit at the same indent as their key
        y = self.path("cy.yaml", "tags:\n  - a\n  - b\n")
        out = self.run_uq("-c", ".", y).stdout
        self.assertIn("tags:\n- a\n- b", out)

    def test_jsonc_read_and_exact_edit(self):
        p = self.path("tsconfig.jsonc", """{
  "compilerOptions": {
    "target": "es2022", // node 18
    "lib": ["es2022"],
    /* checks */
    "strict": true,
  }
}
""")
        self.assertEqual(self.run_uq(".compilerOptions.target", p).stdout.strip(), '"es2022"')
        self.run_uq('-i', '.compilerOptions.target = "es2024" | .compilerOptions.lib += "dom"', p)
        got = self.read(p)
        self.assertEqual(got, """{
  "compilerOptions": {
    "target": "es2024", // node 18
    "lib": ["es2022", "dom"],
    /* checks */
    "strict": true,
  }
}
""")

    def test_yaml_exact_inplace(self):
        p = self.path("values.yaml", """replicas:   1

image:
    repository: shop
    tag: "1.0"    # set by ci

resources: {}
  # limits:
  #   cpu: 100m

args:
- serve
""")
        self.run_uq('-i', '.image.tag = "2.0" | .args += "--debug"', p)
        self.assertEqual(self.read(p), """replicas:   1

image:
    repository: shop
    tag: "2.0"    # set by ci

resources: {}
  # limits:
  #   cpu: 100m

args:
- serve
- --debug
""")

    def test_yaml_exact_inplace_add_key_and_comment(self):
        p = self.path("app8.yaml", APP_YAML)
        self.run_uq('-i', '.db.host = "db.example.com" | .tags += "new"', p)
        got = self.read(p)
        self.assertIn("host: db.example.com # only for tests", got)
        self.assertIn("tags: [web, eu, new]", got)
        self.assertTrue(got.startswith("# the shop\nname: shop\n"))
        q = self.path("app9.yaml", APP_YAML)
        self.run_uq('-i', '.version = "2.0"', q)
        got = self.read(q)
        self.assertTrue(got.startswith("# the shop\nname: shop\n"))
        self.assertIn('version: "2.0"\n', got)

    def test_toml_exact_inplace(self):
        p = self.path("pyproject.toml", """[project]
name = "shop"
dependencies = [
    "httpx>=0.27", # api
    "rich"
]

# checks
[tool.ruff]
line-length   = 100
""")
        self.run_uq('-i', '.project.version = "1.0" | .project.dependencies += "attrs"', p)
        self.assertEqual(self.read(p), """[project]
name = "shop"
dependencies = [
    "httpx>=0.27", # api
    "rich",
    "attrs"
]
version = "1.0"

# checks
[tool.ruff]
line-length   = 100
""")

    def test_ini_read_write_and_exact_edit(self):
        p = self.path("app.ini", """; settings of the shop
name = shop

; the main database
[db]
host    = localhost   ; only for tests
port    = 5432
; user = admin
""")
        data = json.loads(self.run_uq("-o", "json", ".", p).stdout)
        self.assertEqual(data["db"]["host"], "localhost")
        self.assertEqual(data["db"]["port"], "5432")
        self.run_uq('-i', '.db.port = 5433 | .db.password = "a;b" | .cache.size = 10', p)
        got = self.read(p)
        self.assertIn("; settings of the shop\nname = shop", got)
        self.assertIn("host    = localhost   ; only for tests", got)
        self.assertIn("port    = 5433", got)
        self.assertIn("; user = admin", got)
        self.assertIn("password = `a;b`", got)
        self.assertIn("[cache]\nsize = 10", got)

    def test_csv_and_tsv(self):
        p = self.path("people.csv", "name,age\nana,31\nben,25\n")
        out = self.run_uq("map(select(.age > 30))", p).stdout
        self.assertEqual(json.loads(self.run_uq("-o", "json", "map(select(.age > 30))", p).stdout),
                         [{"name": "ana", "age": 31}])
        self.assertIn("name,age\nana,31\n", out)
        t = self.path("people.tsv", "name\tage\nana\t31\n")
        self.assertEqual(json.loads(self.run_uq("-o", "json", ".", t).stdout), [{"name": "ana", "age": 31}])
        out = self.run_uq("-o", "csv", ".", p).stdout
        self.assertEqual(out, "name,age\nana,31\nben,25\n")

    def test_exit_codes(self):
        app = self.path("app10.yaml", APP_YAML)
        p = subprocess.run([BIN, ".a", self.path("bad.yaml", "a: [1, 2\n")], capture_output=True, text=True)
        self.assertEqual(p.returncode, 1)
        p = self.run_uq("frobnicate", check=False)
        self.assertEqual(p.returncode, 1)
        p = self.run_uq("-e", ".nope", app, check=False)
        self.assertEqual(p.returncode, 1)
        p = self.run_uq("-o", "hcl", ".", app, check=False)
        self.assertEqual(p.returncode, 3)
        self.assertIn("does not support", p.stderr)
        p = self.run_uq("--split-exp", "x", ".", app, check=False)
        self.assertEqual(p.returncode, 3)
        p = self.run_uq(".a", self.path("missing.yaml"), check=False)
        self.assertEqual(p.returncode, 1)
        p = self.run_uq("-o", "cbor", ".", app, check=False)
        self.assertEqual(p.returncode, 1)

    def test_legacy_commands_still_work(self):
        p = self.path("legacy.json", '{"a": {"b": [1, 2, 3]}}')
        self.assertEqual(json.loads(self.run_uq("get", "a.b[1]", p).stdout), 2)
        out = self.run_uq("convert", "--from", "json", "--to", "yaml", p).stdout
        self.assertIn("b:", out)


if __name__ == "__main__":
    unittest.main()
