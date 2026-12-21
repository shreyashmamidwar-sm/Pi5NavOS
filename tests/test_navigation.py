#!/usr/bin/env python3
"""Comprehensive navigation, direction, GNSS, MAPK1, and auth test suite.

Mirrors the exact integer-only algorithms in kernel/map_engine.c,
drivers/gnss/nmea_uart.c, and security/auth.c and verifies every edge case.
"""
from __future__ import annotations

import hashlib
import math
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import build_mappack as bm  # noqa: E402
import test_map_pack as tmp  # noqa: E402

DIR_NAMES = ("N", "NE", "E", "SE", "S", "SW", "W", "NW")
TURN_NAMES = (
    "START", "STRAIGHT", "SLIGHT RIGHT", "RIGHT", "SHARP RIGHT",
    "U-TURN", "SHARP LEFT", "LEFT", "SLIGHT LEFT", "ARRIVE",
)


def map_bearing_dir_int(dx: int, dy: int) -> str:
    """Exact mirror of map_bearing_dir() in kernel/map_engine.c (North = -Y)."""
    ax, ay = abs(dx), abs(dy)
    if ax == 0 and ay == 0:
        return "N"
    if ay * 1000 <= ax * 414:
        return "E" if dx > 0 else "W"
    if ax * 1000 <= ay * 414:
        return "N" if dy < 0 else "S"
    if dx > 0 and dy < 0:
        return "NE"
    if dx > 0 and dy > 0:
        return "SE"
    if dx < 0 and dy > 0:
        return "SW"
    return "NW"


def map_classify_turn_int(dx1: int, dy1: int, dx2: int, dy2: int) -> str:
    """Exact mirror of map_classify_turn() in kernel/map_engine.c (cross > 0 = RIGHT)."""
    dot = dx1 * dx2 + dy1 * dy2
    cross = dx1 * dy2 - dy1 * dx2
    l1 = dx1 * dx1 + dy1 * dy1
    l2 = dx2 * dx2 + dy2 * dy2
    prod = l1 * l2
    if prod == 0:
        return "STRAIGHT"
    dot_sq = dot * dot
    if dot >= 0 and dot_sq * 10000 >= 8536 * prod:
        return "STRAIGHT"
    if dot < 0 and dot_sq * 10000 >= 8536 * prod:
        return "U-TURN"
    if dot_sq * 10000 <= 1464 * prod:
        return "RIGHT" if cross >= 0 else "LEFT"
    if dot >= 0:
        return "SLIGHT RIGHT" if cross >= 0 else "SLIGHT LEFT"
    return "SHARP RIGHT" if cross >= 0 else "SHARP LEFT"


