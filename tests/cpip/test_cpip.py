#!/usr/bin/env python3
"""End-to-end tests for cpip — an offline, pip-compatible wheel installer in C+.

Run: python3 -m unittest tests/cpip/test_cpip.py -v
"""
import base64
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import time
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "cpip")
BIN = os.path.join(PROJ, "bin", "cpip")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def b64digest(data: bytes) -> str:
    return base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=").decode()


def make_wheel(wheelhouse, name, version, files, compression=zipfile.ZIP_DEFLATED,
               corrupt_hash_for=None, extra_record_lines=None, meta_name=None, meta_version=None,
               requires=None, summary="cpip test wheel"):
    """Create a PEP 427 style wheel with METADATA, WHEEL and RECORD."""
    wheelhouse = str(wheelhouse)
    os.makedirs(wheelhouse, exist_ok=True)
    dist = f"{name.replace('-', '_')}-{version}.dist-info"
    meta = (
        "Metadata-Version: 2.1\n"
        f"Name: {meta_name or name}\n"
        f"Version: {meta_version or version}\n"
        f"Summary: {summary}\n"
        "Home-page: https://example.com/cpip\n"
        "Author: cpip tester\n"
        "Author-email: tester@example.com\n"
        "License: MIT\n"
        "Requires-Python: >=3.8\n"
    )
    for req in (requires or []):
        meta += f"Requires-Dist: {req}\n"
    meta += "\nLong description body.\n"
    entries = {f"{dist}/METADATA": meta.encode()}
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
        self.cache = os.path.join(self.tmp, "cache")
        os.makedirs(self.wh)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_bin(self, *args, check=True, env=None, cwd=None):
        p = subprocess.run([BIN, *args], capture_output=True, text=True, timeout=60,
                           env=env, cwd=cwd)
        if check and p.returncode != 0:
            self.fail(f"cpip {' '.join(args)} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}")
        return p

    def manifest(self, target=None):
        with open(os.path.join(target or self.env, "cpip-manifest.json")) as f:
            return json.load(f)

    def install(self, *args):
        return self.run_bin("install", *args, "--target", self.env)

    # ------------------------------------------------------------------
    # version / help
    # ------------------------------------------------------------------
    def test_version_and_help(self):
        p = self.run_bin("--version")
        self.assertIn("cpip 0.2.0", p.stdout)
        p = self.run_bin("-V")
        self.assertIn("cpip 0.2.0", p.stdout)
        p = self.run_bin("--help")
        for cmd in ("install", "download", "wheel", "uninstall", "freeze", "list",
                    "show", "check", "hash", "cache"):
            self.assertIn(cmd, p.stdout)
        p = self.run_bin("frobnicate", check=False)
        self.assertNotEqual(p.returncode, 0)
        p = self.run_bin("install", "--help")
        self.assertIn("--wheelhouse", p.stdout)

    # ------------------------------------------------------------------
    # install
    # ------------------------------------------------------------------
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
        di = os.path.join(self.env, "demo_pkg-1.2.0.dist-info")
        self.assertTrue(os.path.exists(os.path.join(di, "METADATA")))
        self.assertTrue(os.path.exists(os.path.join(di, "INSTALLER")))
        with open(os.path.join(di, "INSTALLER")) as f:
            self.assertEqual(f.read(), "cpip\n")
        self.assertTrue(os.path.exists(os.path.join(di, "RECORD")))
        # manifest tracks files and real hex hashes
        m = self.manifest()
        self.assertEqual(m["schema"], 1)
        pkg = m["packages"]["demo_pkg"]
        self.assertEqual(pkg["name"], "demo-pkg")
        self.assertEqual(pkg["version"], "1.2.0")
        self.assertEqual(len(pkg["files"]), 6)
        with open(os.path.join(self.env, "demo_pkg", "core.py"), "rb") as f:
            data = f.read()
        self.assertEqual(pkg["sha256"]["demo_pkg/core.py"], hashlib.sha256(data).hexdigest())
        # RECORD has hashed rows for every installed file and an unhashed RECORD row
        with open(os.path.join(di, "RECORD")) as f:
            rows = [r for r in f.read().splitlines() if r]
        self.assertTrue(any(r.startswith("demo_pkg/core.py,sha256=") for r in rows))
        self.assertTrue(rows[-1].endswith("RECORD,,"))
        self.assertEqual(sum(1 for r in rows if r.endswith("RECORD,,")), 1)

    def test_install_by_wheel_path_stored_and_deflated(self):
        payload = "".join("value_%04d = %d\n" % (i, i * i) for i in range(4000)).encode()
        w_stored = make_wheel(self.wh, "stored-mod", "0.1.0",
                              {"stored_mod/__init__.py": payload}, compression=zipfile.ZIP_STORED)
        w_deflated = make_wheel(self.wh, "deflated-mod", "0.2.0",
                                {"deflated_mod/__init__.py": payload}, compression=zipfile.ZIP_DEFLATED)
        self.run_bin("install", w_stored, "--target", self.env)
        self.run_bin("install", w_deflated, "--target", self.env)
        with open(os.path.join(self.env, "stored_mod", "__init__.py"), "rb") as f:
            self.assertEqual(f.read(), payload)
        with open(os.path.join(self.env, "deflated_mod", "__init__.py"), "rb") as f:
            self.assertEqual(f.read(), payload)
        m = self.manifest()
        self.assertEqual(set(m["packages"].keys()), {"stored_mod", "deflated_mod"})

    def test_install_deflated_binary_and_empty_file(self):
        blob = bytes((i * 37 + 11) % 256 for i in range(70000))
        make_wheel(self.wh, "bin-pkg", "3.1.4", {
            "bin_pkg/blob.bin": blob,
            "bin_pkg/empty.txt": b"",
            "bin_pkg/nested/deep/mod.py": b"x = 1\n",
        })
        self.install("bin-pkg", "--wheelhouse", self.wh)
        with open(os.path.join(self.env, "bin_pkg", "blob.bin"), "rb") as f:
            self.assertEqual(f.read(), blob)
        with open(os.path.join(self.env, "bin_pkg", "empty.txt"), "rb") as f:
            self.assertEqual(f.read(), b"")
        self.assertTrue(os.path.exists(os.path.join(self.env, "bin_pkg", "nested", "deep", "mod.py")))

    def test_find_links_and_requirements_file(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta-tools", "2.0.1", {"beta_tools/__init__.py": "b = 2\n"})
        req = os.path.join(self.tmp, "requirements.txt")
        with open(req, "w") as f:
            f.write("# pinned requirements\n\nalpha>=1.0\nbeta-tools\n")
        p = self.run_bin("install", "-r", req, "-f", self.wh, "--target", self.env)
        self.assertIn("Installed alpha-1.0.0", p.stdout)
        self.assertIn("Installed beta-tools-2.0.1", p.stdout)
        self.assertTrue(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))
        self.assertTrue(os.path.exists(os.path.join(self.env, "beta_tools", "__init__.py")))

    def test_install_dependencies_and_no_deps(self):
        make_wheel(self.wh, "app", "1.0.0", {"app/__init__.py": "app = True\n"},
                   requires=["lib>=1.0,<2", "extradep; extra == 'test'"])
        make_wheel(self.wh, "lib", "1.5.0", {"lib/__init__.py": "lib = True\n"})
        make_wheel(self.wh, "lib", "2.0.0", {"lib/__init__.py": "lib = 2\n"})
        make_wheel(self.wh, "extradep", "9.0.0", {"extradep/__init__.py": "x = 1\n"})
        self.install("app", "--wheelhouse", self.wh)
        self.assertTrue(os.path.exists(os.path.join(self.env, "app", "__init__.py")))
        # picks the highest version satisfying <2, installs no quote-extra-only dep
        self.assertTrue(os.path.exists(os.path.join(self.env, "lib", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "extradep")))
        with open(os.path.join(self.env, "lib", "__init__.py")) as f:
            self.assertEqual(f.read(), "lib = True\n")
        # fresh target with --no-deps: only the top package
        env2 = os.path.join(self.tmp, "env2")
        self.run_bin("install", "app", "--wheelhouse", self.wh, "--target", env2,
                     "--no-deps", "--no-cache-dir")
        self.assertTrue(os.path.exists(os.path.join(env2, "app", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(env2, "lib")))

    def test_force_reinstall_and_already_satisfied(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        p = self.install("alpha", "--wheelhouse", self.wh)
        self.assertIn("Requirement already satisfied: alpha", p.stdout)
        # tamper then reinstall with --force-reinstall repairs the file
        with open(os.path.join(self.env, "alpha", "__init__.py"), "w") as f:
            f.write("a = 666\n")
        p = self.install("alpha", "--wheelhouse", self.wh, "--force-reinstall")
        self.assertIn("Installed alpha-1.0.0", p.stdout)
        with open(os.path.join(self.env, "alpha", "__init__.py")) as f:
            self.assertEqual(f.read(), "a = 1\n")

    def test_no_compile_flag_and_target(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env,
                         "--no-compile", "-q")
        self.assertEqual(p.stdout, "")
        self.assertTrue(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))

    def test_prefix_install(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        prefix = os.path.join(self.tmp, "prefix")
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--prefix", prefix)
        sp = os.path.join(prefix, "lib", "python3.12", "site-packages")
        self.assertTrue(os.path.exists(os.path.join(sp, "alpha", "__init__.py")))
        self.assertTrue(os.path.exists(os.path.join(sp, "alpha-1.0.0.dist-info", "INSTALLER")))
        self.assertFalse(os.path.exists(os.path.join(sp, "cpip-manifest.json")))

    def test_python_venv_install_and_inspect(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        venv = os.path.join(self.tmp, "venv")
        sp = os.path.join(venv, "lib", "python3.11", "site-packages")
        os.makedirs(sp)
        with open(os.path.join(venv, "pyvenv.cfg"), "w") as f:
            f.write("home = /usr/bin\ninclude-system-site-packages = false\nversion = 3.11.7\n")
        p = self.run_bin("--python", venv, "install", "alpha", "--wheelhouse", self.wh,
                         "--no-cache-dir")
        self.assertIn(os.path.join("python3.11", "site-packages"), p.stdout)
        self.assertTrue(os.path.exists(os.path.join(sp, "alpha", "__init__.py")))
        di = os.path.join(sp, "alpha-1.0.0.dist-info")
        self.assertTrue(os.path.exists(os.path.join(di, "INSTALLER")))
        self.assertTrue(os.path.exists(os.path.join(di, "RECORD")))
        self.assertFalse(os.path.exists(os.path.join(sp, "cpip-manifest.json")))
        # global --python also drives list / freeze / show / check
        p = self.run_bin("--python", venv, "list")
        self.assertIn("alpha", p.stdout)
        p = self.run_bin("--python", venv, "freeze")
        self.assertEqual(p.stdout.strip(), "alpha==1.0.0")
        p = self.run_bin("--python", venv, "show", "alpha")
        self.assertIn("Name: alpha", p.stdout)
        p = self.run_bin("--python", venv, "check")
        self.assertIn("No broken requirements found.", p.stdout)
        self.run_bin("--python", venv, "uninstall", "-y", "alpha")
        self.assertFalse(os.path.exists(os.path.join(sp, "alpha")))
        self.assertFalse(os.path.exists(di))

    def test_hash_mismatch_fails_and_writes_nothing(self):
        make_wheel(self.wh, "broken-pkg", "0.1.0", {"broken/__init__.py": "x = 1\n"},
                   corrupt_hash_for="broken/__init__.py")
        p = self.run_bin("install", "broken-pkg", "--wheelhouse", self.wh, "--target", self.env,
                         check=False, env=dict(os.environ, CPIP_CACHE_DIR=self.cache))
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("hash mismatch", p.stderr)
        self.assertIn("broken/__init__.py", p.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.env, "broken", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "cpip-manifest.json")))

    def test_missing_and_invalid_inputs(self):
        p = self.run_bin("install", "nope", "--wheelhouse", self.wh, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("No matching distribution found", p.stderr)
        bad = os.path.join(self.tmp, "not-a-wheel.whl")
        with open(bad, "wb") as f:
            f.write(b"this is definitely not a zip archive at all")
        p = self.run_bin("install", bad, "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("not a zip", p.stderr)
        p = self.run_bin("install", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        p = self.run_bin("uninstall", "-y", "ghost", "--target", self.env)
        self.assertIn("WARNING: Skipping ghost as it is not installed.", p.stderr)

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

    def test_install_with_quoted_record_path(self):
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

    # ------------------------------------------------------------------
    # list / freeze / show / check
    # ------------------------------------------------------------------
    def test_list_columns_freeze_json(self):
        p = self.run_bin("list", "--target", self.env)
        self.assertEqual(p.stdout, "")
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta-tools", "2.0.1", {"beta_tools/__init__.py": "b = 2\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        self.install("beta-tools", "--wheelhouse", self.wh)
        p = self.run_bin("list", "--target", self.env)
        lines = p.stdout.splitlines()
        self.assertEqual(lines[0], "Package    Version")
        self.assertEqual(lines[1], "---------- -------")
        self.assertEqual(lines[2], "alpha      1.0.0")
        self.assertEqual(lines[3], "beta-tools 2.0.1")
        p = self.run_bin("list", "--target", self.env, "--format", "freeze")
        self.assertEqual(p.stdout, "alpha==1.0.0\nbeta-tools==2.0.1\n")
        p = self.run_bin("list", "--target", self.env, "--format", "json")
        data = json.loads(p.stdout)
        self.assertEqual(data, [{"name": "alpha", "version": "1.0.0"},
                                {"name": "beta-tools", "version": "2.0.1"}])
        p = self.run_bin("list", "--target", self.env, "--format", "bogus", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("Invalid format", p.stderr)

    def test_freeze(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta", "0.2.0", {"beta/__init__.py": "b = 1\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        self.install("beta", "--wheelhouse", self.wh)
        p = self.run_bin("freeze", "--target", self.env)
        self.assertEqual(p.stdout, "alpha==1.0.0\nbeta==0.2.0\n")
        p = self.run_bin("freeze", "--target", self.env, "--exclude", "beta")
        self.assertEqual(p.stdout, "alpha==1.0.0\n")

    def test_show_fields_and_files(self):
        make_wheel(self.wh, "beta-tools", "2.0.1", {"beta_tools/__init__.py": "b = 2\n"},
                   requires=["alpha>=1.0"])
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        self.install("beta-tools", "--wheelhouse", self.wh)
        p = self.run_bin("show", "beta-tools", "--target", self.env)
        for line in ("Name: beta-tools", "Version: 2.0.1", "Summary: cpip test wheel",
                     "Home-page: https://example.com/cpip", "Author: cpip tester",
                     "Author-email: tester@example.com", "License: MIT",
                     f"Location: {self.env}", "Requires: alpha", "Required-by: "):
            self.assertIn(line, p.stdout)
        p = self.run_bin("show", "alpha", "--target", self.env)
        self.assertIn("Required-by: beta-tools", p.stdout)
        p = self.run_bin("show", "-f", "alpha", "--target", self.env)
        self.assertIn("Files:", p.stdout)
        self.assertIn("  alpha/__init__.py", p.stdout)
        self.assertIn("  alpha-1.0.0.dist-info/RECORD", p.stdout)
        p = self.run_bin("show", "beta-tools", "alpha", "--target", self.env)
        self.assertEqual(p.stdout.count("---"), 1)
        p = self.run_bin("show", "ghost", "--target", self.env, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("WARNING: Package(s) not found: ghost", p.stderr)
        p = self.run_bin("show", "--target", self.env, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("WARNING: Please provide a package name or names.", p.stderr)

    def test_check_detects_broken_specifiers_and_clean(self):
        make_wheel(self.wh, "alpha", "1.5.0", {"alpha/__init__.py": "a = 1\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        p = self.run_bin("check", "--target", self.env)
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, "No broken requirements found.\n")
        # add dist-info records with each PEP 440 specifier kind
        cases = [
            ("==1.5.0", True), ("==1.*", True), ("==2.*", False),
            ("!=1.5.0", False), ("!=1.4.0", True),
            (">=1.5", True), ("<=1.5.0", True), ("<1.5", False), (">1.6", False),
            ("~=1.5", True), ("~=1.4.0", False), ("~=1.0", True),
        ]
        for spec, ok in cases:
            site = os.path.join(self.tmp, f"chk-{abs(hash(spec))}")
            os.makedirs(os.path.join(site, "alpha-1.5.0.dist-info"), exist_ok=True)
            with open(os.path.join(site, "alpha-1.5.0.dist-info", "METADATA"), "w") as f:
                f.write("Metadata-Version: 2.1\nName: alpha\nVersion: 1.5.0\n")
            os.makedirs(os.path.join(site, "dep-2.0.dist-info"), exist_ok=True)
            with open(os.path.join(site, "dep-2.0.dist-info", "METADATA"), "w") as f:
                f.write("Metadata-Version: 2.1\nName: dep\nVersion: 2.0\n"
                        f"Requires-Dist: alpha{spec}\n")
            p = self.run_bin("check", "--target", site, check=False)
            if ok:
                self.assertEqual(p.returncode, 0, f"{spec}: {p.stdout}")
            else:
                self.assertEqual(p.returncode, 1, f"{spec}: {p.stdout}")
                self.assertIn(f"dep 2.0 has requirement alpha{spec}, but you have alpha 1.5.0.",
                              p.stdout)

    def test_check_missing_dependency(self):
        make_wheel(self.wh, "app", "1.0.0", {"app/__init__.py": "app = 1\n"},
                   requires=["missing-pkg>=1.0"])
        self.run_bin("install", "app", "--wheelhouse", self.wh, "--target", self.env, "--no-deps")
        p = self.run_bin("check", "--target", self.env, check=False)
        self.assertEqual(p.returncode, 1)
        self.assertIn("app 1.0.0 requires missing-pkg, which is not installed.", p.stdout)

    # ------------------------------------------------------------------
    # uninstall / verify
    # ------------------------------------------------------------------
    def test_uninstall_removes_record_files_and_prunes_dirs(self):
        make_wheel(self.wh, "alpha", "1.0.0", {
            "alpha/__init__.py": "a = 1\n",
            "alpha/sub/util.py": "u = 2\n",
        })
        make_wheel(self.wh, "beta", "2.0.0", {"beta/__init__.py": "b = 2\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        self.install("beta", "--wheelhouse", self.wh)
        p = self.run_bin("uninstall", "-y", "alpha", "--target", self.env)
        self.assertIn("Found existing installation: alpha 1.0.0", p.stdout)
        self.assertIn("Uninstalling alpha-1.0.0:", p.stdout)
        self.assertIn("  Successfully uninstalled alpha-1.0.0", p.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha", "sub")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha")))
        self.assertFalse(os.path.exists(os.path.join(self.env, "alpha-1.0.0.dist-info")))
        self.assertTrue(os.path.exists(os.path.join(self.env, "beta", "__init__.py")))
        m = self.manifest()
        self.assertEqual(list(m["packages"].keys()), ["beta"])
        p = self.run_bin("uninstall", "-y", "alpha", "--target", self.env)
        self.assertIn("WARNING: Skipping alpha as it is not installed.", p.stderr)

    def test_verify_detects_tampering_and_reinstall_repairs(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        self.install("alpha", "--wheelhouse", self.wh)
        p = self.run_bin("verify", "--target", self.env)
        self.assertIn("Verified 5 files", p.stdout)
        with open(os.path.join(self.env, "alpha", "__init__.py"), "w") as f:
            f.write("a = 666\n")
        p = self.run_bin("verify", "--target", self.env, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("hash mismatch", p.stderr)
        self.install("alpha", "--wheelhouse", self.wh, "--force-reinstall")
        p = self.run_bin("verify", "--target", self.env)
        self.assertIn("Verified", p.stdout)

    # ------------------------------------------------------------------
    # download / wheel
    # ------------------------------------------------------------------
    def test_download_copies_valid_wheels(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta", "2.0.0", {"beta/__init__.py": "b = 1\n"},
                   requires=["alpha>=1.0"])
        dest = os.path.join(self.tmp, "dl")
        p = self.run_bin("download", "beta", "-f", self.wh, "-d", dest)
        self.assertIn("Saved", p.stdout)
        self.assertIn("Successfully downloaded", p.stdout)
        self.assertTrue(os.path.exists(os.path.join(dest, "beta-2.0.0-py3-none-any.whl")))
        self.assertTrue(os.path.exists(os.path.join(dest, "alpha-1.0.0-py3-none-any.whl")))
        # corrupt wheel is rejected rather than copied
        bad = os.path.join(self.tmp, "bad-1.0-py3-none-any.whl")
        with open(bad, "wb") as f:
            f.write(b"not a zip")
        p = self.run_bin("download", bad, "-d", dest, check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("invalid wheel", p.stderr)

    def test_wheel_copies_from_wheelhouse(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        wd = os.path.join(self.tmp, "wheels")
        p = self.run_bin("wheel", "alpha", "-f", self.wh, "-w", wd)
        self.assertIn("Created wheel for", p.stdout)
        self.assertIn("Saved", p.stdout)
        self.assertIn("Successfully built", p.stdout)
        self.assertTrue(os.path.exists(os.path.join(wd, "alpha-1.0.0-py3-none-any.whl")))

    # ------------------------------------------------------------------
    # hash
    # ------------------------------------------------------------------
    def test_hash_sha256_sha384_sha512(self):
        f = os.path.join(self.tmp, "data.bin")
        payload = b"cpip hash data\n" * 500
        with open(f, "wb") as fh:
            fh.write(payload)
        p = self.run_bin("hash", f)
        self.assertEqual(p.stdout, f"{f}:\n--hash=sha256:{hashlib.sha256(payload).hexdigest()}\n")
        p = self.run_bin("hash", "-a", "sha512", f)
        self.assertEqual(p.stdout, f"{f}:\n--hash=sha512:{hashlib.sha512(payload).hexdigest()}\n")
        p = self.run_bin("hash", "-a", "sha384", f)
        self.assertEqual(p.stdout, f"{f}:\n--hash=sha384:{hashlib.sha384(payload).hexdigest()}\n")
        p = self.run_bin("hash", "-a", "md5", f, check=False)
        self.assertEqual(p.returncode, 2)
        p = self.run_bin("hash", check=False)
        self.assertEqual(p.returncode, 1)

    # ------------------------------------------------------------------
    # cache
    # ------------------------------------------------------------------
    def test_cache_dir_info_list_purge_and_warm_install(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        make_wheel(self.wh, "beta", "2.0.0", {"beta/__init__.py": "b = 1\n"})
        env = dict(os.environ, CPIP_CACHE_DIR=self.cache)
        p = subprocess.run([BIN, "cache", "dir"], capture_output=True, text=True, env=env)
        self.assertEqual(p.stdout.strip(), self.cache)
        # cold install populates the unpacked wheel cache
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env, env=env)
        unpacked = os.path.join(self.cache, "unpacked")
        self.assertTrue(os.path.isdir(unpacked))
        self.assertEqual(len(os.listdir(unpacked)), 1)
        p = self.run_bin("cache", "info", env=env)
        self.assertIn("Locally built wheels location", p.stdout)
        self.assertIn("Unpacked wheel cache location:", p.stdout)
        self.assertIn("Number of unpacked wheels: 1", p.stdout)
        p = self.run_bin("cache", "list", env=env)
        self.assertIn("alpha-1.0.0", p.stdout)
        p = self.run_bin("cache", "list", "--format", "abspath", env=env)
        self.assertIn(unpacked, p.stdout)
        # warm install into a fresh target copies from the cache and works
        env2 = os.path.join(self.tmp, "env2")
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", env2, env=env)
        self.assertIn("Installed alpha-1.0.0", p.stdout)
        with open(os.path.join(env2, "alpha", "__init__.py")) as f:
            self.assertEqual(f.read(), "a = 1\n")
        self.assertTrue(os.path.exists(os.path.join(env2, "alpha-1.0.0.dist-info", "RECORD")))
        # second install into the same target is a fast no-op
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", env2, env=env)
        self.assertIn("Requirement already satisfied", p.stdout)
        # warm path should be quick (well under a second even on a busy machine)
        t0 = time.time()
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", env2, env=env)
        self.assertLess(time.time() - t0, 1.0)
        # purge clears the cache
        p = self.run_bin("cache", "purge", env=env)
        self.assertIn("Files removed:", p.stdout)
        self.assertFalse(os.path.exists(unpacked))
        p = self.run_bin("cache", "info", env=env)
        self.assertIn("Number of unpacked wheels: 0", p.stdout)

    def test_no_cache_dir_skips_cache(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        env = dict(os.environ, CPIP_CACHE_DIR=self.cache)
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env,
                         "--no-cache-dir", env=env)
        self.assertIn("Installed alpha-1.0.0", p.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.cache, "unpacked")))

    # ------------------------------------------------------------------
    # env defaults
    # ------------------------------------------------------------------
    def test_env_var_defaults(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        env = dict(os.environ, CPIP_WHEELHOUSE=self.wh, CPIP_TARGET=self.env)
        p = subprocess.run([BIN, "install", "alpha", "--quiet"], capture_output=True, text=True, env=env)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "")
        self.assertTrue(os.path.exists(os.path.join(self.env, "alpha", "__init__.py")))

    def test_corrupt_cache_entry_falls_back_to_unpack(self):
        make_wheel(self.wh, "alpha", "1.0.0", {"alpha/__init__.py": "a = 1\n"})
        env = dict(os.environ, CPIP_CACHE_DIR=self.cache)
        self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", self.env, env=env)
        # damage the cached file content; warm install should still work via cache,
        # and removing meta.txt forces a fresh unpack
        unpacked = os.path.join(self.cache, "unpacked")
        for key in os.listdir(unpacked):
            os.remove(os.path.join(unpacked, key, "meta.txt"))
        env2 = os.path.join(self.tmp, "env2")
        p = self.run_bin("install", "alpha", "--wheelhouse", self.wh, "--target", env2, env=env)
        self.assertIn("Installed alpha-1.0.0", p.stdout)
        with open(os.path.join(env2, "alpha", "__init__.py")) as f:
            self.assertEqual(f.read(), "a = 1\n")


if __name__ == "__main__":
    unittest.main()
