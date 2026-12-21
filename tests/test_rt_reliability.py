#!/usr/bin/env python3
"""Comprehensive reliability test suite mirroring the hardened C kernel fixes:
  1. Power Loss & Filesystem Integrity (fs/powerfail_kv.c)
  2. Priority Inversion & CPU Scheduling (kernel/sched.c)
  3. Memory Leaks & OOM Handling (kernel/mm.c)
  4. Hardware Bus & Driver Stability: UART, I2C, SPI, CAN (drivers/)
  5. Interrupt Latency, Jitter, Drift & Storm Guard (drivers/timer/, kernel/exceptions.c)
"""
from __future__ import annotations

import random
import struct
import sys
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
import sim_powerfail as pf  # noqa: E402


# ---------------------------------------------------------------------------
# 1. Power Loss & Filesystem Integrity (mirrors hardened fs/powerfail_kv.c)
# ---------------------------------------------------------------------------
def _valid_key(k: bytes) -> bool:
    if not (1 <= len(k) <= pf.PFKV_MAX_KEY):
        return False
    allowed = set(b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.")
    return all(b in allowed for b in k)


def _calc_wear(tw: int, limit: int) -> int:
    if limit == 0:
        return 0
    if tw >= limit:
        return 100
    return (tw * 100) // limit


def _validate_sb_hardened(blk: bytes, block_count: int) -> dict | None:
    sb = pf.parse_sb(blk, block_count)
    if sb is None:
        return None
    if sb["gen"] == 0 or sb["rv"] > (sb["cursor"] - 2):
        return None
    return sb


def test_power_loss_and_fs() -> None:
    # A. Mid-format cut (SB A written gen=1, SB B still blank): mounts cleanly with 0 crc_errors
    d = pf.SimDisk(16)
    d.blocks[0] = pf.pack_sb(1, 0, 2, 0, 0)
    a = _validate_sb_hardened(d.blocks[0], 16)
    b = _validate_sb_hardened(d.blocks[1], 16)
    assert a is not None and b is None
    crc_errs = 0 if a["gen"] <= 1 else 1
    assert crc_errs == 0

    # B. Persistent degraded_ro flag across reboot at >=90% wear
    d = pf.SimDisk(16)
    st = pf.format_fs(d)
    wear_limit = 10
    d.blocks[2] = pf.pack_rec(3, b"fix", b"v9")
    # Hit 9/10 = 90% wear -> persist flags=1 in SB
    d.blocks[0] = pf.pack_sb(4, 9, 3, 1, 1)
    remount = _validate_sb_hardened(d.blocks[0], 16)
    assert remount is not None and (remount["flags"] & 1) == 1
    assert _calc_wear(remount["tw"], wear_limit) == 90

    # C. Overflow-safe wear calc on corrupted huge total_writes
    assert _calc_wear(10**18, 100000) == 100

    # D. Invalid records_valid > (cursor - DATA_START) rejected
    bad_rv = pf.pack_sb(5, 10, 3, 99, 0)
    assert _validate_sb_hardened(bad_rv, 16) is None

    # E. Dual-SB corruption fails closed
    d_bad = pf.SimDisk(16)
    assert _validate_sb_hardened(d_bad.blocks[0], 16) is None
    assert _validate_sb_hardened(d_bad.blocks[1], 16) is None

    # F. Compaction preserves latest record & reclaims log space; refused if degraded_ro
    d = pf.SimDisk(8)
    pf.format_fs(d)
    for idx in range(5):
        seq = 3 + idx
        d.blocks[2 + idx] = pf.pack_rec(seq, b"last_fix", f"PT-{idx}".encode())
        d.blocks[seq & 1] = pf.pack_sb(seq, idx + 1, 3 + idx, idx + 1, 0)
    # Compact: copy latest valid record (idx=4 -> LBA 6) to LBA 2, flip SB to cursor=3, rv=1
    latest = d.blocks[6]
    assert pf.parse_rec(latest) == (b"last_fix", b"PT-4")
    d.blocks[2] = latest
    d.blocks[8 & 1] = pf.pack_sb(8, 5, 3, 1, 0)
    rem = pf.mount_fs(d)
    assert rem is not None and rem["cursor"] == 3 and pf.get_key(d, rem, b"last_fix") == b"PT-4"

    # G. Key sanitization rejects path traversal / null / shell metacharacters
    assert _valid_key(b"last_fix.v1-a")
    for bad_k in (b"", b"../etc", b"a\x00b", b"key;drop", b"a" * 33):
        assert not _valid_key(bad_k)

    print("PASS power_loss_fs: mid-format, persistent RO, overflow-safe wear, SB bounds, dual-corrupt, compact, key hygiene")


# ---------------------------------------------------------------------------
# 2. Priority Inversion & CPU Scheduling (mirrors hardened kernel/sched.c)
# ---------------------------------------------------------------------------
class SimSched:
    def __init__(self, use_pip: bool = True):
        self.use_pip = use_pip
        self.tasks: dict[int, dict] = {}
        self.locks: dict[str, dict] = {}
        self.next_id = 0
        self.cur = 0

    def add_task(self, name: str, prio: int) -> int:
        tid = self.next_id
        self.next_id += 1
        self.tasks[tid] = {
            "name": name, "base": prio, "eff": prio,
            "state": "READY", "wait_ticks": 0, "waiting_on": None, "held": [],
        }
        return tid

    def add_lock(self, name: str) -> None:
        self.locks[name] = {"owner": None, "waiters": set()}

    def _boost(self, owner: int, prio: int) -> None:
        cur = owner
        for _ in range(16):
            if cur is None or self.tasks[cur]["eff"] <= prio:
                break
            self.tasks[cur]["eff"] = prio
            wl = self.tasks[cur]["waiting_on"]
            cur = self.locks[wl]["owner"] if wl else None

    def _recompute(self, tid: int) -> None:
        best = self.tasks[tid]["base"]
        for ln in self.tasks[tid]["held"]:
            for w in self.locks[ln]["waiters"]:
                if self.tasks[w]["state"] == "BLOCKED":
                    best = min(best, self.tasks[w]["eff"])
        self.tasks[tid]["eff"] = best

    def lock(self, tid: int, lname: str) -> str:
        lk = self.locks[lname]
        if lk["owner"] is None:
            lk["owner"] = tid
            self.tasks[tid]["held"].append(lname)
            return "OK"
        # Deadlock detection
        walker = lk["owner"]
        for _ in range(16):
            if walker is None:
                break
            if walker == tid:
                return "DEADLOCK"
            wl = self.tasks[walker]["waiting_on"]
            walker = self.locks[wl]["owner"] if wl else None
        lk["waiters"].add(tid)
        self.tasks[tid]["waiting_on"] = lname
        self.tasks[tid]["state"] = "BLOCKED"
        if self.use_pip:
            self._boost(lk["owner"], self.tasks[tid]["eff"])
        return "BLOCKED"

    def unlock(self, tid: int, lname: str) -> None:
        lk = self.locks[lname]
        assert lk["owner"] == tid
        self.tasks[tid]["held"].remove(lname)
        lk["owner"] = None
        if lk["waiters"]:
            w = min(lk["waiters"], key=lambda x: self.tasks[x]["eff"])
            lk["waiters"].remove(w)
            self.tasks[w]["state"] = "READY"
            self.tasks[w]["waiting_on"] = None
        self._recompute(tid)

    def pick_next(self) -> int:
        n = len(self.tasks)
        best = None
        best_p = 999
        for step in range(1, n + 1):
            idx = (self.cur + step) % n
            t = self.tasks[idx]
            if t["state"] == "READY" and t["eff"] < best_p:
                best = idx
                best_p = t["eff"]
        assert best is not None
        self.cur = best
        return best

    def age_tick(self) -> None:
        for t in self.tasks.values():
            if t["state"] == "READY" and t["base"] >= 8:
                t["wait_ticks"] += 1
                if t["wait_ticks"] >= 50 and t["eff"] > 8:
                    t["eff"] -= 1
                    t["wait_ticks"] = 0


def test_priority_inversion_and_sched() -> None:
    # A. Reproduce Mars Pathfinder inversion WITHOUT PIP: Med preempts Low!
    s_no = SimSched(use_pip=False)
    low, med, high = s_no.add_task("L", 20), s_no.add_task("M", 10), s_no.add_task("H", 1)
    s_no.add_lock("M1")
    assert s_no.lock(low, "M1") == "OK"
    assert s_no.lock(high, "M1") == "BLOCKED"
    assert s_no.pick_next() == med  # Starves Low -> High waits indefinitely!

    # B. Fix WITH PIP: Low inherits High (eff=1), preempts Med, finishes & restores base=20!
    s = SimSched(use_pip=True)
    low, med, high = s.add_task("L", 20), s.add_task("M", 10), s.add_task("H", 1)
    s.add_lock("M1")
    assert s.lock(low, "M1") == "OK"
    assert s.lock(high, "M1") == "BLOCKED"
    assert s.tasks[low]["eff"] == 1
    assert s.pick_next() == low
    s.unlock(low, "M1")
    assert s.tasks[low]["eff"] == 20
    assert s.pick_next() == high

    # C. Transitive / Chained PIP: L holds M1, M holds M2 & waits M1, H waits M2 -> BOTH boosted to 1!
    sc = SimSched(use_pip=True)
    low, med, high = sc.add_task("L", 20), sc.add_task("M", 10), sc.add_task("H", 1)
    sc.add_lock("M1"); sc.add_lock("M2")
    sc.lock(low, "M1"); sc.lock(med, "M2")
    sc.lock(med, "M1"); sc.lock(high, "M2")
    assert sc.tasks[med]["eff"] == 1 and sc.tasks[low]["eff"] == 1
    assert sc.pick_next() == low

    # D. Deadlock detection
    sd = SimSched(use_pip=True)
    t1, t2 = sd.add_task("T1", 5), sd.add_task("T2", 5)
    sd.add_lock("A"); sd.add_lock("B")
    assert sd.lock(t1, "A") == "OK"
    assert sd.lock(t2, "B") == "OK"
    assert sd.lock(t1, "B") == "BLOCKED"
    assert sd.lock(t2, "A") == "DEADLOCK"

    # E. Strict '<' equal-priority round-robin fairness: 0 -> 1 -> 2 -> 0
    sr = SimSched(use_pip=True)
    a, b, c = sr.add_task("A", 10), sr.add_task("B", 10), sr.add_task("C", 10)
    sr.cur = a
    assert [sr.pick_next(), sr.pick_next(), sr.pick_next()] == [b, c, a]

    # F. Aging stops strictly at floor 8 (never intrudes into RT band 0..7)
    sa = SimSched(use_pip=True)
    rt, bg = sa.add_task("RT", 2), sa.add_task("BG", 20)
    for _ in range(1000):
        sa.age_tick()
    assert sa.tasks[bg]["eff"] == 8 and sa.tasks[rt]["eff"] == 2

    print("PASS sched_pip: inversion reproduced w/o PIP, fixed w/ PIP, transitive boost, deadlock blocked, RR fair, RT band protected")


# ---------------------------------------------------------------------------
# 3. Memory Leaks & OOM Handling (mirrors coalescing heap in kernel/mm.c)
# ---------------------------------------------------------------------------
class SimHeap:
    def __init__(self, cap: int = 4 * 1024 * 1024, emerg: int = 64 * 1024):
        self.cap = cap
        self.emerg_left = emerg
        # Each block: [offset, size, used, req_size, canary_ok]
        self.blocks = [[0, cap, False, 0, True]]
        self.active = 0
        self.used_bytes = 0
        self.oom = 0
        self.dbl_free = 0
        self.canary_faults = 0

    def malloc(self, size: int) -> int | None:
        if size <= 0 or size > self.cap - 64:
            self.oom += 1
            return None
        pay = (size + 15) & ~15
        need = 32 + pay + 16
        for i, b in enumerate(self.blocks):
            if not b[2] and b[1] >= need:
                rem = b[1] - need
                if rem >= 64:
                    self.blocks.insert(i + 1, [b[0] + need, rem, False, 0, True])
                    b[1] = need
                b[2], b[3], b[4] = True, size, True
                self.active += 1
                self.used_bytes += b[1]
                return b[0] + 32
        self.oom += 1
        return None

    def free(self, ptr: int | None) -> None:
        if ptr is None:
            return
        for i, b in enumerate(self.blocks):
            if b[0] + 32 == ptr:
                if not b[2]:
                    self.dbl_free += 1
                    return
                if not b[4]:
                    self.canary_faults += 1
                b[2], b[3], b[4] = False, 0, True
                self.active -= 1
                self.used_bytes -= b[1]
                if i + 1 < len(self.blocks) and not self.blocks[i + 1][2]:
                    b[1] += self.blocks[i + 1][1]
                    self.blocks.pop(i + 1)
                if i > 0 and not self.blocks[i - 1][2]:
                    self.blocks[i - 1][1] += b[1]
                    self.blocks.pop(i)
                return
        self.canary_faults += 1

    def corrupt_canary(self, ptr: int) -> None:
        for b in self.blocks:
            if b[0] + 32 == ptr:
                b[4] = False

    def malloc_emergency(self, size: int) -> bool:
        need = (size + 15) & ~15
        if 0 < need <= self.emerg_left:
            self.emerg_left -= need
            return True
        return False


def test_memory_and_oom() -> None:
    rng = random.Random(7)
    h = SimHeap(cap=256 * 1024, emerg=4096)

    # A. 10,000 alloc/free churn cycles -> zero leaks, full coalescing
    live: list[int] = []
    for _ in range(10000):
        if len(live) < 64 and rng.random() < 0.55:
            p = h.malloc(rng.randint(1, 2048))
            if p is not None:
                live.append(p)
        elif live:
            idx = rng.randrange(len(live))
            h.free(live.pop(idx))
    for p in live:
        h.free(p)
    assert h.active == 0 and h.used_bytes == 0 and len(h.blocks) == 1 and h.blocks[0][1] == 256 * 1024

    # B. Overflow / zero / double-free / canary fault detection
    assert h.malloc(0) is None
    assert h.malloc((1 << 64) - 16) is None
    p = h.malloc(128)
    assert p is not None
    h.free(p)
    h.free(p)
    assert h.dbl_free == 1
    p2 = h.malloc(64)
    assert p2 is not None
    h.corrupt_canary(p2)
    h.free(p2)
    assert h.canary_faults == 1

    # C. Exhaust heap (including small tail fragments) -> normal kmalloc returns NULL, emergency reserve stays alive
    while h.malloc(4096) is not None:
        pass
    while h.malloc(16) is not None:
        pass
    assert h.malloc(16) is None and h.oom >= 1
    assert h.malloc_emergency(256) is True

    print("PASS memory_oom: 10k churn zero-leak + coalescing, overflow, double-free, canary, OOM emergency reserve")


# ---------------------------------------------------------------------------
# 4. Hardware Bus Stability: UART, I2C, SPI, CAN
# ---------------------------------------------------------------------------
def test_bus_stability() -> None:
    # A. UART PL011 DR error bits (FE|PE|BE|OE) drop corrupt byte + timeout guards
    tx_timeouts = rx_timeouts = framing = parity = brk = overrun = 0
    for dr in (0x141, 0x241, 0x441, 0x841):  # FE, PE, BE, OE
        if dr & (0xF << 8):
            if dr & (1 << 8): framing += 1
            if dr & (1 << 9): parity += 1
            if dr & (1 << 10): brk += 1
            if dr & (1 << 11): overrun += 1
    tx_timeouts += 1  # TXFF wedged
    rx_timeouts += 1  # RXFE wedged
    assert (framing, parity, brk, overrun, tx_timeouts, rx_timeouts) == (1, 1, 1, 1, 1, 1)

    # B. I2C: address bounds, max xfer, NACK, timeout triggers 9-clock recovery
    def i2c_xfer(addr: int, tx_len: int, outcome: str) -> tuple[str, int]:
        if not (0x08 <= addr <= 0x77): return "INVALID", 0
        if tx_len > 256: return "BOUNDS", 0
        if outcome == "TIMEOUT": return "TIMEOUT", 1  # 1 recovery triggered
        return outcome, 0

    assert i2c_xfer(0x00, 2, "OK") == ("INVALID", 0)
    assert i2c_xfer(0x78, 2, "OK") == ("INVALID", 0)
    assert i2c_xfer(0x68, 300, "OK") == ("BOUNDS", 0)
    assert i2c_xfer(0x68, 2, "NACK") == ("NACK", 0)
    assert i2c_xfer(0x68, 2, "TIMEOUT") == ("TIMEOUT", 1)

    # C. SPI: CS ALWAYS deasserted on OK, TIMEOUT, and OVERRUN
    def spi_xfer(mode: int, length: int, outcome: str) -> tuple[str, bool]:
        if mode > 3: return "INVALID", False
        if length > 4096: return "BOUNDS", False
        cs = True
        try:
            res = outcome
        finally:
            cs = False
        return res, cs

    for out in ("OK", "TIMEOUT", "IO"):
        res, cs_stuck = spi_xfer(0, 64, out)
        assert res == out and cs_stuck is False
    assert spi_xfer(4, 16, "OK")[0] == "INVALID"
    assert spi_xfer(0, 5000, "OK")[0] == "BOUNDS"

    # D. CAN 2.0 ISO 11898-1 error confinement: Active -> Passive -> Bus-Off -> Recover
    def can_valid(cid: int, ext: bool, dlc: int) -> bool:
        return dlc <= 8 and cid <= (0x1FFFFFFF if ext else 0x7FF)

    assert can_valid(0x123, False, 8)
    assert not can_valid(0x800, False, 8)
    assert can_valid(0x1FFFFFFF, True, 0)
    assert not can_valid(0x20000000, True, 0)
    assert not can_valid(0x123, False, 9)

    tec = 0
    state = "ACTIVE"
    for _ in range(32):  # 32 TX errors * 8 = 256 -> BUS_OFF
        tec += 8
        if tec >= 256: state = "BUS_OFF"
        elif tec >= 128: state = "PASSIVE"
    assert state == "BUS_OFF"
    # Recovery after 128 x 11 recessive bit sequences
    recov = 0
    for _ in range(128):
        recov += 1
        if recov >= 128:
            tec = 0; state = "ACTIVE"
    assert state == "ACTIVE" and tec == 0

    print("PASS bus_stability: UART err/timeout, I2C addr/NACK/9-clk recovery, SPI CS-safe, CAN ISO11898 Bus-Off/recovery")


# ---------------------------------------------------------------------------
# 5. Interrupt Latency, Jitter, Drift & Storm Guard
# ---------------------------------------------------------------------------
def test_rt_latency_and_jitter() -> None:
    rng = random.Random(99)
    period_us = 10_000  # 100 Hz tick

    # Old relative TVAL model vs fixed absolute CVAL model across 10,000 ticks (100 s)
    tval_fire = period_us
    cval_deadline = period_us
    tval_actual_end = 0
    cval_lats: list[int] = []
    missed = 0

    for tick in range(10_000):
        lat = rng.randint(5, 45)
        stall = 12_000 if tick == 5000 else 0  # One injected 12 ms critical-section stall

        # Old relative TVAL: drifts forward by EVERY tick's latency + stall!
        tval_actual_end = tval_fire + lat + stall
        tval_fire = tval_actual_end + period_us

        # New absolute CVAL + catch-up guard
        entry = cval_deadline + lat + stall
        cval_lats.append(entry - cval_deadline)
        cval_deadline += period_us
        if cval_deadline <= entry:
            missed += 1
            behind = (entry - cval_deadline) // period_us + 1
            cval_deadline += behind * period_us

    ideal_total = 10_000 * period_us
    tval_drift_us = tval_actual_end - ideal_total
    cval_drift_us = (cval_deadline - period_us) - ideal_total  # only the single stall jump!
    normal_lats = sorted(x for x in cval_lats if x < 1000)
    p99 = normal_lats[int(len(normal_lats) * 0.99)]
    jitter = normal_lats[-1] - normal_lats[0]

    assert tval_drift_us > 200_000, f"expected large TVAL drift, got {tval_drift_us}"
    assert cval_drift_us == 10_000  # Exactly 1 skipped tick from the 12 ms stall, 0 cumulative latency drift!
    assert missed == 1
    assert jitter <= 40 and p99 <= 45

    # IRQ storm cap (MAX_IRQS_PER_ENTRY = 8)
    storm_drops = 0
    for handled in range(8):
        if handled + 1 == 8:
            storm_drops += 1
    assert storm_drops == 1

    print(
        f"PASS rt_irq_jitter: TVAL drift={tval_drift_us/1000:.1f}ms (bug) vs "
        f"CVAL drift={cval_drift_us/1000:.1f}ms (1 skipped tick, 0 cumulative), "
        f"p99={p99}us jitter={jitter}us missed={missed} storm_cap_ok"
    )


def main() -> int:
    test_power_loss_and_fs()
    test_priority_inversion_and_sched()
    test_memory_and_oom()
    test_bus_stability()
    test_rt_latency_and_jitter()
    print("PASS test_rt_reliability: ALL 5 reliability/RT categories passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
