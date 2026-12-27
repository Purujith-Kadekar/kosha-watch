#!/usr/bin/env python3
"""Verifies that every file of this firmware tree is present and unmodified after unzipping (SHA-256 per file).
   python3 tools/verify_manifest.py          -> prints MISSING / CHANGED files, exit code 1 if anything is wrong."""
import hashlib, os, sys
root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
man = os.path.join(root, "MANIFEST.sha256")
if not os.path.exists(man): print("MANIFEST.sha256 not found"); sys.exit(2)
missing, changed, n = [], [], 0
for line in open(man, encoding="utf-8"):
    line = line.rstrip("\n")
    if not line: continue
    digest, path = line.split("  ", 1); n += 1
    p = os.path.join(root, path)
    if not os.path.isfile(p): missing.append(path); continue
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""): h.update(chunk)
    if h.hexdigest() != digest: changed.append(path)
print(f"checked {n} files: {len(missing)} missing, {len(changed)} changed")
for m in missing[:50]: print("  MISSING", m)
for c in changed[:50]: print("  CHANGED", c)
sys.exit(1 if missing or changed else 0)
