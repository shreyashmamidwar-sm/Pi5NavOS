#!/usr/bin/env python3
"""NAVIMG1 signed container generator & verifier for Pi5NavOS (Track A).

Uses standard RSA-2048 (e=65537) + PKCS#1 v1.5 + SHA-256 so images match
the exact mathematical format verified by security/rsa2048.c and security/boot_verify.c.

WARNING: Built-in Python keygen uses Miller-Rabin + secrets.randbelow for DEV/TEST
vectors only. Production signing MUST use an air-gapped FIPS 140-3 HSM (PKCS#11)
or OpenSSL inside an offline signing ceremony.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import pathlib
import secrets
import struct
import sys

MAGIC = b"NAVIMG1\x00"  # 8 bytes
HEADER_FMT = "<8sIIIIQ256s"  # magic(8), header_ver(4), img_type(4), arb_ver(4), flags(4), payload_len(8), sig(256)
HEADER_SIZE = struct.calcsize(HEADER_FMT)  # 288 bytes
assert HEADER_SIZE == 288

IMG_TYPES = {
    "kernel": 1,
    "map": 2,
    "config": 3,
}

# RFC 8017 Section 9.2 DigestInfo prefix for SHA-256 (19 bytes)
DIGEST_INFO_SHA256 = bytes.fromhex("3031300d060960864801650304020105000420")
E_PUB = 65537


def _is_probable_prime(n: int, rounds: int = 40) -> bool:
    if n < 2:
        return False
    small_primes = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53)
    for p in small_primes:
        if n == p:
            return True
        if n % p == 0:
            return False
    d = n - 1
    s = 0
    while (d & 1) == 0:
        d >>= 1
        s += 1
    for _ in range(rounds):
        a = secrets.randbelow(n - 3) + 2
        x = pow(a, d, n)
        if x == 1 or x == n - 1:
            continue
        for _ in range(s - 1):
            x = (x * x) % n
            if x == n - 1:
                break
        else:
            return False
    return True


def _gen_prime(bits: int) -> int:
    while True:
        cand = secrets.randbits(bits) | (1 << (bits - 1)) | (1 << (bits - 2)) | 1
        if (cand % E_PUB) != 1 and _is_probable_prime(cand):
            return cand


def generate_rsa2048_keypair() -> tuple[dict, dict]:
    while True:
        p = _gen_prime(1024)
        q = _gen_prime(1024)
        if p == q:
            continue
        n = p * q
        if n.bit_length() != 2048:
            continue
        phi = (p - 1) * (q - 1)
        if math.gcd(E_PUB, phi) == 1:
            d = pow(E_PUB, -1, phi)
            break
    n_bytes = n.to_bytes(256, "big")
    n_inv = (-pow(n, -1, 1 << 32)) & 0xFFFFFFFF
    r2 = (1 << 4096) % n
    priv = {"n": n.to_bytes(256, "big").hex(), "e": E_PUB, "d": d.to_bytes(256, "big").hex()}
    pub = {
        "alg": "RSA-2048-PKCS1v15-SHA256",
        "e": E_PUB,
        "n_be_hex": n_bytes.hex(),
        "n0inv": n_inv,
        "r2_be_hex": r2.to_bytes(256, "big").hex(),
        "dev_only": True,
    }
    return priv, pub


def emsa_pkcs1_v1_5_sha256(msg_hash: bytes, k: int = 256) -> bytes:
    t = DIGEST_INFO_SHA256 + msg_hash
    if k < len(t) + 11:
        raise ValueError("key too short")
    ps = b"\xff" * (k - len(t) - 3)
    return b"\x00\x01" + ps + b"\x00" + t


def rsa_sign_bytes(priv: dict, signed_header_prefix: bytes, payload: bytes) -> bytes:
    h = hashlib.sha256(signed_header_prefix + payload).digest()
    em = emsa_pkcs1_v1_5_sha256(h, 256)
    n = int(priv["n"], 16)
    d = int(priv["d"], 16)
    sig_int = pow(int.from_bytes(em, "big"), d, n)
    return sig_int.to_bytes(256, "big")


def rsa_verify_bytes(pub: dict, signed_header_prefix: bytes, payload: bytes, sig: bytes) -> bool:
    if len(sig) != 256:
        return False
    n = int(pub["n_be_hex"], 16)
    e = int(pub["e"])
    s = int.from_bytes(sig, "big")
    if s >= n:
        return False
    em_actual = pow(s, e, n).to_bytes(256, "big")
    h = hashlib.sha256(signed_header_prefix + payload).digest()
    em_expect = emsa_pkcs1_v1_5_sha256(h, 256)
    return secrets.compare_digest(em_actual, em_expect)


def build_navimg(priv: dict, payload: bytes, img_type: int, arb_ver: int, flags: int = 0) -> bytes:
    prefix = struct.pack("<8sIIIIQ", MAGIC, 1, img_type, arb_ver, flags, len(payload))
    sig = rsa_sign_bytes(priv, prefix, payload)
    return prefix + sig + payload


def verify_navimg(pub: dict, blob: bytes, min_arb_ver: int) -> tuple[bool, str, dict]:
    if len(blob) < HEADER_SIZE:
        return False, "truncated header", {}
    magic, hdr_ver, img_type, arb_ver, flags, payload_len, sig = struct.unpack(HEADER_FMT, blob[:HEADER_SIZE])
    if magic != MAGIC:
        return False, "bad magic", {}
    if hdr_ver != 1:
        return False, f"unsupported header version {hdr_ver}", {}
    if img_type not in IMG_TYPES.values():
        return False, f"invalid image type {img_type}", {}
    if len(blob) != HEADER_SIZE + payload_len:
        return False, "payload length mismatch", {}
    if arb_ver < min_arb_ver:
        return False, f"anti-rollback violation: {arb_ver} < {min_arb_ver}", {}
    prefix = blob[:32]
    payload = blob[HEADER_SIZE:]
    if not rsa_verify_bytes(pub, prefix, payload, sig):
        return False, "RSA-2048 signature verification failed", {}
    return True, "OK", {"img_type": img_type, "arb_ver": arb_ver, "flags": flags, "payload_len": payload_len}


def emit_c_header(pub: dict, out_path: pathlib.Path) -> None:
    """Emit public key modulus as C header for embedding in Pi5NavOS."""
    n_bytes = bytes.fromhex(pub["n_be_hex"])
    r2_bytes = bytes.fromhex(pub["r2_be_hex"])
    def fmt_arr(b: bytes) -> str:
        # Little-endian 32-bit limbs matching security/rsa2048.c
        limbs = [int.from_bytes(b[i:i+4], "big") for i in range(252, -4, -4)]
        lines = []
        for i in range(0, len(limbs), 4):
            lines.append("    " + ", ".join(f"0x{x:08X}u" for x in limbs[i:i+4]) + ",")
        return "\n".join(lines)
    content = (
        "/* AUTO-GENERATED DEV/TEST KEY HEADER - REPLACE WITH HSM PROD KEY BEFORE FUSING */\n"
        "#pragma once\n"
        "#include \"crypto.h\"\n\n"
        "static const rsa2048_pubkey_t NAVIMG_ROOT_PUBKEY = {\n"
        "    .n = {\n" + fmt_arr(n_bytes) + "\n    },\n"
        "    .r2 = {\n" + fmt_arr(r2_bytes) + "\n    },\n"
        f"    .n0inv = 0x{pub['n0inv']:08X}u,\n"
        "};\n"
    )
    out_path.write_text(content, encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description="Sign/verify Pi5NavOS NAVIMG1 images")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_kg = sub.add_parser("keygen")
    p_kg.add_argument("--priv", type=pathlib.Path, required=True)
    p_kg.add_argument("--pub", type=pathlib.Path, required=True)
    p_kg.add_argument("--c-header", type=pathlib.Path, default=None)
    p_kg.add_argument("--force", action="store_true", help="Allow overwriting existing key files")

    p_s = sub.add_parser("sign")
    p_s.add_argument("--priv", type=pathlib.Path, required=True)
    p_s.add_argument("--in", dest="inp", type=pathlib.Path, required=True)
    p_s.add_argument("--out", type=pathlib.Path, required=True)
    p_s.add_argument("--version", type=int, required=True)
    p_s.add_argument("--type", choices=sorted(IMG_TYPES), default="kernel")

    p_v = sub.add_parser("verify")
    p_v.add_argument("--pub", type=pathlib.Path, required=True)
    p_v.add_argument("--in", dest="inp", type=pathlib.Path, required=True)
    p_v.add_argument("--min-version", type=int, default=0)

    args = ap.parse_args()
    if args.cmd == "keygen":
        if args.priv.exists() and not args.force:
            print(f"ERROR: refusing to overwrite existing private key {args.priv} (use --force)", file=sys.stderr)
            return 1
        priv, pub = generate_rsa2048_keypair()
        args.priv.write_text(json.dumps(priv, indent=2), encoding="utf-8")
        try:
            os.chmod(args.priv, 0o600)
        except OSError:
            pass
        args.pub.write_text(json.dumps(pub, indent=2), encoding="utf-8")
        if args.c_header:
            emit_c_header(pub, args.c_header)
        print(f"Generated DEV RSA-2048 keypair: {args.priv} (mode 0600 requested), {args.pub}")
        return 0
    if args.cmd == "sign":
        if args.version < 0:
            print("ERROR: --version must be non-negative", file=sys.stderr)
            return 1
        priv = json.loads(args.priv.read_text(encoding="utf-8"))
        blob = build_navimg(priv, args.inp.read_bytes(), IMG_TYPES[args.type], args.version)
        args.out.write_bytes(blob)
        print(f"Signed {args.inp} -> {args.out} ({len(blob)} bytes, arb_ver={args.version})")
        return 0
    if args.cmd == "verify":
        pub = json.loads(args.pub.read_text(encoding="utf-8"))
        ok, msg, meta = verify_navimg(pub, args.inp.read_bytes(), args.min_version)
        if not ok:
            print(f"FAIL: {msg}", file=sys.stderr)
            return 1
        print(f"PASS: {msg} {meta}")
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
