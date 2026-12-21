#!/usr/bin/env python3
"""Verify firmware-blob governance inventory (governance/firmware_inventory.json).

Checks schema completeness, licence/redistribution fields, SHA-256 format, and
(optionally with --strict for production builds) fails closed if any blob
remains UNVERIFIED or lacks a pinned SHA-256 digest.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import sys

HEX64 = re.compile(r"^[0-9a-f]{64}$")


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_inventory(inv_path: pathlib.Path, blobs_dir: pathlib.Path | None, strict: bool, track_a_only: bool) -> int:
    data = json.loads(inv_path.read_text(encoding="utf-8"))
    policy = data.get("policy", {})
    req_fields = policy.get("required_fields", [])
    blobs = data.get("blobs", [])
    if not blobs:
        print("ERROR: firmware inventory contains zero blobs", file=sys.stderr)
        return 1

    errors = 0
    warnings = 0
    for entry in blobs:
        bid = entry.get("id", "<missing-id>")
        track = entry.get("track", "")
        if track_a_only and track == "B-only":
            continue

        for field in req_fields:
            if field not in entry or not str(entry[field]).strip():
                print(f"ERROR [{bid}]: missing required field '{field}'", file=sys.stderr)
                errors += 1

        digest = str(entry.get("sha256", "")).lower()
        status = str(entry.get("verify_status", ""))
        if digest == "unverified" or status == "UNVERIFIED":
            msg = f"[{bid}] {entry.get('filename')}: UNVERIFIED / unpinned hash"
            if strict:
                print(f"ERROR {msg} (strict prod mode fails closed)", file=sys.stderr)
                errors += 1
            else:
                print(f"WARN  {msg}")
                warnings += 1
        elif not HEX64.match(digest):
            print(f"ERROR [{bid}]: invalid sha256 digest '{digest}'", file=sys.stderr)
            errors += 1
        elif blobs_dir is not None:
            fp = blobs_dir / entry["filename"]
            if not fp.is_file():
                msg = f"[{bid}]: blob file not found at {fp}"
                if strict:
                    print(f"ERROR {msg}", file=sys.stderr)
                    errors += 1
                else:
                    print(f"WARN  {msg}")
                    warnings += 1
            else:
                actual = sha256_file(fp)
                if actual != digest:
                    print(f"ERROR [{bid}]: SHA-256 mismatch! expected={digest} actual={actual}", file=sys.stderr)
                    errors += 1
                else:
                    print(f"OK    [{bid}]: SHA-256 verified ({actual[:16]}...)")

    print(f"Governance check complete: {len(blobs)} entries, {errors} error(s), {warnings} warning(s).")
    return 1 if errors else 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify firmware blob governance manifest")
    ap.add_argument("--inventory", type=pathlib.Path, default=pathlib.Path("governance/firmware_inventory.json"))
    ap.add_argument("--blobs-dir", type=pathlib.Path, default=None)
    ap.add_argument("--strict", action="store_true", help="Fail closed on UNVERIFIED entries (production CI)")
    ap.add_argument("--track-a", action="store_true", help="Only evaluate Track A / A+B blobs")
    args = ap.parse_args()
    return verify_inventory(args.inventory, args.blobs_dir, args.strict, args.track_a)


if __name__ == "__main__":
    raise SystemExit(main())
