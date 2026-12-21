#!/usr/bin/env python3
"""Master host test & static audit runner for Pi5NavOS."""
from __future__ import annotations

import pathlib
import py_compile
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def check_nmea_sample() -> None:
    sample = "GNGGA,123519,4807.0380,N,01131.0000,E,1,08,0.9,545.4,M,46.9,M,,"
    xor_val = 0
    for ch in sample.encode("ascii"):
        xor_val ^= ch
    c_src = (ROOT / "drivers/gnss/nmea_uart.c").read_text(encoding="utf-8")
    m = re.search(r'\$GNGGA,[^"]+\*([0-9A-Fa-f]{2})', c_src)
    assert m is not None, "Could not find sample NMEA string in nmea_uart.c"
    got = m.group(1).upper()
    expect = f"{xor_val:02X}"
    assert got == expect, f"NMEA checksum mismatch in nmea_uart.c: has *{got}, expected *{expect}"
    print(f"PASS nmea_checksum: ${sample}*{expect} matches drivers/gnss/nmea_uart.c")


def check_static_c_includes() -> None:
    missing = []
    inc_dir = ROOT / "include"
    pat = re.compile(r'^\s*#include\s+"([^"]+)"', re.M)
    for src in list(ROOT.rglob("*.c")) + list(ROOT.rglob("*.h")):
        txt = src.read_text(encoding="utf-8")
        for inc in pat.findall(txt):
            if not (inc_dir / inc).is_file() and not (src.parent / inc).is_file():
                missing.append((str(src.relative_to(ROOT)), inc))
        # Ensure balanced braces/parens isn't wildly broken (simple quick check)
        if src.suffix == ".c":
            stripped = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
            stripped = re.sub(r"//.*", "", stripped)
            stripped = re.sub(r'"(?:\\.|[^"\\])*"', '""', stripped)
            stripped = re.sub(r"'(?:\\.|[^'\\])*'", "''", stripped)
            if stripped.count("{") != stripped.count("}"):
                raise AssertionError(f"Unbalanced braces in {src.relative_to(ROOT)}")
            if stripped.count("(") != stripped.count(")"):
                raise AssertionError(f"Unbalanced parens in {src.relative_to(ROOT)}")
    if missing:
        raise AssertionError(f"Missing local headers: {missing}")
    print("PASS static_c_audit: all local #includes resolved & brace/paren balance clean")


def main() -> int:
    # 1. Bytecode syntax check all Python tools & tests
    for py in sorted((ROOT / "tools").glob("*.py")) + sorted((ROOT / "tests").glob("*.py")):
        py_compile.compile(str(py), doraise=True)
    print("PASS py_compile: all Python tools and tests compile cleanly")

    # 2. Static C header & delimiter check + NMEA XOR checksum check
    check_static_c_includes()
    check_nmea_sample()

    # 3. Verify firmware blob governance schema + full static secret/security scan
    rc = subprocess.call([sys.executable, str(ROOT / "tools/verify_blobs.py"), "--inventory", str(ROOT / "governance/firmware_inventory.json")])
    if rc != 0:
        return rc
    rc = subprocess.call([sys.executable, str(ROOT / "tools/security_scan.py")])
    if rc != 0:
        return rc

    # 4. Run crypto, power-fail, USB fuzz, campus map pack, navigation, RT reliability & robot nav suites
    for script in ("test_navimg.py", "sim_powerfail.py", "fuzz_usb_desc.py", "test_map_pack.py", "test_navigation.py", "test_rt_reliability.py", "test_robot_nav.py"):
        rc = subprocess.call([sys.executable, str(ROOT / "tests" / script)])
        if rc != 0:
            return rc

    print("\nALL HOST VERIFICATION SUITES PASSED.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
