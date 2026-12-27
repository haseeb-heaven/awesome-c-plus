"""End-to-end tests for cpm — the C+ package manager.

Run:  python3 -m pytest tests/cpm -q
"""
import hashlib
import http.server
import json
import os
import socket
import subprocess
import tarfile
import tempfile
import threading
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cpm"
BIN = PROJECT / "bin" / "cpm"
CPLUS = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"

_memo = {}


def binary():
    if "bin" in _memo:
        return _memo["bin"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = str(CPLUS.parent) + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["bin"] = BIN
    return BIN


def cpm(*args, cwd=None, env=None, check=True, timeout=30):
    run_env = dict(os.environ)
    run_env.pop("CPM_REGISTRY", None)
    if env:
        run_env.update(env)
    proc = subprocess.run(
        [str(binary())] + [str(a) for a in args],
        capture_output=True,
        text=True,
        cwd=cwd,
        env=run_env,
        timeout=timeout,
    )
    if check and proc.returncode != 0:
        raise AssertionError(
            f"cpm {' '.join(map(str, args))} failed ({proc.returncode}):\nstdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return proc


def sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def version_int(version):
    parts = [int(p) for p in version.split(".")[:3]]
    return parts[0] * 10000 + parts[1] * 100 + parts[2]


def make_package(path, name, version, deps=None, libs=None, description=""):
    path = Path(path)
    (path / "src").mkdir(parents=True, exist_ok=True)
    inc = path / "include"
    inc.mkdir(parents=True, exist_ok=True)
    manifest = {
        "name": name,
        "version": version,
        "description": description or f"{name} library",
        "dependencies": deps or {},
    }
    if libs:
        manifest["libs"] = libs
    (path / "cplus.json").write_text(json.dumps(manifest, indent=2) + "\n")
    guard = f"CPM_TEST_{name.upper().replace('-', '_')}_{version.replace('.', '_')}_H"
    (inc / f"{name}.h").write_text(
        f"#ifndef {guard}\n#define {guard}\n"
        f"static inline int {name.replace('-', '_')}_version(void) {{ return {version_int(version)}; }}\n"
        f"#endif\n"
    )
    (path / "src" / f"{name}.cp").write_text(
        f'#include "{name}.h"\nint {name.replace("-", "_")}_symbol(void) {{ return {name.replace("-", "_")}_version(); }}\n'
    )
    return path


def make_project(path, name="app", deps=None, registry=None, version="0.1.0"):
    path = Path(path)
    (path / "src").mkdir(parents=True, exist_ok=True)
    manifest = {"name": name, "version": version, "dependencies": deps or {}}
    if registry is not None:
        manifest["registry"] = str(registry)
    (path / "cplus.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return path


def read_lock(project):
    return json.loads((Path(project) / "cplus.lock").read_text())


def locked_versions(project):
    return {p["name"]: p["version"] for p in read_lock(project)["packages"]}


def read_index(reg):
    return json.loads((Path(reg) / "index.json").read_text())


class RegistryFixture:
    def __init__(self, root):
        self.root = Path(root)
        self.root.mkdir(parents=True, exist_ok=True)
        self.pkgs = self.root.parent / "pkgs"
        self.pkgs.mkdir(exist_ok=True)

    def publish_raw(self, name, version, deps=None, libs=None, description=""):
        proj = self.pkgs / f"{name}-{version}"
        make_package(proj, name, version, deps=deps, libs=libs, description=description)
        cpm("publish", "--registry", str(self.root), cwd=proj)
        return proj

    def tarball(self, name, version):
        return self.root / "tarballs" / f"{name}-{version}.tar.gz"


@pytest.fixture
def registry(tmp_path):
    return RegistryFixture(tmp_path / "registry")


def start_http_server(directory, chunked_index=False):
    directory = str(directory)

    class Handler(http.server.SimpleHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def __init__(self, *a, **kw):
            super().__init__(*a, directory=directory, **kw)

        def log_message(self, *a):
            pass

        def do_GET(self):
            if chunked_index and self.path == "/index.json":
                data = (Path(directory) / "index.json").read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                for i in range(0, len(data), 7):
                    part = data[i:i + 7]
                    self.wfile.write(f"{len(part):x}\r\n".encode() + part + b"\r\n")
                self.wfile.write(b"0\r\n\r\n")
                return
            super().do_GET()

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, f"http://127.0.0.1:{port}"


# --------------------------------------------------------------------------- basics


def test_help_and_version():
    out = cpm("--version").stdout.strip()
    assert out.startswith("cpm ")
    help_text = cpm("--help").stdout
    for word in ["init", "add", "remove", "resolve", "install", "list", "outdated", "pack", "publish", "explain", "--selftest"]:
        assert word in help_text
    bad = cpm("nonsense", check=False)
    assert bad.returncode == 2
    assert "unknown command" in bad.stderr
    opt = cpm("--frobnicate", check=False)
    assert opt.returncode == 2


def test_selftest():
    res = cpm("--selftest")
    assert "TAP version 13" in res.stdout
    assert "1..19" in res.stdout
    assert "not ok" not in res.stdout
    assert "# all 19 checks passed" in res.stdout


def test_init_creates_manifest_and_starter():
    with tempfile.TemporaryDirectory() as td:
        target = Path(td) / "myproj"
        res = cpm("init", str(target), "--name", "myproj")
        assert "Initialized" in res.stdout
        manifest = json.loads((target / "cplus.json").read_text())
        assert manifest["name"] == "myproj"
        assert manifest["version"] == "0.1.0"
        assert manifest["dependencies"] == {}
        assert (target / "src" / "main.cp").exists()
        again = cpm("init", str(target), check=False)
        assert again.returncode == 1
        assert "already exists" in again.stderr
        # default name comes from the directory
        target2 = Path(td) / "cool-lib"
        cpm("init", str(target2))
        assert json.loads((target2 / "cplus.json").read_text())["name"] == "cool-lib"


def test_pack_builds_tarball_with_manifest_and_hash(tmp_path):
    pkg = make_package(tmp_path / "alpha", "alpha", "1.0.0")
    (pkg / "README.md").write_text("# alpha\n")
    (pkg / "LICENSE").write_text("MIT\n")
    (pkg / "notes.txt").write_text("not packed\n")
    res = cpm("pack", "--json", cwd=pkg)
    info = json.loads(res.stdout)
    tb = Path(info["tarball"])
    assert tb.exists()
    assert tb.name == "alpha-1.0.0.tar.gz"
    assert info["integrity"] == "sha256:" + sha256_file(tb)
    assert info["bytes"] == tb.stat().st_size
    with tarfile.open(tb, "r:gz") as tf:
        names = sorted(tf.getnames())
    assert "cplus.json" in names
    assert "include/alpha.h" in names
    assert "src/alpha.cp" in names
    assert "README.md" in names
    assert "LICENSE" in names
    assert "notes.txt" not in names
    # deterministic: packing twice yields the same sha256
    res2 = cpm("pack", "--json", "--out", str(tmp_path / "second.tar.gz"), cwd=pkg)
    assert json.loads(res2.stdout)["integrity"] == info["integrity"]


def test_publish_updates_local_registry(registry):
    registry.publish_raw("alpha", "1.0.0", description="Alpha library")
    registry.publish_raw("alpha", "1.1.0", description="Alpha library")
    idx = read_index(registry.root)
    assert idx["schema"] == 1
    versions = idx["packages"]["alpha"]["versions"]
    assert set(versions) == {"1.0.0", "1.1.0"}
    assert idx["packages"]["alpha"]["description"] == "Alpha library"
    for v in ("1.0.0", "1.1.0"):
        entry = versions[v]
        assert entry["tarball"] == f"tarballs/alpha-{v}.tar.gz"
        assert entry["integrity"] == "sha256:" + sha256_file(registry.tarball("alpha", v))
        assert (registry.root / entry["tarball"]).exists()


# --------------------------------------------------------------------------- resolve / lock


def test_resolve_transitive_diamond(registry, tmp_path):
    registry.publish_raw("core", "1.0.0")
    registry.publish_raw("core", "1.2.0")
    registry.publish_raw("core", "2.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"core": "^1.0.0"})
    registry.publish_raw("gamma", "1.0.0", deps={"core": ">=1.1.0, <2.0.0"})
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0", "gamma": "^1.0.0"})
    res = cpm("resolve", "--registry", str(registry.root), cwd=app)
    assert "resolved 3 package(s)" in res.stdout
    lock = read_lock(app)
    assert lock["lockfile_version"] == 1
    assert lock["manifest_hash"] == "sha256:" + sha256_file(app / "cplus.json")
    assert locked_versions(app) == {"beta": "1.0.0", "core": "1.2.0", "gamma": "1.0.0"}
    core = [p for p in lock["packages"] if p["name"] == "core"][0]
    assert core["integrity"].startswith("sha256:")
    assert core["source"] == "tarballs/core-1.2.0.tar.gz"
    # lock alias + deterministic rewrite
    before = (app / "cplus.lock").read_text()
    cpm("lock", "--registry", str(registry.root), cwd=app)
    assert (app / "cplus.lock").read_text() == before


def test_resolve_backtracks_over_higher_version(registry, tmp_path):
    registry.publish_raw("core", "1.0.0")
    registry.publish_raw("core", "2.0.0")
    registry.publish_raw("left", "1.0.0", deps={"core": "^1.0.0"})
    registry.publish_raw("left", "1.1.0", deps={"core": "^2.0.0"})
    registry.publish_raw("right", "1.0.0", deps={"core": "^1.0.0"})
    registry.publish_raw("top", "1.0.0", deps={"left": "^1.0.0", "right": "^1.0.0"})
    app = make_project(tmp_path / "app", deps={"top": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    versions = locked_versions(app)
    assert versions == {"core": "1.0.0", "left": "1.0.0", "right": "1.0.0", "top": "1.0.0"}


@pytest.mark.parametrize(
    "range_spec,expected",
    [
        ("1.0.0", "1.0.0"),
        ("^1.0.0", "1.3.0"),
        ("~1.2.0", "1.2.9"),
        (">=1.1.0, <1.3.0", "1.2.9"),
        ("1.2.x", "1.2.9"),
        ("*", "2.0.0"),
        ("^1.0.0 || ^2.0.0", "2.0.0"),
    ],
)
def test_semver_ranges(registry, tmp_path, range_spec, expected):
    for v in ["1.0.0", "1.1.0", "1.2.9", "1.3.0", "2.0.0"]:
        registry.publish_raw("lib", v)
    app = make_project(tmp_path / f"app-{abs(hash(range_spec))}", deps={"lib": range_spec})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    assert locked_versions(app) == {"lib": expected}


def test_semver_zero_major_caret(registry, tmp_path):
    for v in ["0.2.3", "0.2.9", "0.3.0"]:
        registry.publish_raw("tiny", v)
    app = make_project(tmp_path / "app", deps={"tiny": "^0.2.3"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    assert locked_versions(app) == {"tiny": "0.2.9"}


def test_version_conflict_is_reported(registry, tmp_path):
    registry.publish_raw("shared", "1.0.0")
    registry.publish_raw("shared", "2.0.0")
    registry.publish_raw("left", "1.0.0", deps={"shared": "^1.0.0"})
    registry.publish_raw("right", "1.0.0", deps={"shared": ">=2.0.0"})
    app = make_project(tmp_path / "app", deps={"left": "^1.0.0", "right": "^1.0.0"})
    res = cpm("resolve", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode == 3
    assert "version conflict" in res.stderr
    assert "shared" in res.stderr
    assert not (app / "cplus.lock").exists()


def test_missing_package_is_reported(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"ghost": "^1.0.0"})
    res = cpm("resolve", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode != 0
    assert "ghost" in res.stderr
    assert "not found" in res.stderr


def test_add_rolls_back_manifest_on_conflict(registry, tmp_path):
    registry.publish_raw("shared", "1.0.0")
    registry.publish_raw("shared", "2.0.0")
    registry.publish_raw("left", "1.0.0", deps={"shared": "^1.0.0"})
    registry.publish_raw("right", "1.0.0", deps={"shared": ">=2.0.0"})
    app = make_project(tmp_path / "app", deps={"left": "^1.0.0"})
    original = (app / "cplus.json").read_text()
    res = cpm("add", "right", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode == 3
    assert "version conflict" in res.stderr
    assert (app / "cplus.json").read_text() == original


# --------------------------------------------------------------------------- install


def test_install_verifies_and_generates_build_integration(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0", libs=["m"])
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    res = cpm("add", "alpha", "--registry", str(registry.root), cwd=app)
    assert "installed 1 package(s)" in res.stdout
    pkg_dir = app / "vendor" / "cache" / "alpha-1.0.0"
    assert (pkg_dir / "include" / "alpha.h").exists()
    assert (pkg_dir / "src" / "alpha.cp").exists()
    assert (pkg_dir / ".cpm-integrity").read_text().startswith("sha256:")
    header = (app / "vendor" / "cpm_deps.h").read_text()
    assert "#define CPM_DEP_COUNT 1" in header
    assert '#define CPM_DEP_ALPHA_VERSION "1.0.0"' in header
    assert '"vendor/cache/alpha-1.0.0/include"' in header
    assert '"-lm"' in header
    flags = (app / "vendor" / "cpm_flags.txt").read_text()
    assert "-Ivendor/cache/alpha-1.0.0/include" in flags
    assert "-lm" in flags
    # second install uses the cache stamp
    res2 = cpm("install", "--registry", str(registry.root), cwd=app)
    assert "installed 0 package(s), 1 cached" in res2.stdout
    # --force re-extracts
    res3 = cpm("install", "--registry", str(registry.root), "--force", cwd=app)
    assert "installed 1 package(s), 0 cached" in res3.stdout


def test_lock_then_install(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"alpha": "^1.0.0"})
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    assert not (app / "vendor").exists()
    res = cpm("install", "--registry", str(registry.root), cwd=app)
    assert "installed 2 package(s)" in res.stdout
    assert (app / "vendor" / "cache" / "alpha-1.0.0" / "include" / "alpha.h").exists()
    assert (app / "vendor" / "cache" / "beta-1.0.0" / "include" / "beta.h").exists()


def test_integrity_mismatch_rejected(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    lock = read_lock(app)
    expected = lock["packages"][0]["integrity"]
    assert expected == "sha256:" + sha256_file(registry.tarball("alpha", "1.0.0"))
    # corrupt the tarball in the registry
    with open(registry.tarball("alpha", "1.0.0"), "ab") as f:
        f.write(b"tampered")
    res = cpm("install", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode == 4
    assert "integrity mismatch" in res.stderr
    assert "alpha" in res.stderr
    assert not (app / "vendor" / "cache" / "alpha-1.0.0").exists()
    # nothing cached under .tarballs either
    cached = app / "vendor" / "cache" / ".tarballs" / "alpha-1.0.0.tar.gz"
    assert not cached.exists()


def test_tampered_lock_integrity_rejected(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    lock = read_lock(app)
    lock["packages"][0]["integrity"] = "sha256:" + "0" * 64
    (app / "cplus.lock").write_text(json.dumps(lock))
    res = cpm("install", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode == 4
    assert "integrity mismatch" in res.stderr


def test_offline_install_uses_cache_and_misses_fail(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"alpha": "^1.0.0"})
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0"})
    cpm("install", "--registry", str(registry.root), cwd=app)
    # remove the unpacked trees; keep the tarball cache
    for d in (app / "vendor" / "cache").iterdir():
        if d.is_dir() and d.name != ".tarballs":
            import shutil

            shutil.rmtree(d)
    moved = tmp_path / "registry-moved"
    registry.root.rename(moved)
    res = cpm("install", "--offline", cwd=app)
    assert "installed 2 package(s)" in res.stdout
    assert (app / "vendor" / "cache" / "alpha-1.0.0" / "include" / "alpha.h").exists()
    # remove the tarball cache too -> offline cache miss
    shutil.rmtree(app / "vendor" / "cache")
    res2 = cpm("install", "--offline", cwd=app, check=False)
    assert res2.returncode == 5
    assert "offline mode" in res2.stderr


def test_offline_requires_existing_lock(registry, tmp_path):
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    res = cpm("install", "--offline", cwd=app, check=False)
    assert res.returncode != 0
    assert "lock" in res.stderr.lower()


def test_frozen_flag_rejects_stale_lock(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("beta", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    # edit the manifest without re-resolving
    (app / "cplus.json").write_text(
        json.dumps({"name": "app", "version": "0.1.0", "dependencies": {"alpha": "^1.0.0", "beta": "^1.0.0"}}) + "\n"
    )
    res = cpm("install", "--frozen", "--registry", str(registry.root), cwd=app, check=False)
    assert res.returncode != 0
    assert "out of date" in res.stderr
    # without --frozen the lock is refreshed automatically
    res2 = cpm("install", "--registry", str(registry.root), cwd=app)
    assert "installed 2 package(s)" in res2.stdout or "total 2" in res2.stdout
    assert locked_versions(app) == {"alpha": "1.0.0", "beta": "1.0.0"}


def test_registry_from_manifest_and_env(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"}, registry=registry.root)
    cpm("resolve", cwd=app)
    assert locked_versions(app) == {"alpha": "1.0.0"}
    app2 = make_project(tmp_path / "app2", deps={"alpha": "^1.0.0"})
    cpm("resolve", cwd=app2, env={"CPM_REGISTRY": str(registry.root)})
    assert locked_versions(app2) == {"alpha": "1.0.0"}


def test_registry_http_index_and_install(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("alpha", "1.1.0")
    registry.publish_raw("beta", "1.0.0", deps={"alpha": "^1.0.0"})
    server, url = start_http_server(registry.root)
    try:
        app = make_project(tmp_path / "app", deps={"beta": "^1.0.0"})
        res = cpm("add", "beta", "--registry", url, cwd=app)
        assert "resolved 2 package(s)" in res.stdout
        assert "installed 2 package(s)" in res.stdout
        assert locked_versions(app) == {"alpha": "1.1.0", "beta": "1.0.0"}
        assert (app / "vendor" / "cache" / "alpha-1.1.0" / "include" / "alpha.h").exists()
        assert (app / "vendor" / "cache" / "beta-1.0.0" / "include" / "beta.h").exists()
    finally:
        server.shutdown()
        server.server_close()


def test_registry_http_chunked_index(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    server, url = start_http_server(registry.root, chunked_index=True)
    try:
        app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
        cpm("resolve", "--registry", url, cwd=app)
        assert locked_versions(app) == {"alpha": "1.0.0"}
        cpm("install", "--registry", url, cwd=app)
        assert (app / "vendor" / "cache" / "alpha-1.0.0" / "include" / "alpha.h").exists()
    finally:
        server.shutdown()
        server.server_close()


def test_http_registry_error_status_is_reported(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    server, url = start_http_server(registry.root)
    server.shutdown()
    server.server_close()
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    res = cpm("resolve", "--registry", url, cwd=app, check=False)
    assert res.returncode != 0
    assert res.stderr.strip()


def test_dependency_header_compiles_and_links(registry, tmp_path):
    if not CPLUS.exists():
        pytest.skip("C+ compiler not available")
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    cpm("add", "alpha", "--registry", str(registry.root), cwd=app)
    (app / "src" / "main.cp").write_text(
        '#include <stdio.h>\n#include "cpm_deps.h"\n#include "alpha.h"\n\n'
        "int main() {\n"
        "    printf(\"%d %s\\n\", alpha_version(), CPM_DEP_ALPHA_VERSION);\n"
        "    printf(\"%s\\n\", cpm_include_paths[0]);\n"
        "    return CPM_DEP_COUNT == 1 ? 0 : 1;\n"
        "}\n"
    )
    flags = (app / "vendor" / "cpm_flags.txt").read_text().split()
    out = tmp_path / "app-bin"
    env = dict(os.environ)
    env["PATH"] = str(CPLUS.parent) + os.pathsep + env.get("PATH", "")
    compile_cmd = [
        str(CPLUS), "src/main.cp", "--release", "--default", "--no-werror", "--sanitize=none",
        "-I", "vendor", *flags, "-o", str(out),
    ]
    proc = subprocess.run(compile_cmd, cwd=app, capture_output=True, text=True, env=env, timeout=60)
    assert proc.returncode == 0, proc.stderr
    run = subprocess.run([str(out)], capture_output=True, text=True)
    assert run.returncode == 0
    assert run.stdout.splitlines()[0] == "10000 1.0.0"
    assert run.stdout.splitlines()[1] == "vendor/cache/alpha-1.0.0/include"


# --------------------------------------------------------------------------- list / outdated / explain / add / remove / pack


def test_list_text_and_json(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"alpha": "^1.0.0"})
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    text = cpm("list", cwd=app).stdout
    assert "beta" in text and "direct" in text and "alpha" in text and "transitive" in text
    assert "[pending]" in text
    cpm("install", "--registry", str(registry.root), cwd=app)
    assert "[installed]" in cpm("list", cwd=app).stdout
    data = json.loads(cpm("list", "--json", cwd=app).stdout)
    assert [p["name"] for p in data["packages"]] == ["alpha", "beta"]
    by_name = {p["name"]: p for p in data["packages"]}
    assert by_name["beta"]["direct"] is True
    assert by_name["alpha"]["direct"] is False
    assert by_name["alpha"]["installed"] is True
    assert by_name["alpha"]["integrity"].startswith("sha256:")


def test_outdated_reports_newer_versions(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    app = make_project(tmp_path / "app", deps={"alpha": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    out = cpm("outdated", "--registry", str(registry.root), cwd=app).stdout
    assert "up to date" in out
    assert "0 of 1" in out
    registry.publish_raw("alpha", "1.1.0")
    out2 = cpm("outdated", "--registry", str(registry.root), cwd=app).stdout
    assert "1.0.0" in out2 and "1.1.0" in out2
    assert "1 of 1" in out2
    data = json.loads(cpm("outdated", "--json", "--registry", str(registry.root), cwd=app).stdout)
    entry = data["packages"][0]
    assert entry == {"name": "alpha", "locked": "1.0.0", "latest": "1.1.0", "outdated": True}
    # resolving again moves the lock forward
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    assert locked_versions(app) == {"alpha": "1.1.0"}
    data2 = json.loads(cpm("outdated", "--json", "--registry", str(registry.root), cwd=app).stdout)
    assert data2["packages"][0]["outdated"] is False


def test_explain_tree_and_package(registry, tmp_path):
    registry.publish_raw("core", "1.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"core": "^1.0.0"})
    registry.publish_raw("gamma", "1.0.0", deps={"core": ">=1.0.0"})
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0", "gamma": "^1.0.0"})
    cpm("resolve", "--registry", str(registry.root), cwd=app)
    tree = cpm("explain", cwd=app).stdout
    assert tree.splitlines()[0].strip() == "app 0.1.0"
    assert "+ beta 1.0.0 [^1.0.0]" in tree
    assert "+ gamma 1.0.0 [^1.0.0]" in tree
    assert "+ core 1.0.0 [^1.0.0]" in tree
    detail = cpm("explain", "core", cwd=app).stdout
    assert "core 1.0.0" in detail
    assert "beta 1.0.0 (^1.0.0)" in detail
    assert "gamma 1.0.0 (>=1.0.0)" in detail
    bad = cpm("explain", "nope", cwd=app, check=False)
    assert bad.returncode != 0
    assert "not in the dependency graph" in bad.stderr


def test_add_default_range_and_explicit_range(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("alpha", "1.4.0")
    app = make_project(tmp_path / "app")
    cpm("add", "alpha", "--registry", str(registry.root), "--no-install", cwd=app)
    manifest = json.loads((app / "cplus.json").read_text())
    assert manifest["dependencies"]["alpha"] == "^1.4.0"
    assert locked_versions(app) == {"alpha": "1.4.0"}
    assert not (app / "vendor").exists()
    cpm("add", "alpha@~1.0.0", "--registry", str(registry.root), "--no-install", cwd=app)
    manifest = json.loads((app / "cplus.json").read_text())
    assert manifest["dependencies"]["alpha"] == "~1.0.0"
    assert locked_versions(app) == {"alpha": "1.0.0"}
    missing = cpm("add", "ghost", "--registry", str(registry.root), cwd=app, check=False)
    assert missing.returncode != 0
    assert "not found" in missing.stderr
    assert json.loads((app / "cplus.json").read_text())["dependencies"]["alpha"] == "~1.0.0"


def test_remove_rewrites_lock_and_prunes_vendor(registry, tmp_path):
    registry.publish_raw("alpha", "1.0.0")
    registry.publish_raw("beta", "1.0.0", deps={"alpha": "^1.0.0"})
    registry.publish_raw("gamma", "1.0.0")
    app = make_project(tmp_path / "app", deps={"beta": "^1.0.0", "gamma": "^1.0.0"})
    cpm("install", "--registry", str(registry.root), cwd=app)
    assert locked_versions(app) == {"alpha": "1.0.0", "beta": "1.0.0", "gamma": "1.0.0"}
    res = cpm("remove", "gamma", "--registry", str(registry.root), cwd=app)
    assert "removed gamma" in res.stdout
    manifest = json.loads((app / "cplus.json").read_text())
    assert "gamma" not in manifest["dependencies"]
    assert locked_versions(app) == {"alpha": "1.0.0", "beta": "1.0.0"}
    assert not (app / "vendor" / "cache" / "gamma-1.0.0").exists()
    assert not (app / "vendor" / "cache" / ".tarballs" / "gamma-1.0.0.tar.gz").exists()
    assert (app / "vendor" / "cache" / "beta-1.0.0").exists()
    res2 = cpm("remove", "gamma", cwd=app, check=False)
    assert res2.returncode != 0
    assert "not a direct dependency" in res2.stderr
    # removing the last dependency needs no registry
    cpm("remove", "beta", "--registry", str(registry.root), cwd=app)
    lock = read_lock(app)
    assert lock["packages"] == []
    assert lock["manifest_hash"] == "sha256:" + sha256_file(app / "cplus.json")


def test_publish_rejects_http_registry(registry, tmp_path):
    pkg = make_package(tmp_path / "alpha", "alpha", "1.0.0")
    res = cpm("publish", "--registry", "http://127.0.0.1:9", cwd=pkg, check=False)
    assert res.returncode != 0
    assert "local registry" in res.stderr
