#!/usr/bin/env python3
"""Python-zipfile baseline for the cpip benchmark.

Does the same work as `cpip install`: open the wheel with zipfile, parse
RECORD, extract every file, verify its SHA-256 against RECORD, write files to
the target and update a JSON manifest.

Usage: python3 baseline_install.py <wheel> <target>
"""
import base64
import hashlib
import json
import os
import sys
import zipfile


def b64d(s):
    return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


def install(wheel, target):
    os.makedirs(target, exist_ok=True)
    manifest_path = os.path.join(target, "cpip-manifest.json")
    manifest = {"schema": 1, "packages": {}}
    if os.path.exists(manifest_path):
        with open(manifest_path) as f:
            manifest = json.load(f)
    files, hashes = [], {}
    meta = {}
    with zipfile.ZipFile(wheel) as z:
        names = set(z.namelist())
        meta_name, rec_name = None, None
        for n in names:
            if n.endswith("/METADATA"):
                meta_name = n
            elif n.endswith("/RECORD"):
                rec_name = n
        if meta_name is None or rec_name is None:
            raise SystemExit("not a wheel")
        for line in z.read(meta_name).decode().splitlines():
            if ":" in line:
                k, v = line.split(":", 1)
                meta[k.strip()] = v.strip()
        rows = z.read(rec_name).decode().splitlines()
        for row in rows:
            if not row.strip():
                continue
            parts = row.split(",")
            path = parts[0]
            if len(parts) < 2 or not parts[1].startswith("sha256="):
                continue
            digest = parts[1][7:]
            data = z.read(path)
            if hashlib.sha256(data).digest() != b64d(digest):
                raise SystemExit("hash mismatch: " + path)
            full = os.path.join(target, path)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as f:
                f.write(data)
            files.append(path)
            hashes[path] = hashlib.sha256(data).hexdigest()
    key = meta.get("Name", "unknown").lower().replace("-", "_")
    manifest.setdefault("packages", {})[key] = {
        "name": meta.get("Name", "unknown"),
        "version": meta.get("Version", "0"),
        "files": files,
        "sha256": hashes,
    }
    with open(manifest_path, "w") as f:
        json.dump(manifest, f, indent=1)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    install(sys.argv[1], sys.argv[2])
