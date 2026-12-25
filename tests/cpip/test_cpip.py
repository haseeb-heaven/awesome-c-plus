#!/usr/bin/env python3
"""End-to-end tests for cpip — an offline pip-like wheel installer in C+.

Run: python3 -m unittest tests/cpip/test_cpip.py -v
"""
import base64
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "cli-devtools", "cpip")
BIN = os.path.join(PROJ, "bin", "cpip")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def b64digest(data: bytes) -> str:
    return base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=").decode()


def make_wheel(wheelhouse, name, version, files, compression=zipfile.ZIP_DEFLATED,
               corrupt_hash_for=None, extra_record_lines=None, meta_name=None, meta_version=None):
    """Create a PEP 427 style wheel with METADATA, WHEEL and RECORD."""
    wheelhouse = str(wheelhouse)
    os.makedirs(wheelhouse, exist_ok=True)
    dist = f"{name.replace('-', '_')}-{version}.dist-info"
    meta = (
        "Metadata-Version: 2.1\n"
        f"Name: {meta_name or name}\n"
        f"Version: {meta_version or version}\n"
        "Summary: cpip test wheel\n"
        "Requires-Python: >=3.8\n"
        "\n"
        "Long description body.\n"
    ).encode()
    entries = {f"{dist}/METADATA": meta}
    entries[f"{dist}/WHEEL"] = (
        "Wheel-Version: 1.0\nGenerator: cpip-tests\nRoot-Is-Purelib: true\nTag: py3-none-any\n"
    ).encode()
    for path, data in files.items():
        entries[path] = data if isinstance(data, bytes) else data.encode()
    lines = []
    for path, data in entries.items():
        h = b64digest(data)
        if corrupt_hash_for and path == corrupt_hash_for:
            h = "A" * 43
        lines.append(f"{path},sha256={h},{len(data)}")
    if extra_record_lines:
        lines.extend(extra_record_lines)
    lines.append(f"{dist}/RECORD,,")
    entries[f"{dist}/RECORD"] = ("\n".join(lines) + "\n").encode()
    fn = os.path.join(wheelhouse, f"{name.replace('-', '_')}-{version}-py3-none-any.whl")
    with zipfile.ZipFile(fn, "w", compression) as z:
        for path, data in entries.items():
            z.writestr(path, data)
    return fn


class CpipTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cpip-test-")
        self.wh = os.path.join(self.tmp, "wheelhouse")
        self.env = os.path.join(self.tmp, "env")
        os.makedirs(self.wh)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_bin(self, *args, check=True):
        p = subprocess.run([BIN, *args], capture_output=True, text=True, timeout=60)
        if check and p.returncode != 0:
            self.fail(f"cpip {' '.join(args)} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}")
        return p

    def manifest(self):
        with open(os.path.join(self.env, "cpip-manifest.json")) as f:
            return json.load(f)

    # ------------------------------------------------------------------
    def test_version_and_help(self):
        p = self.run_bin("--version")
        self.assertIn("cpip 0.1.0", p.stdout)
        p = self.run_bin("--help")
        self.assertIn("install", p.stdout)
        self.assertIn("uninstall", p.stdout)
        p = self.run_bin("frobnicate", check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_install_by_name_picks_latest_and_verifies(self):
        make_wheel(self.wh, "demo-pkg", "1.0.0", {"demo_pkg/__init__.py": 'VERSION = "1.0.0"\n'})
        make_wheel(self.wh, "demo-pkg", "1.2.0", {
            "demo_pkg/__init__.py": 'VERSION = "1.2.0"\n',
            "demo_pkg/core.py": "def add(a, b):\n    return a + b\n" * 40,
        })
        p = self.run_bin("install", "demo-pkg", "--wheelhouse", self.wh, "--target", self.env)
        self.assertIn("Installed demo-pkg-1.2.0", p.stdout)
        with open(os.path.join(self.env, "demo_pkg", "__init__.py")) as f:
            self.assertEqual(f.read(), 'VERSION = "1.2.0"\n')
        self.assertTrue(os.path.exists(os.path.join(self.env, "demo_pkg", "core.py")))
        self.assertTrue(os.path.exists(os.path.join(self.env, "demo_pkg-1.2.0.dist-info", "METADATA")))
        m = self.manifest()
        self.assertEqual(m["schema"], 1)
        pkg = m["packages"]["demo_pkg"]
        self.assertEqual(pkg["name"], "demo-pkg")
        self.assertEqual(pkg["version"], "1.2.0")
        self.assertEqual(len(pkg["files"]), 5)
        # sha256 entries are real hex digests of the installed content
        with open(os.path.join(self.env, "demo_pkg", "core.py"), "rb") as f:
            data = f.read()
        self.assertEqual(pkg["sha256"]["demo_pkg/core.py"], hashlib.sha256(data).hexdigest())

    def test_install_by_wheel_path_stored_and_deflated(self):
        big = ("line %d of a fairly large generated module\n" % 1 * 1)
        payload = "".join("value_%04d = %d\n" % (i, i * i) for i in range(4000)).encode()
        w_stored = make_wheel(self.wh, "stored-mod", "0.1.0",
                              {"stored_mod/__init__.py": payload}, compression=zipfile.ZIP_STORED)
        w_deflated = make_wheel(self.wh, "deflated-mod", "0.2.0",
                                {"deflated_mod/__init__.py": payload}, compression=zipfile.ZIP_DEFLATED)
        self.run_bin("install", w_stored, "--target", self.env)
        self.run_bin("install", w_deflated, "--target", self.env)
        got = open(os.path.join(self.env, "stored_mod", "__init__.py"), "rb").read()
        self.assertEqual(got, payload)
        got = open(os.path.join(self.env, "deflated_mod", "__init__.py"), "rb").read()
        self.assertEqual(got, payload)
        m = self.manifest()
        self.assertEqual(set(m["packages"].keys()), {"stored_mod", "deflated_mod"})

    def test_install_deflated_binary_and_empty_file(self):
        blob = bytes((i * 37 + 11) % 256 for i in range(70000))
        make_wheel(self.wh, "bin-pkg", "3.1.4", {
            "bin_pkg/blob.bin": blob,
            "bin_pkg/empty.txt": b"",
            "bin_pkg/nested/deep/mod.py": b"x = 1\n",
        })
        self.run_bin("install", "bin-pkg", "--wheelhouse", self.wh, "--target", self.env)
        with open(os.path.join(self.env, "bin_pkg", "blob.bin"), "rb") as f:
            self.assertEqual(f.read(), blob)
        with open(os.path.join(self.env, "bin_pkg", "empty.txt"), "rb") as f:
            self.assertEqual(f.read(), b"")
        self.assertTrue(os.path.exists(os.path.join(self.env, "bin_pkg", "nested", "deep", "mod.py")))

    def test_hash_mismatch_fails_and_writes_nothing(self):
        make_wheel(self.wh, "broken-pkg", "0.1.0", {"broken/__init__.py": "x = 1\n"},
                   corrupt_hash_for="broken/__init__.py")
        p = self.run_bin("install", "broken-pkg", "--wheelhouse", self.wh, "--target", self.env,
                         check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("hash mismatch", p.stderr)
        self.assertIn("broken/__init__.py", p.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.env, "broken", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "cpip-manifest.json")))

    def test_missing_and_invalid_inputs(self):
        p = self.run_bin("install", "nope", "--wheelhouse", self.wh, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("no wheel found", p.stderr)
        bad = os.path.join(self.tmp, "not-a-wheel.whl")
        with open(bad, "wb") as f:
            f.write(b"this is definitely not a zip archive at all")
        p = self.run_bin("install", bad, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("not a zip", p.stderr)
        p = self.run_bin("install", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        p = self.run_bin("uninstall", "ghost", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("not installed", p.stderr)

    def test_zip_without_metadata_is_rejected(self):
        fn = os.path.join(self.wh, "junk-1.0.0-py3-none-any.whl")
        with zipfile.ZipFile(fn, "w") as z:
            z.writestr("junk/__init__.py", "x = 1\n")
        p = self.run_bin("install", fn, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("missing METADATA or RECORD", p.stderr)

    def test_path_traversal_is_rejected(self):
        fn = os.path.join(self.wh, "evil-1.0.0-py3-none-any.whl")
        dist = "evil-1.0.0.dist-info"
        meta = b"Metadata-Version: 2.1\nName: evil\nVersion: 1.0.0\n"
        record = (f"../escaped.txt,sha256={b64digest(b'bad')},3\n{dist}/METADATA,,\n").encode()
        with zipfile.ZipFile(fn, "w") as z:
            z.writestr(f"{dist}/METADATA", meta)
            z.writestr(f"{dist}/RECORD", record)
            z.writestr(f"{dist}/WHEEL", b"Wheel-Version: 1.0\n")
            z.writestr("../escaped.txt", b"bad")
        p = self.run_bin("install", fn, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("unsafe path", p.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "escaped.txt")))

    def test_list_human_and_json(self):
        p = self.run_bin("list", "--target", self.env)
        self.assertIn("No packages installed", p.stdout)
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta-tools", "2.0.1", {"beta_tools/__init__.py": "b = 2\n"})
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env)
        self.run_bin("install", "beta-tools", "--wheelhouse", self.wh, "--target", self.env)
        p = self.run_bin("list", "--target", self.env)
        self.assertIn("alpha", p.stdout)
        self.assertIn("1.0.0", p.stdout)
        self.assertIn("beta-tools", p.stdout)
        self.assertIn("2.0.1", p.stdout)
        p = self.run_bin("list", "--target", self.env, "--json")
        data = json.loads(p.stdout)
        self.assertEqual(data["alpha"]["version"], "1.0.0")
        self.assertEqual(data["beta_tools"]["version"], "2.0.1")

    def test_uninstall_removes_files_and_prunes_dirs(self):
        make_wheel(self.wh, "alpha", "1.0.0", {
            "alpha/__init__.py": "a = 1\n",
            "alpha/sub/util.py": "u = 2\n",
        })
        make_wheel(self.wh, "beta", "2.0.0", {"beta/__init__.py": "b = 2\n"})
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env)
        self.run_bin("install", "beta", "--wheelhouse", self.wh, "--target", self.env)
        p = self.run_bin("uninstall", "alpha", "--target", self.env)
        self.assertIn("Uninstalled alpha-1.0.0 (5 files removed)", p.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha", "sub")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha-1.0.0.dist-info")))
        self.assertTrue(os.path.exists(os.path.join(self.env, "beta", "__init__.py")))
        m = self.manifest()
        self.assertEqual(list(m["packages"].keys()), ["beta"])
        # uninstalling again reports not installed
        p = self.run_bin("uninstall", "alpha", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_verify_detects_tampering_and_reinstall_repairs(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env)
        p = self.run_bin("verify", "--target", self.env)
        self.assertIn("Verified 4 files", p.stdout)
        with open(os.path.join(self.env, "alpha", "__init__.py"), "w") as f:
            f.write("a = 666\n")
        p = self.run_bin("verify", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("hash mismatch", p.stderr)
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env)
        p = self.run_bin("verify", "--target", self.env)
        self.assertIn("Verified", p.stdout)

    def test_env_var_defaults(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        env = dict(os.environ, CPIP_WHEELHOUSE=self.wh, CPIP_TARGET=self.env)
        p = subprocess.run([BIN, "install", "alpha", "--quiet"], capture_output=True, text=True, env=env)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "")
        self.assertTrue(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))

    def test_install_with_quoted_record_path(self):
        # A wheel whose RECORD quotes a path containing a comma.
        fn = os.path.join(self.wh, "quoted-1.0.0-py3-none-any.whl")
        dist = "quoted-1.0.0.dist-info"
        payload = b"q = 1\n"
        meta = b"Metadata-Version: 2.1\nName: quoted\nVersion: 1.0.0\n"
        rec = (f'"quoted/we,ird.py",sha256={b64digest(payload)},{len(payload)}\n'
               f"{dist}/METADATA,,\n{dist}/RECORD,,\n").encode()
        with zipfile.ZipFile(fn, "w") as z:
            z.writestr(f"{dist}/METADATA", meta)
            z.writestr(f"{dist}/RECORD", rec)
            z.writestr(f"{dist}/WHEEL", b"Wheel-Version: 1.0\n")
            z.writestr("quoted/we,ird.py", payload)
        self.run_bin("install", fn, "--target", self.env)
        self.assertTrue(os.path.exists(os.path.join(self.env, "quoted", "we,ird.py")))


if __name__ == "__main__":
    unittest.main()
