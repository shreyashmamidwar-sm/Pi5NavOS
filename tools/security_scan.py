#!/usr/bin/env python3
"""Static security, secret-leak, exposed-file, and unsafe-pattern scanner for Pi5NavOS."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

SECRET_PATS = [
    ("PEM_PRIV_KEY", re.compile(r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----")),
    ("AWS_KEY", re.compile(r"\bAKIA[0-9A-Z]{16}\b")),
    ("GOOGLE_API", re.compile(r"\bAIza[0-9A-Za-z_-]{35}\b")),
    ("GITHUB_TOK", re.compile(r"\bgh[pousr]_[A-Za-z0-9_]{30,}\b")),
    ("OPENAI_KEY", re.compile(r"\bsk-[A-Za-z0-9]{20,}\b")),
    ("JWT", re.compile(r"\beyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\b")),
    (
        "HARDCODED_SECRET",
        re.compile(r"(?i)\b(api[_-]?key|client_secret|password|passwd|auth[_-]?token)\s*[:=]\s*['\"][^'\"]{4,}['\"]"),
    ),
]

SENSITIVE_NAME = re.compile(
    r"(^\.env$|\.env\.|\.pem$|\.key$|\.p12$|\.pfx$|^id_rsa|^id_ed25519|\.sqlite3?$|\.db$|credential|secret|password|token)",
    re.I,
)

UNSAFE_C = re.compile(r"\b(strcpy|strcat|sprintf|vsprintf|gets|scanf|atoi|atol|strtok)\s*\(")
UNSAFE_PY = re.compile(r"\b(eval|exec|pickle\.loads|yaml\.load|shell\s*=\s*True|os\.system)\s*\(")


def scan_repo(root: pathlib.Path) -> tuple[list[tuple[str, str, str]], list[str]]:
    findings: list[tuple[str, str, str]] = []
    notes: list[str] = []

    if not (root / ".git").exists():
        notes.append("No .git directory present (no git commit history to scan yet).")
    if not (root / ".gitignore").is_file():
        findings.append(("MISSING_GITIGNORE", ".gitignore", "Secret-blocking .gitignore missing"))

    for p in sorted(root.rglob("*")):
        if not p.is_file() or "__pycache__" in p.parts:
            continue
        rel = str(p.relative_to(root))
        if p.name != "security_scan.py" and SENSITIVE_NAME.search(p.name):
            findings.append(("EXPOSED_SENSITIVE_FILE", rel, p.name))
        if p.suffix in (".mappack", ".pyc", ".png", ".jpg"):
            continue
        txt = p.read_text(encoding="utf-8", errors="ignore")
        # Skip self-regex definitions inside security_scan.py
        if p.name != "security_scan.py":
            for label, pat in SECRET_PATS:
                for m in pat.finditer(txt):
                    findings.append((label, rel, m.group(0)[:60]))
            if p.suffix in (".c", ".h"):
                for m in UNSAFE_C.finditer(txt):
                    findings.append(("UNSAFE_C_API", rel, m.group(0)))
            if p.suffix == ".py":
                for m in UNSAFE_PY.finditer(txt):
                    findings.append(("UNSAFE_PY_API", rel, m.group(0)))

    # Verify Makefile supports LOCKDOWN=1 and prod target
    mk = (root / "Makefile").read_text(encoding="utf-8")
    if "prod:" not in mk or "LOCKDOWN=1" not in mk:
        findings.append(("MISSING_PROD_LOCKDOWN", "Makefile", "Missing hardened prod target (LOCKDOWN=1)"))

    return findings, notes


def main() -> int:
    findings, notes = scan_repo(ROOT)
    for n in notes:
        print(f"NOTE  {n}")
    if findings:
        for kind, rel, detail in findings:
            print(f"FAIL  [{kind}] {rel}: {detail}", file=sys.stderr)
        print(f"Security scan FAILED: {len(findings)} finding(s).", file=sys.stderr)
        return 1
    print("PASS security_scan: 0 leaked secrets, 0 exposed sensitive files, 0 unsafe C/Python calls, .gitignore & prod lockdown OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
