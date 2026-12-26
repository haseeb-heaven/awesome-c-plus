"""Shared helpers for the ctreesitter end-to-end tests."""
import json
import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "ctreesitter"
BINARY = PROJECT / "bin" / "ctreesitter"
FIXTURES = Path(__file__).resolve().parent / "fixtures"

_built = False


def ensure_built():
    global _built
    if _built and BINARY.exists():
        return
    if not BINARY.exists():
        env = os.environ.copy()
        sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"
        if sdk.exists():
            env["PATH"] = f"{sdk}:{env.get('PATH', '')}"
        subprocess.run(
            [str(PROJECT / "build.sh"), "--release"],
            check=True,
            env=env,
            cwd=PROJECT,
            capture_output=True,
            text=True,
        )
    _built = True


def run_ct(*args, input_text=None, timeout=120):
    ensure_built()
    return subprocess.run(
        [str(BINARY), *[str(a) for a in args]],
        input=input_text,
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def parse_json_tree(path, grammar="json"):
    p = run_ct("parse", path, "-g", grammar, "--json")
    assert p.returncode == 0, p.stderr
    return json.loads(p.stdout)


def walk_nodes(node):
    if node is None:
        return
    yield node
    for child in node.get("children", []):
        yield from walk_nodes(child)


def node_text(source_bytes, node):
    return source_bytes[node["start_byte"]:node["end_byte"]].decode("utf-8", errors="replace")


def sexp_of(text, grammar="json", suffix=".json"):
    import tempfile

    with tempfile.NamedTemporaryFile("w", suffix=suffix, delete=False) as f:
        f.write(text)
        name = f.name
    try:
        p = run_ct("parse", name, "-g", grammar)
        assert p.returncode == 0, p.stderr
        return p.stdout.strip()
    finally:
        os.unlink(name)
