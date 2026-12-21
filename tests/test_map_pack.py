#!/usr/bin/env python3
"""Verify MIT-WPU campus layout MAPK1 binary map pack, CRC32C, and offline routing graph."""
from __future__ import annotations

import heapq
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_mappack as bm  # noqa: E402


def parse_mappack(blob: bytes) -> dict:
    assert len(blob) >= 32
    magic, ver, ww, wh, nr, nf, nn, ne, pay_len, stored_crc = struct.unpack("<8sIHHHHHHII", blob[:32])
    assert magic == bm.MAGIC
    assert ver == 1
    assert pay_len == len(blob) - 32
    calc_crc = bm.crc32c(blob[:28] + blob[32:])
    assert calc_crc == stored_crc, f"CRC mismatch: calc={calc_crc:#x} stored={stored_crc:#x}"

    pos = 32
    roads = []
    for _ in range(nr):
        w, npts = struct.unpack_from("<HH", blob, pos)
        pos += 4
        pts = [struct.unpack_from("<HH", blob, pos + 4 * i) for i in range(npts)]
        pos += 4 * npts
        roads.append((w, pts))

    feats = []
    for _ in range(nf):
        kind, shape, verif, _pad, x, y, w, h, fid, lbl = struct.unpack_from("<BBBBHHHH24s28s", blob, pos)
        pos += 64
        feats.append({
            "kind": kind,
            "shape": shape,
            "verified": verif,
            "bbox": (x, y, w, h),
            "id": fid.split(b"\x00", 1)[0].decode("ascii"),
            "label": lbl.split(b"\x00", 1)[0].decode("ascii"),
        })

    nodes = []
    for _ in range(nn):
        nid, x, y = struct.unpack_from("<24sHH", blob, pos)
        pos += 28
        nodes.append((nid.split(b"\x00", 1)[0].decode("ascii"), x, y))

    edges = []
    for _ in range(ne):
        a, b, w = struct.unpack_from("<HHH", blob, pos)
        pos += 6
        assert a < nn and b < nn
        edges.append((a, b, w))

    assert pos == len(blob)
    return {"world": (ww, wh), "roads": roads, "features": feats, "nodes": nodes, "edges": edges, "crc": stored_crc}


def dijkstra(parsed: dict, src_id: str, dst_id: str) -> tuple[int, list[str]]:
    nmap = {n[0]: i for i, n in enumerate(parsed["nodes"])}
    src, dst = nmap[src_id], nmap[dst_id]
    adj: dict[int, list[tuple[int, int]]] = {i: [] for i in range(len(parsed["nodes"]))}
    for a, b, w in parsed["edges"]:
        adj[a].append((b, w))
        adj[b].append((a, w))
    dist = {src: 0}
    prev: dict[int, int] = {}
    pq = [(0, src)]
    while pq:
        d, u = heapq.heappop(pq)
        if d != dist.get(u, 10**9):
            continue
        if u == dst:
            break
        for v, w in adj[u]:
            nd = d + w
            if nd < dist.get(v, 10**9):
                dist[v] = nd
                prev[v] = u
                heapq.heappush(pq, (nd, v))
    assert dst in dist, f"unreachable: {src_id} -> {dst_id}"
    path = []
    cur = dst
    while True:
        path.append(parsed["nodes"][cur][0])
        if cur == src:
            break
        cur = prev[cur]
    path.reverse()
    return dist[dst], path


def main() -> int:
    src = ROOT / "maps/campus_layout.json"
    mappack = ROOT / "maps/campus.mappack"
    hdr = ROOT / "include/campus_map_data.h"
    assert mappack.is_file() and hdr.is_file()
    blob = mappack.read_bytes()

    parsed = parse_mappack(blob)

    # Confirm tamper fails CRC32C
    bad = bytearray(blob)
    bad[40] ^= 0x01
    try:
        parse_mappack(bytes(bad))
    except AssertionError:
        pass
    else:
        raise AssertionError("Tampered mappack unexpectedly passed CRC32C!")

    # Confirm header byte count matches binary pack
    hdr_txt = hdr.read_text(encoding="utf-8")
    assert f"CAMPUS_MAPPACK_SIZE {len(blob)}u" in hdr_txt
    assert f"CRC32C = 0x{parsed['crc']:08X}" in hdr_txt

    # Confirm full graph connectivity from MAIN_GATE
    for node_id, _, _ in parsed["nodes"]:
        cost, path = dijkstra(parsed, "MAIN_GATE", node_id)
        assert cost >= 0 and path[0] == "MAIN_GATE" and path[-1] == node_id

    c1, p1 = dijkstra(parsed, "MAIN_GATE", "VYAS")
    c2, p2 = dijkstra(parsed, "MAIN_GATE", "BASKETBALL_COURT")
    c3, p3 = dijkstra(parsed, "GATE_2_EAST", "DNYANESHWARA")
    print(f"PASS test_map_pack: {len(blob)}B CRC=0x{parsed['crc']:08X} all {len(parsed['nodes'])} nodes connected")
    print(f"  MAIN_GATE -> VYAS (cost={c1}): {' -> '.join(p1)}")
    print(f"  MAIN_GATE -> BASKETBALL_COURT (cost={c2}): {' -> '.join(p2)}")
    print(f"  GATE_2_EAST -> DNYANESHWARA (cost={c3}): {' -> '.join(p3)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
