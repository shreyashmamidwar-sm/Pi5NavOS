#!/usr/bin/env python3
"""Host verification tests for NAVIMG1 + RSA-2048 CIOS Montgomery math.

Verifies:
1. Real 2048-bit RSA keygen, signing, and verification (matches tools/sign_navimg.py).
2. Rejection of tampered kernel payload, tampered header/ARB, wrong key,
   replayed older ARB version, truncated header, and payload length mismatch.
3. Exact mathematical equivalence of the CIOS Montgomery multiplication loop
   used in security/rsa2048.c against Python pow(sig, 65537, n).
"""
from __future__ import annotations

import hashlib
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import sign_navimg as sn  # noqa: E402


def _cios_mont_mul(a: list[int], b: list[int], n: list[int], n0inv: int) -> list[int]:
    """Exact mirror of mont_mul() in security/rsa2048.c (64 x 32-bit LE limbs)."""
    limbs = 64
    t = [0] * (limbs + 2)
    mask32 = 0xFFFFFFFF
    for i in range(limbs):
        carry = 0
        for j in range(limbs):
            s = a[j] * b[i] + t[j] + carry
            t[j] = s & mask32
            carry = s >> 32
        top = t[limbs] + carry
        t[limbs] = top & mask32
        t[limbs + 1] = top >> 32

        m = (t[0] * n0inv) & mask32
        c2 = (m * n[0] + t[0]) >> 32
        for j in range(1, limbs):
            s = m * n[j] + t[j] + c2
            t[j - 1] = s & mask32
            c2 = s >> 32
        s_top = t[limbs] + c2
        t[limbs - 1] = s_top & mask32
        t[limbs] = t[limbs + 1] + (s_top >> 32)
        t[limbs + 1] = 0

    diff = [0] * limbs
    borrow = 0
    for i in range(limbs):
        d = t[i] - n[i] - borrow
        diff[i] = d & mask32
        borrow = 1 if d < 0 else 0
    return diff if (t[limbs] != 0 or borrow == 0) else t[:limbs]


def _be_to_le_limbs(b: bytes) -> list[int]:
    return [int.from_bytes(b[i : i + 4], "big") for i in range(252, -4, -4)]


def _le_limbs_to_be(limbs: list[int]) -> bytes:
    return b"".join(x.to_bytes(4, "big") for x in reversed(limbs))


def main() -> int:
    priv, pub = sn.generate_rsa2048_keypair()
    priv2, pub2 = sn.generate_rsa2048_keypair()

    payload = b"Pi5NavOS-fake-kernel-image-" * 64
    signed = sn.build_navimg(priv, payload, sn.IMG_TYPES["kernel"], arb_ver=5)

    # 1. Valid verify
    ok, msg, meta = sn.verify_navimg(pub, signed, min_arb_ver=5)
    assert ok and meta["arb_ver"] == 5, f"expected valid pass, got {ok} {msg}"

    # 2. Tampered payload byte
    bad_payload = bytearray(signed)
    bad_payload[-1] ^= 0x01
    ok, _, _ = sn.verify_navimg(pub, bytes(bad_payload), min_arb_ver=5)
    assert not ok, "tampered payload must fail"

    # 3. Tampered header ARB version (even upward!)
    bad_hdr = bytearray(signed)
    struct.pack_into("<I", bad_hdr, 16, 6)
    ok, _, _ = sn.verify_navimg(pub, bytes(bad_hdr), min_arb_ver=5)
    assert not ok, "tampered header must fail"

    # 4. Tampered signature byte
    bad_sig = bytearray(signed)
    bad_sig[40] ^= 0x80
    ok, _, _ = sn.verify_navimg(pub, bytes(bad_sig), min_arb_ver=5)
    assert not ok, "tampered signature must fail"

    # 5. Replayed old valid image (ARB 5 < min 6)
    ok, msg, _ = sn.verify_navimg(pub, signed, min_arb_ver=6)
    assert not ok and "anti-rollback" in msg, f"expected rollback reject, got {msg}"

    # 6. Wrong public key
    ok, _, _ = sn.verify_navimg(pub2, signed, min_arb_ver=5)
    assert not ok, "wrong key must fail"

    # 7. Truncated image & extra trailing byte
    ok, _, _ = sn.verify_navimg(pub, signed[:100], min_arb_ver=0)
    assert not ok, "truncated header must fail"
    ok, _, _ = sn.verify_navimg(pub, signed + b"\x00", min_arb_ver=0)
    assert not ok, "trailing byte must fail"

    # 8. Exact CIOS Montgomery equivalence with security/rsa2048.c
    n_limbs = _be_to_le_limbs(bytes.fromhex(pub["n_be_hex"]))
    r2_limbs = _be_to_le_limbs(bytes.fromhex(pub["r2_be_hex"]))
    n0inv = pub["n0inv"]
    sig_limbs = _be_to_le_limbs(signed[32:288])
    one = [1] + [0] * 63
    xr = _cios_mont_mul(sig_limbs, r2_limbs, n_limbs, n0inv)
    acc = xr[:]
    for _ in range(16):
        acc = _cios_mont_mul(acc, acc, n_limbs, n0inv)
    acc = _cios_mont_mul(acc, xr, n_limbs, n0inv)
    acc = _cios_mont_mul(acc, one, n_limbs, n0inv)
    em_actual = _le_limbs_to_be(acc)
    digest = hashlib.sha256(signed[:32] + payload).digest()
    em_expect = sn.emsa_pkcs1_v1_5_sha256(digest, 256)
    assert em_actual == em_expect, "CIOS Montgomery RSA-2048 mismatch!"

    print("PASS test_navimg: valid + 6 attack rejections + CIOS Montgomery RSA-2048 exact match")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