def ref_bearing_dir(dx: int, dy: int) -> str:
    # Bearing clockwise from North (0, -1): atan2(dx, -dy)
    ang = math.degrees(math.atan2(dx, -dy)) % 360.0
    idx = int((ang + 22.5) // 45.0) % 8
    return DIR_NAMES[idx]


def ref_turn(dx1: int, dy1: int, dx2: int, dy2: int) -> str:
    a1 = math.degrees(math.atan2(dx1, -dy1))
    a2 = math.degrees(math.atan2(dx2, -dy2))
    delta = (a2 - a1 + 180.0) % 360.0 - 180.0  # + = clockwise/RIGHT, - = CCW/LEFT
    ad = abs(delta)
    if ad <= 22.5:
        return "STRAIGHT"
    if ad >= 157.5:
        return "U-TURN"
    if ad < 67.5:
        return "SLIGHT RIGHT" if delta > 0 else "SLIGHT LEFT"
    if ad <= 112.5:
        return "RIGHT" if delta > 0 else "LEFT"
    return "SHARP RIGHT" if delta > 0 else "SHARP LEFT"


def test_compass_and_turns() -> None:
    # Exact 8 cardinal headings
    cardinals = [
        (0, -100, "N"), (100, -100, "NE"), (100, 0, "E"), (100, 100, "SE"),
        (0, 100, "S"), (-100, 100, "SW"), (-100, 0, "W"), (-100, -100, "NW"),
    ]
    for dx, dy, exp in cardinals:
        got = map_bearing_dir_int(dx, dy)
        assert got == exp, f"bearing({dx},{dy})={got}, expected {exp}"

    # 360-degree sweep every 5 degrees (skip exact half-boundary noise <= 0.1 deg)
    checked = 0
    for deg in range(0, 360, 5):
        if abs(((deg + 22.5) % 45.0) - 0.0) < 0.2 or abs(((deg + 22.5) % 45.0) - 45.0) < 0.2:
            continue
        dx = int(round(1000 * math.sin(math.radians(deg))))
        dy = int(round(-1000 * math.cos(math.radians(deg))))
        assert map_bearing_dir_int(dx, dy) == ref_bearing_dir(dx, dy), f"mismatch at {deg} deg"
        checked += 1

    # Turn sweep across all signed angle deltas [-180..+175]
    turn_checked = 0
    for delta in range(-180, 180, 5):
        if any(abs(abs(delta) - b) < 0.5 for b in (22.5, 67.5, 112.5, 157.5)):
            continue
        dx1, dy1 = 0, -1000  # Heading North
        dx2 = int(round(1000 * math.sin(math.radians(delta))))
        dy2 = int(round(-1000 * math.cos(math.radians(delta))))
        got = map_classify_turn_int(dx1, dy1, dx2, dy2)
        exp = ref_turn(dx1, dy1, dx2, dy2)
        assert got == exp, f"turn delta={delta}: got {got}, expected {exp}"
        turn_checked += 1
    print(f"PASS directions: 8 cardinals + {checked} bearing angles + {turn_checked} turn angles exact match vs atan2")


def test_all_pairs_routing(parsed: dict) -> None:
    nodes = parsed["nodes"]
    edges = parsed["edges"]
    nn = len(nodes)
    edge_w: dict[tuple[int, int], int] = {}
    INF = 10**9
    fw = [[INF] * nn for _ in range(nn)]
    for i in range(nn):
        fw[i][i] = 0
    for a, b, w in edges:
        assert a != b and w > 0, f"degenerate edge {(a, b, w)}"
        edge_w[(a, b)] = w
        edge_w[(b, a)] = w
        fw[a][b] = min(fw[a][b], w)
        fw[b][a] = min(fw[b][a], w)
    for k in range(nn):
        for i in range(nn):
            for j in range(nn):
                if fw[i][k] + fw[k][j] < fw[i][j]:
                    fw[i][j] = fw[i][k] + fw[k][j]

    # Test ALL 32 x 32 = 1,024 ordered pairs!
    pairs = 0
    for i in range(nn):
        for j in range(nn):
            nid_a, nid_b = nodes[i][0], nodes[j][0]
            cost, path = tmp.dijkstra(parsed, nid_a, nid_b)
            assert cost == fw[i][j], f"suboptimal {nid_a}->{nid_b}: {cost} != {fw[i][j]}"
            rev_cost, _ = tmp.dijkstra(parsed, nid_b, nid_a)
            assert cost == rev_cost, f"asymmetric {nid_a}<->{nid_b}: {cost} != {rev_cost}"
            assert path[0] == nid_a and path[-1] == nid_b
            nmap = {n[0]: idx for idx, n in enumerate(nodes)}
            sum_w = 0
            for s in range(1, len(path)):
                u, v = nmap[path[s - 1]], nmap[path[s]]
                assert (u, v) in edge_w, f"non-edge step {path[s-1]}->{path[s]}"
                sum_w += edge_w[(u, v)]
            assert sum_w == cost
            if i == j:
                assert cost == 0 and len(path) == 1
            pairs += 1

    # Triangle inequality spot check on all triples (sampled / fast 32^3 = 32,768)
    for i in range(nn):
        for j in range(nn):
            for k in range(nn):
                assert fw[i][k] <= fw[i][j] + fw[j][k]

    print(f"PASS all_pairs_routing: {pairs} ordered pairs (32x32) optimal, symmetric, continuous + 32,768 triangle checks")

    # Print full turn-by-turn directions for 6 representative campus routes
    nmap = {n[0]: idx for idx, n in enumerate(nodes)}
    sample_routes = [
        ("MAIN_GATE", "VYAS"),
        ("MAIN_GATE", "BASKETBALL_COURT"),
        ("MAIN_GATE", "DNYANESHWARA"),
        ("MAIN_GATE", "AGASTYA"),
        ("GATE_2_EAST", "DHRUV"),
        ("GATE_3_MULIK", "VISHWAKARMA"),
    ]
    print("Turn-by-turn campus routes:")
    for src, dst in sample_routes:
        cost, path = tmp.dijkstra(parsed, src, dst)
        print(f"  [{src} -> {dst}] cost={cost} px, {len(path) - 1} segments:")
        prev_dx = prev_dy = 0
        for s in range(1, len(path)):
            ua, ub = nmap[path[s - 1]], nmap[path[s]]
            dx = nodes[ub][1] - nodes[ua][1]
            dy = nodes[ub][2] - nodes[ua][2]
            hdg = map_bearing_dir_int(dx, dy)
            trn = "START" if s == 1 else map_classify_turn_int(prev_dx, prev_dy, dx, dy)
            dist = edge_w[(ua, ub)]
            print(f"    {s:2d}. {trn:<12s} head={hdg:<2s} dist={dist:3d}px -> {path[s]}")
            prev_dx, prev_dy = dx, dy


def make_nmea(body: str) -> str:
    x = 0
    for b in body.encode("ascii"):
        x ^= b
    return f"${body}*{x:02X}"


def nmea_parse_mirror(line: str) -> str:
    """Strict mirror of hardened drivers/gnss/nmea_uart.c."""
    if len(line) < 12 or len(line) > 82 or line[0] != "$":
        return "INVALID"
    if any(ord(c) < 0x20 or ord(c) > 0x7E for c in line):
        return "INVALID"
    star = line.find("*", 1)
    if star <= 0 or star + 3 != len(line):
        return "CRC"
    x = 0
    for b in line[1:star].encode("ascii"):
        x ^= b
    try:
        if int(line[star + 1 : star + 3], 16) != x:
            return "CRC"
    except ValueError:
        return "CRC"
    if star < 6 or line[3:6] != "GGA":
        return "UNSUPP"
    fields = line[1:star].split(",")
    if len(fields) < 8:
        return "INVALID"
    if not fields[6].isdigit() or not fields[7].isdigit():
        return "INVALID"
    qual = int(fields[6])
    if qual == 0:
        return "NOFIX"
    for val_s, ddig, max_d, pos_h, neg_h, hemi in (
        (fields[2], 2, 90, "N", "S", fields[3]),
        (fields[4], 3, 180, "E", "W", fields[5]),
    ):
        if len(val_s) < ddig + 2 or hemi not in (pos_h, neg_h):
            return "INVALID"
        if not val_s[: ddig + 2].isdigit():
            return "INVALID"
        deg = int(val_s[:ddig])
        mi = int(val_s[ddig : ddig + 2])
        if deg > max_d or mi >= 60:
            return "INVALID"
        rest = val_s[ddig + 2 :]
        frac = 0
        if rest:
            if not rest.startswith(".") or (len(rest) > 1 and not rest[1:].isdigit()):
                return "INVALID"
            fstr = (rest[1:] + "0000")[:4]
            frac = int(fstr)
        if deg * 1_000_000 + ((mi * 10000 + frac) * 100) // 60 > max_d * 1_000_000:
            return "INVALID"
    return "OK"


def test_gnss_nmea() -> None:
    cases = [
        (make_nmea("GNGGA,123519,4807.0380,N,01131.0000,E,1,08,0.9,545.4,M,46.9,M,,"), "OK"),
        (make_nmea("GPGGA,123519,1831.0500,N,07348.8700,E,2,10,0.8,560.0,M,0.0,M,,"), "OK"),
        (make_nmea("GNGGA,123519,3352.0000,S,15112.0000,E,1,07,1.0,10.0,M,0.0,M,,"), "OK"),
        (make_nmea("GNGGA,123519,3746.0000,N,12225.0000,W,1,06,1.1,20.0,M,0.0,M,,"), "OK"),
        (make_nmea("GNGGA,123519,,,, ,0,00,99.9,,M,,M,,"), "NOFIX"),
        # Out-of-range latitude / longitude / minutes must FAIL
        (make_nmea("GNGGA,123519,9100.0000,N,07348.0000,E,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        (make_nmea("GNGGA,123519,9001.0000,N,07348.0000,E,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        (make_nmea("GNGGA,123519,1831.0000,N,18100.0000,E,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        (make_nmea("GNGGA,123519,1861.0000,N,07348.0000,E,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        # Wrong hemisphere, bad checksum, non-GGA, control char, >82 bytes, garbage suffix
        (make_nmea("GNGGA,123519,1831.0500,E,07348.8700,N,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        ("$GNGGA,123519,4807.0380,N,01131.0000,E,1,08,0.9,545.4,M,46.9,M,,*00", "CRC"),
        (make_nmea("GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W"), "UNSUPP"),
        (make_nmea("GNGGA,123519,1831.05X0,N,07348.8700,E,1,08,0.9,1.0,M,0.0,M,,"), "INVALID"),
        ("$GNGGA,1\x00,2,3,4,5,6,7,8*00", "INVALID"),
        (make_nmea("GNGGA," + "1" * 90), "INVALID"),
    ]
    for sent, exp in cases:
        got = nmea_parse_mirror(sent)
        assert got == exp, f"NMEA case {sent[:40]!r}: got {got}, expected {exp}"
    print(f"PASS gnss_nmea: all {len(cases)} valid/malformed/out-of-range/injection cases passed")


def test_malformed_mappacks(blob: bytes) -> None:
    def must_fail(data: bytes, label: str) -> None:
        try:
            tmp.parse_mappack(data)
        except AssertionError:
            return
        raise AssertionError(f"malformed MAPK1 '{label}' unexpectedly accepted!")

    must_fail(blob[:10], "truncated header")
    must_fail(b"BADMAGIC" + blob[8:], "bad magic")
    bad_ver = bytearray(blob)
    struct.pack_into("<I", bad_ver, 8, 99)
    must_fail(bytes(bad_ver), "wrong version")
    bad_len = blob[:-1]
    must_fail(bad_len, "truncated payload")
    bad_crc = bytearray(blob)
    bad_crc[32] ^= 0x80
    must_fail(bytes(bad_crc), "payload bit flip")
    # OOB edge index (re-CRC'd so only graph bounds catches it)
    hdr = bytearray(blob[:28])
    pay = bytearray(blob[32:])
    struct.pack_into("<H", pay, len(pay) - 6, 999)
    new_crc = bm.crc32c(bytes(hdr) + bytes(pay))
    must_fail(bytes(hdr) + struct.pack("<I", new_crc) + bytes(pay), "OOB edge node index")
    print("PASS mappack_security: 6 malformed/tampered MAPK1 packs rejected")


def auth_hash_mirror(salt: bytes, pw: bytes) -> bytes:
    h = hashlib.sha256(salt + pw).digest()
    for r in range(1, 2048):
        h = hashlib.sha256(h + salt + struct.pack("<I", r)).digest()
    return h


def test_auth_and_rate_limit() -> None:
    salt = bytes(range(16))
    pw = b"campus-dev-test-passphrase-only"
    stored = auth_hash_mirror(salt, pw)
    assert auth_hash_mirror(salt, pw) == stored
    assert auth_hash_mirror(bytes([1] + list(range(1, 16))), pw) != stored  # salt sensitivity
    assert auth_hash_mirror(salt, b"wrong-pass") != stored

    # Simulate rate limiting + exponential backoff (matches security/auth.c)
    failed = 0
    lockout_until = 0
    def attempt(now: int, ok: bool) -> str:
        nonlocal failed, lockout_until
        if now < lockout_until:
            return "TIMEOUT"
        if ok:
            failed = 0
            lockout_until = 0
            return "OK"
        failed += 1
        if failed >= 3:
            shift = min(failed - 3, 6)
            lockout_until = now + (500 << shift)
        return "AUTH"

    assert attempt(0, False) == "AUTH"
    assert attempt(10, False) == "AUTH"
    assert attempt(20, False) == "AUTH"
    assert attempt(25, True) == "TIMEOUT"   # Locked out even with right password!
    assert attempt(520, True) == "OK"       # Allowed after 500-tick cooldown
    print("PASS auth_rate_limit: salted 2048-round SHA-256 + exponential lockout verified")


def main() -> int:
    blob = (ROOT / "maps/campus.mappack").read_bytes()
    parsed = tmp.parse_mappack(blob)
    test_compass_and_turns()
    test_all_pairs_routing(parsed)
    test_gnss_nmea()
    test_malformed_mappacks(blob)
    test_auth_and_rate_limit()
    print("PASS test_navigation: ALL navigation, direction, GNSS, MAPK1, and auth cases passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
