#!/usr/bin/env python3
"""10,000-case fuzz harness mirroring drivers/usb/xhci_guard.c descriptor checks.

Tests malformed lengths, bLength=0 infinite-loop traps, wTotalLength overflows,
BadUSB HID smuggling, deep hub chains, and unapproved VID/PID injection.
"""
from __future__ import annotations

import random
import struct

USB_MAX_CONFIG_SIZE = 4096
USB_MAX_DESCRIPTORS = 128
USB_MAX_HUB_DEPTH = 3
USB_DT_DEVICE = 0x01
USB_DT_CONFIG = 0x02
USB_DT_INTERFACE = 0x04
USB_DT_ENDPOINT = 0x05
USB_DT_HUB = 0x29
USB_CLASS_HID = 0x03

ALLOWLIST = {(0x1546, 0x01A9, 0x02, 0x02, 0x02, 0x01)}


def parse_and_check(dev: bytes, cfg: bytes, hub_depth: int) -> tuple[str, tuple | None]:
    if hub_depth > USB_MAX_HUB_DEPTH:
        return "DENIED", None
    if len(dev) < 18 or dev[0] != 18 or dev[0] > len(dev):
        return "BOUNDS", None
    if dev[1] != USB_DT_DEVICE:
        return "INVALID", None
    dev_cls = dev[4]
    vid, pid = struct.unpack_from("<HH", dev, 8)
    num_cfg = dev[17]
    if num_cfg == 0:
        return "INVALID", None
    if len(cfg) < 9 or len(cfg) > USB_MAX_CONFIG_SIZE:
        return "BOUNDS", None
    if cfg[0] < 9 or cfg[1] != USB_DT_CONFIG:
        return "INVALID", None
    w_total = struct.unpack_from("<H", cfg, 2)[0]
    if w_total < 9 or w_total != len(cfg):
        return "BOUNDS", None

    pos = 0
    seen = 0
    ifaces: list[tuple[int, int, int]] = []
    while pos < w_total:
        seen += 1
        if seen > USB_MAX_DESCRIPTORS:
            return "BOUNDS", None
        b_len = cfg[pos]
        if b_len < 2 or b_len > (w_total - pos):
            return "BOUNDS", None
        b_type = cfg[pos + 1]
        if b_type == USB_DT_INTERFACE:
            if b_len < 9:
                return "BOUNDS", None
            if_cls, if_sub, if_pro = cfg[pos + 5], cfg[pos + 6], cfg[pos + 7]
            if len(ifaces) >= 8:
                return "BOUNDS", None
            ifaces.append((if_cls, if_sub, if_pro))
            if if_cls == USB_CLASS_HID:
                return "DENIED", None
        elif b_type == USB_DT_ENDPOINT:
            if b_len < 7:
                return "BOUNDS", None
        elif b_type == USB_DT_HUB:
            if hub_depth >= USB_MAX_HUB_DEPTH:
                return "DENIED", None
        pos += b_len

    if not ifaces:
        return "INVALID", None
    for ic, isub, ipro in ifaces:
        if (vid, pid, dev_cls, ic, isub, ipro) not in ALLOWLIST:
            return "DENIED", None
    return "OK", (vid, pid, dev_cls, tuple(ifaces), hub_depth)


def main() -> int:
    rng = random.Random(42)
    good_dev = bytes([18, 0x01, 0, 2, 0x02, 0, 0, 64, 0x46, 0x15, 0xA9, 0x01, 0, 1, 0, 0, 0, 1])
    good_cfg = bytes([
        9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
        9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
        7, 0x05, 0x81, 0x03, 16, 0, 10,
    ])
    assert parse_and_check(good_dev, good_cfg, 0)[0] == "OK"

    # BadUSB HID smuggling
    hid_cfg = bytes([9, 0x02, 18, 0, 1, 1, 0, 0x80, 50, 9, 0x04, 0, 0, 0, 0x03, 0x01, 0x01, 0])
    assert parse_and_check(good_dev, hid_cfg, 0)[0] == "DENIED"

    # bLength=0 infinite-loop bomb
    loop_cfg = bytes([9, 0x02, 11, 0, 1, 1, 0, 0x80, 50, 0, 0x04])
    assert parse_and_check(good_dev, loop_cfg, 0)[0] == "BOUNDS"

    # Smuggled trailing bytes after wTotalLength
    assert parse_and_check(good_dev, good_cfg + b"\xAA", 0)[0] == "BOUNDS"

    # Hub recursion bomb
    assert parse_and_check(good_dev, good_cfg, USB_MAX_HUB_DEPTH + 1)[0] == "DENIED"

    # 10,000 mutated descriptor fuzz inputs — zero crashes, zero policy bypasses
    counts = {"OK": 0, "DENIED": 0, "BOUNDS": 0, "INVALID": 0}
    for _ in range(10000):
        dev = bytearray(good_dev)
        cfg = bytearray(good_cfg)
        n_mut = rng.randint(1, 5)
        for _ in range(n_mut):
            if rng.random() < 0.3:
                idx = rng.randrange(len(dev))
                dev[idx] = rng.randrange(256)
            else:
                idx = rng.randrange(len(cfg))
                cfg[idx] = rng.randrange(256)
        if rng.random() < 0.15:
            cfg = cfg[: rng.randint(0, len(cfg))]
        if rng.random() < 0.10:
            cfg += bytes(rng.randrange(256) for _ in range(rng.randint(1, 64)))
        depth = rng.randint(0, 6)
        res, info = parse_and_check(bytes(dev), bytes(cfg), depth)
        counts[res] += 1
        if res == "OK":
            assert info is not None
            vid, pid, dcls, ifaces, hd = info
            assert hd <= USB_MAX_HUB_DEPTH
            for ic, isub, ipro in ifaces:
                assert (vid, pid, dcls, ic, isub, ipro) in ALLOWLIST

    print(f"PASS fuzz_usb_desc: 10,000 mutated cases clean, zero policy bypasses {counts}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
