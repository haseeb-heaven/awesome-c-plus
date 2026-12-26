"""Shared helpers for the cgit end-to-end test-suite."""
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cgit")
BIN = os.path.join(APP, "bin", "cgit")

_built = False


def ensure_built():
    """Builds apps/cgit/bin/cgit once if it is missing."""
    global _built
    if _built and os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return BIN
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)
    _built = True
    return BIN


def base_env(extra=None):
    env = dict(os.environ)
    env.setdefault("GIT_AUTHOR_NAME", "Test Author")
    env.setdefault("GIT_AUTHOR_EMAIL", "author@example.com")
    env.setdefault("GIT_COMMITTER_NAME", "Test Committer")
    env.setdefault("GIT_COMMITTER_EMAIL", "committer@example.com")
    env.pop("CGIT_DIR", None)
    if extra:
        env.update(extra)
    return env


def run(cgit_args, cwd, check=False, input_text=None, env=None):
    ensure_built()
    p = subprocess.run(
        [BIN] + list(cgit_args),
        cwd=cwd,
        input=input_text,
        capture_output=True,
        text=True,
        env=base_env(env),
    )
    if check and p.returncode != 0:
        raise AssertionError(
            "cgit %s failed (%d)\nstdout:\n%s\nstderr:\n%s"
            % (" ".join(cgit_args), p.returncode, p.stdout, p.stderr)
        )
    return p


def git(args, cwd, check=False, env=None, input_text=None):
    e = base_env(env)
    e["GIT_CONFIG_NOSYSTEM"] = "1"
    p = subprocess.run(
        ["git"] + list(args),
        cwd=cwd,
        input=input_text,
        capture_output=True,
        text=True,
        env=e,
    )
    if check and p.returncode != 0:
        raise AssertionError(
            "git %s failed (%d)\nstdout:\n%s\nstderr:\n%s"
            % (" ".join(args), p.returncode, p.stdout, p.stderr)
        )
    return p


def write_file(root, rel, content):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(content)
    return path


def read_file(root, rel):
    with open(os.path.join(root, rel), "r", encoding="utf-8") as fh:
        return fh.read()


def init_repo(cwd, branch="main"):
    os.makedirs(cwd, exist_ok=True)
    p = run(["init", "-b", branch], cwd=cwd, check=True)
    return p


def configure_user(cwd, name="Test User", email="test@example.com"):
    run(["remote"], cwd=cwd)  # no-op check that this is a repo
    git(["config", "user.name", name], cwd=cwd, check=True)
    git(["config", "user.email", email], cwd=cwd, check=True)


def git_init_repo(cwd, branch="main"):
    git(["init", "-b", branch], cwd=cwd, check=True)
    git(["config", "user.name", "Git User"], cwd=cwd, check=True)
    git(["config", "user.email", "git@example.com"], cwd=cwd, check=True)
