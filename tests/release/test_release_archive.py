"""Tests for scripts/package-release.sh and the release workflow packaging.

GitHub release assets download as mode 0644, so raw binaries are not runnable
until chmod +x. The workflow now ships each binary inside a .tar.gz that
carries the executable bit; these tests check that contract.
"""
import hashlib
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "package-release.sh"
WORKFLOW = ROOT / ".github" / "workflows" / "release.yml"
CI = ROOT / ".github" / "workflows" / "ci.yml"
README = ROOT / "README.md"
BUILDING = ROOT / "docs" / "BUILDING.md"


class PackageReleaseTests(unittest.TestCase):
    def _run_script(self, tmp, tag="macos-arm64"):
        staging = Path(tmp) / "staging"
        staging.mkdir()
        payload = b"#!/bin/sh\necho ok\n"
        # A raw download-like mode: 0644, no exec bit.
        for name in ("alpha-macos-arm64", "beta-macos-arm64"):
            p = staging / name
            p.write_bytes(payload)
            os.chmod(p, 0o644)
        r = subprocess.run(
            ["bash", str(SCRIPT), tag],
            cwd=tmp,
            capture_output=True,
            text=True,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return staging, Path(tmp) / "archives"

    def test_archives_extract_with_exec_bit_and_run(self):
        with tempfile.TemporaryDirectory() as tmp:
            _, archives = self._run_script(tmp)
            for name in ("alpha-macos-arm64", "beta-macos-arm64"):
                tar = archives / f"{name}.tar.gz"
                self.assertTrue(tar.is_file(), f"missing {tar}")
                out = Path(tmp) / f"out-{name}"
                out.mkdir()
                subprocess.run(
                    ["tar", "-xzf", str(tar), "-C", str(out)],
                    check=True,
                )
                extracted = out / name
                self.assertTrue(extracted.is_file())
                self.assertTrue(os.access(extracted, os.X_OK), "exec bit lost in archive")
                self.assertEqual(extracted.read_bytes(), b"#!/bin/sh\necho ok\n")

    def test_archives_have_one_member_no_appledouble(self):
        with tempfile.TemporaryDirectory() as tmp:
            _, archives = self._run_script(tmp)
            for name in ("alpha-macos-arm64", "beta-macos-arm64"):
                tar = archives / f"{name}.tar.gz"
                with tarfile.open(tar) as tf:
                    members = tf.getnames()
                self.assertEqual(members, [name], f"{tar} has extra members: {members}")
                self.assertFalse(any(m.startswith("._") for m in members))

    def test_checksum_file_covers_every_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            _, archives = self._run_script(tmp)
            sums = Path(tmp) / "SHA256SUMS-macos-arm64.txt"
            lines = [l for l in sums.read_text().splitlines() if l.strip()]
            self.assertEqual(len(lines), 2)
            by_name = {}
            for line in lines:
                digest, path = re.split(r"\s+", line.strip(), maxsplit=1)
                by_name[Path(path).name] = digest
            for tar in archives.iterdir():
                want = hashlib.sha256(tar.read_bytes()).hexdigest()
                self.assertEqual(by_name.get(tar.name), want)


class ReleaseWorkflowContractTests(unittest.TestCase):
    def test_workflow_packages_and_uploads_archives(self):
        text = WORKFLOW.read_text()
        self.assertEqual(text.count("bash scripts/package-release.sh"), 2)
        self.assertIn('gh release upload "$TAG" archives/* "SHA256SUMS-linux-x86_64.txt"', text)
        self.assertIn('gh release upload "$TAG" archives/* "SHA256SUMS-macos-arm64.txt"', text)
        # Raw, unarchived binaries must not be attached to the release.
        active = [l for l in text.splitlines() if not l.lstrip().startswith("#")]
        self.assertFalse(
            any("gh release upload" in l and "staging/*" in l for l in active),
            "workflow still uploads raw staging binaries",
        )

    def test_workflow_writes_combined_checksums(self):
        text = WORKFLOW.read_text()
        self.assertIn("combined-checksums:", text)
        self.assertIn('gh release upload "$TAG" SHA256SUMS.txt', text)

    def test_release_workflow_fails_on_missing_expected_projects(self):
        text = WORKFLOW.read_text()
        self.assertEqual(text.count("scripts/release_projects.py expected"), 2)
        self.assertEqual(text.count("was not built on"), 2)
        self.assertIn("scripts/release-matrix.json", text)
        self.assertIn("scripts/render-release-notes.py", text)
        self.assertIn("if: always()", text)

    def test_ci_build_and_test_are_blocking(self):
        text = CI.read_text()
        self.assertNotIn("continue-on-error", text)
        self.assertNotIn("best effort", text.lower())
        self.assertIn("release-consistency:", text)
        self.assertIn("scripts/check-release-consistency.py", text)

    def test_release_matrix_matches_repo(self):
        r = subprocess.run(
            [sys.executable, str(ROOT / "scripts" / "release_projects.py"), "check"],
            cwd=ROOT, capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_readme_repository_consistency(self):
        r = subprocess.run(
            [sys.executable, str(ROOT / "scripts" / "check-release-consistency.py")],
            cwd=ROOT, capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_download_docs_show_extract_and_chmod(self):
        for doc in (README, BUILDING):
            text = doc.read_text()
            self.assertIn("chmod +x", text, f"{doc} is missing the chmod +x step")
            self.assertIn("tar -xzf", text, f"{doc} should extract the .tar.gz asset")
            self.assertIn(".tar.gz", text)


if __name__ == "__main__":
    unittest.main()
