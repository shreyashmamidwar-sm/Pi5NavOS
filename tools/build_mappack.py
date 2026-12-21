#!/usr/bin/env python3
"""Compile maps/campus_layout.json into:
  1. maps/campus.mappack  (CRC32C-verified binary MAPK1 format for Track A/B)
  2. include/campus_map_data.h (embedded RO C array for RAM-loaded Track A fallback)

Binary layout (MAPK1, little-endian):
  Header (32 bytes):
    magic[8]      = "MAPK1\\0\\0\\0"
    version       = 1 (u32)
    world_w       = source image width (u16)
    world_h       = source image height (u16)
    num_roads     = u16
    num_features  = u16
    num_nodes     = u16
    num_edges     = u16
    payload_len   = u32
    crc32c        = Castagnoli CRC32C over header[0..28] + payload
  Payload:
    roads[]    (each: width u16, npts u16, npts * (x u16, y u16))
    features[] (each: kind u8, shape u8, verified u8, pad u8, x u16, y u16, w u16, h u16, id[24], label[28])
    nodes[]    (each: id[24], x u16, y u16)
    edges[]    (each: u16 a, u16 b, u16 weight)
"""
from __future__ import annotations

import argparse
import json
import math
import pathlib
import struct

MAGIC = b"MAPK1\x00\x00\x00"
KIND_MAP = {"building": 1, "lawn": 2, "sports": 3, "parking": 4, "water": 5, "gate": 6}
SHAPE_MAP = {"rect": 1, "circle": 2, "poly": 3}


def crc32c(data: bytes) -> int:
    c = 0xFFFFFFFF
    for b in data:
        c ^= b
        for _ in range(8):
            mask = -(c & 1) & 0xFFFFFFFF
            c = ((c >> 1) ^ (0x82F63B78 & mask)) & 0xFFFFFFFF
    return c ^ 0xFFFFFFFF


def _fixed_str(s: str, n: int) -> bytes:
    raw = s.encode("ascii", errors="replace")[: n - 1]
    return raw.ljust(n, b"\x00")


def _feature_bbox(feat: dict) -> tuple[int, int, int, int]:
    if feat["shape"] == "poly":
        xs = [p[0] for p in feat["pts"]]
        ys = [p[1] for p in feat["pts"]]
        return min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)
    return int(feat["x"]), int(feat["y"]), int(feat["w"]), int(feat["h"])


def compile_mappack(src_json: pathlib.Path, out_bin: pathlib.Path, out_hdr: pathlib.Path | None) -> dict:
    data = json.loads(src_json.read_text(encoding="utf-8"))
    meta = data["source_image"]
    roads = data["roads"]
    features = data["features"]
    nodes = data["routing_nodes"]
    edges = data["routing_edges"]

    node_idx = {n["id"]: i for i, n in enumerate(nodes)}
    if len(node_idx) != len(nodes):
        raise ValueError("Duplicate routing node ID")

    payload = bytearray()
    for r in roads:
        pts = r["pts"]
        payload += struct.pack("<HH", int(r["width"]), len(pts))
        for x, y in pts:
            payload += struct.pack("<HH", int(x), int(y))

    for f in features:
        x, y, w, h = _feature_bbox(f)
        payload += struct.pack(
            "<BBBBHHHH24s28s",
            KIND_MAP[f["kind"]],
            SHAPE_MAP[f["shape"]],
            1 if f.get("label_verified", False) else 0,
            0,
            x, y, w, h,
            _fixed_str(f["id"], 24),
            _fixed_str(f["label"], 28),
        )

    for n in nodes:
        payload += struct.pack("<24sHH", _fixed_str(n["id"], 24), int(n["x"]), int(n["y"]))

    for a_id, b_id in edges:
        if a_id not in node_idx or b_id not in node_idx:
            raise ValueError(f"Unknown node in edge ({a_id}, {b_id})")
        ia, ib = node_idx[a_id], node_idx[b_id]
        ax, ay = nodes[ia]["x"], nodes[ia]["y"]
        bx, by = nodes[ib]["x"], nodes[ib]["y"]
        w = max(1, int(round(math.hypot(bx - ax, by - ay))))
        payload += struct.pack("<HHH", ia, ib, w)

    # Header (32 bytes before CRC + 4 bytes CRC = 36 bytes)
    hdr_prefix = struct.pack(
        "<8sIHHHHHHI",
        MAGIC,
        1,
        int(meta["width_px"]),
        int(meta["height_px"]),
        len(roads),
        len(features),
        len(nodes),
        len(edges),
        len(payload),
    )
    # Wait: assert exact header size (8 + 4 + 2*6 + 4 = 28 -> pad 4 or adjust struct)
    assert len(hdr_prefix) == 28, len(hdr_prefix)
    crc = crc32c(hdr_prefix + bytes(payload))
    blob = hdr_prefix + struct.pack("<I", crc) + bytes(payload)
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_bin.write_bytes(blob)

    if out_hdr is not None:
        lines = [
            "/* AUTO-GENERATED FROM maps/campus_layout.json - DO NOT EDIT BY HAND */",
            "/* Mapping geometry only (MIT-WPU Pune layout); georeference=UNVERIFIED */",
            "#pragma once",
            "#include \"types.h\"",
            "",
            f"#define CAMPUS_MAPPACK_SIZE {len(blob)}u",
            f"/* CRC32C = 0x{crc:08X} */",
            "static const uint8_t CAMPUS_MAPPACK_DATA[CAMPUS_MAPPACK_SIZE] = {",
        ]
        for i in range(0, len(blob), 12):
            chunk = ", ".join(f"0x{b:02X}u" for b in blob[i : i + 12])
            lines.append(f"    {chunk},")
        lines.append("};")
        out_hdr.parent.mkdir(parents=True, exist_ok=True)
        out_hdr.write_text("\n".join(lines) + "\n", encoding="utf-8")

    return {
        "bytes": len(blob),
        "crc32c": f"0x{crc:08X}",
        "roads": len(roads),
        "features": len(features),
        "nodes": len(nodes),
        "edges": len(edges),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Build CRC32C-verified MAPK1 campus map pack")
    ap.add_argument("--src", type=pathlib.Path, default=pathlib.Path("maps/campus_layout.json"))
    ap.add_argument("--out-bin", type=pathlib.Path, default=pathlib.Path("maps/campus.mappack"))
    ap.add_argument("--out-hdr", type=pathlib.Path, default=pathlib.Path("include/campus_map_data.h"))
    args = ap.parse_args()
    info = compile_mappack(args.src, args.out_bin, args.out_hdr)
    print(f"Built {args.out_bin} & {args.out_hdr}: {info}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
