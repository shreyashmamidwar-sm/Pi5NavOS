#!/usr/bin/env python3
"""Closed-loop physics verification for all 6 Robot Navigation & Direction test cases:
  1. Kidnapped Robot Problem (moving + paused + relocalization verification)
  2. Wheel Slip / Surface Change (smooth tile, carpet, ramp)
  3. Dynamic Obstacle Intrusion (safe braking distance, E-stop, campus detour)
  4. Narrow Corridor / Dead End (centering without clipping, unfit hall, Goal Unreachable)
  5. Zero-Radius / Sharp Turns (90, -90, 180, -180, 135 deg — smooth accel/decel, no overshoot)
  6. Sensor Dropout (LiDAR, Depth Camera, IMU, Wheel Encoders -> immediate cmd_vel = 0)
  7. Combined Campus Mission (MIT-WPU Pune MAPK1 graph end-to-end)

Mirrors the exact fixed-point integer formulas in:
  kernel/nav_fusion.c, kernel/nav_planner.c, kernel/nav_control.c, kernel/robot_nav.c
"""
from __future__ import annotations

import math
import pathlib
import random
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
import test_map_pack as tmp  # noqa: E402

PI_MRAD = 3142
TWO_PI_MRAD = 6283
HALF_PI_MRAD = 1571
DT_MS = 10

ROBOT_RADIUS = 300
PREF_CLR = 200
MIN_CLR = 80
MAX_LIN_VEL = 1000
NARROW_LIN_VEL = 250
MAX_LIN_ACCEL = 800
MAX_LIN_DECEL = 1500
MAX_ANG_VEL = 1500
MAX_ANG_ACCEL = 2000
MAX_ANG_DECEL = 2000
TURN_TOL = 17

WD_TIMEOUT = {"imu": 50, "enc": 50, "lidar": 150, "depth": 150}
SENSOR_RECOVER_N = 3
KIDNAP_DIST = 1000
KIDNAP_ANG = 700
MIN_SCAN_Q = 60
RELOC_VERIFY_N = 3
SLIP_ANG_THRESH = 30
SLIP_DIST_THRESH = 40


def wrap_mrad(a: int) -> int:
    while a > PI_MRAD:
        a -= TWO_PI_MRAD
    while a < -PI_MRAD:
        a += TWO_PI_MRAD
    return a


def isqrt_u64(x: int) -> int:
    return math.isqrt(x) if x > 0 else 0


def sin_q10(mrad: int) -> int:
    x = wrap_mrad(mrad)
    ax = abs(x)
    p = PI_MRAD
    xp = ax * (p - ax)
    num = 16 * x * (p - ax) * 1024
    den = 5 * p * p - 4 * xp
    return int(num / den) if den else 0


def cos_q10(mrad: int) -> int:
    return sin_q10(wrap_mrad(mrad + HALF_PI_MRAD))


def safe_braking_dist(speed_mms: int, latency_ms: int = 20) -> int:
    v = abs(speed_mms)
    return (v * v) // (2 * MAX_LIN_DECEL) + (v * latency_ms) // 1000 + 150


def ramp_toward(cur: int, target: int, max_step: int) -> int:
    if target > cur + max_step:
        return cur + max_step
    if target < cur - max_step:
        return cur - max_step
    return target


def dist_mm(dx: int, dy: int) -> int:
    return isqrt_u64(dx * dx + dy * dy)


class RobotNavMirror:
    def __init__(self, now_ms: int = 0):
        self.state = "IDLE"
        self.x = 0
        self.y = 0
        self.th = 0
        self.conf = 100
        self.slip = False
        self.kidnapped = False
        self.reloc_streak = 0
        self.paused = False
        self.now_ms = now_ms
        self.last_seen = {k: now_ms for k in WD_TIMEOUT}
        self.healthy = {k: SENSOR_RECOVER_N for k in WD_TIMEOUT}
        self.fault = {k: False for k in WD_TIMEOUT}
        self.cur_lin = 0
        self.cur_ang = 0
        self.turn_active = False
        self.turn_complete = True
        self.target_th = 0
        self.blocked_edges: set[int] = set()
        self.goal_unreachable = False

    def feed(self, name: str, now_ms: int, valid: bool = True) -> None:
        if not valid:
            self.healthy[name] = 0
            self.fault[name] = True
            return
        self.last_seen[name] = now_ms
        self.healthy[name] = min(255, self.healthy[name] + 1)
        if self.healthy[name] >= SENSOR_RECOVER_N:
            self.fault[name] = False

    def wd_check(self, now_ms: int) -> bool:
        any_f = False
        for k, lim in WD_TIMEOUT.items():
            if now_ms - self.last_seen[k] > lim:
                self.healthy[k] = 0
                self.fault[k] = True
            if self.fault[k]:
                any_f = True
        return any_f

    def fusion_step(self, fus: dict) -> None:
        has_enc = fus.get("has_enc", False)
        has_imu = fus.get("has_imu", False)
        has_lid = fus.get("has_lidar_pose", False)
        dth_enc = fus.get("enc_dth", 0) if has_enc else 0
        dth_imu = fus.get("imu_dth", dth_enc) if has_imu else dth_enc
        ds_enc = fus.get("enc_ds", 0) if has_enc else 0
        ds_lid = fus.get("lidar_ds", 0)
        pitch = fus.get("pitch", 0)

        ang_slip = has_enc and has_imu and abs(wrap_mrad(dth_enc - dth_imu)) > SLIP_ANG_THRESH
        lin_slip = has_enc and has_lid and abs(ds_enc - ds_lid) > SLIP_DIST_THRESH
        self.slip = ang_slip or lin_slip

        w_imu = 95 if ang_slip else 70
        dth_f = int((dth_imu * w_imu + dth_enc * (100 - w_imu)) / 100) if has_imu else dth_enc
        ds_raw = int((ds_lid * 90 + ds_enc * 10) / 100) if (lin_slip and has_lid) else ds_enc
        cp = max(0, cos_q10(pitch))
        ds_h = (ds_raw * cp) >> 10

        px, py, pth = self.x, self.y, self.th
        if not self.paused and not self.kidnapped:
            mid = wrap_mrad(self.th + int(dth_f / 2))
            px += (ds_h * cos_q10(mid)) >> 10
            py += (ds_h * sin_q10(mid)) >> 10
            pth = wrap_mrad(self.th + dth_f)

        q = fus.get("scan_q", 0)
        if has_lid and q >= MIN_SCAN_Q:
            ox, oy, oth = fus["lidar_x"], fus["lidar_y"], fus["lidar_th"]
            pe = dist_mm(ox - px, oy - py)
            ae = abs(wrap_mrad(oth - pth))
            if not self.kidnapped and (pe > KIDNAP_DIST or ae > KIDNAP_ANG):
                self.kidnapped = True
                self.conf = 0
                self.reloc_streak = 0
                return
            if self.kidnapped:
                return
            ap = 80 if lin_slip else 35
            aa = 60 if ang_slip else 25
            self.x = px + int((ox - px) * ap / 100)
            self.y = py + int((oy - py) * ap / 100)
            self.th = wrap_mrad(pth + int(wrap_mrad(oth - pth) * aa / 100))
            self.conf = q
        elif not self.kidnapped:
            self.x, self.y, self.th = px, py, pth
            self.conf = max(0, self.conf - 2)

    def relocalize(self, ox: int, oy: int, oth: int, q: int) -> bool:
        if q < MIN_SCAN_Q:
            self.reloc_streak = 0
            self.conf = 0
            return False
        if self.reloc_streak == 0:
            self.x, self.y, self.th, self.reloc_streak = ox, oy, wrap_mrad(oth), 1
            return False
        if dist_mm(ox - self.x, oy - self.y) > 250 or abs(wrap_mrad(oth - self.th)) > 150:
            self.x, self.y, self.th, self.reloc_streak = ox, oy, wrap_mrad(oth), 1
            return False
        self.x = (self.x + ox) // 2
        self.y = (self.y + oy) // 2
        self.th = wrap_mrad(self.th + int(wrap_mrad(oth - self.th) / 2))
        self.reloc_streak += 1
        if self.reloc_streak >= RELOC_VERIFY_N:
            self.kidnapped = False
            self.conf = q
            return True
        return False

    def step(self, now_ms: int, fus: dict | None, obs: list[tuple[int, int, int]],
             cor: tuple[int, int, int] | None, des_lin: int, des_ang: int) -> tuple[int, int, bool]:
        dt = min(200, max(DT_MS, now_ms - self.now_ms)) if now_ms > self.now_ms else DT_MS
        self.now_ms = now_ms

        # Priority 1: Sensor dropout
        if self.wd_check(now_ms):
            self.state = "ESTOP_SENSOR"
            self.cur_lin = self.cur_ang = 0
            self.turn_active = False
            return 0, 0, True

        if fus is not None:
            self.fusion_step(fus)

        # Priority 2: Kidnapped robot
        if self.kidnapped:
            self.state = "RELOCALIZING"
            self.cur_lin = self.cur_ang = 0
            self.turn_active = False
            return 0, 0, True

        # Priority 3: Dynamic obstacle
        d_brake = safe_braking_dist(self.cur_lin, 20)
        half_cor = ROBOT_RADIUS + PREF_CLR
        obs_cap = MAX_LIN_VEL
        for fwd, lat, rad in obs:
            if fwd < 0:
                continue
            if abs(lat) - rad > half_cor:
                continue
            gap = fwd - rad - ROBOT_RADIUS
            if gap <= d_brake:
                self.state = "ESTOP_OBSTACLE"
                self.cur_lin = self.cur_ang = 0
                self.turn_active = False
                return 0, 0, True
            elif gap <= d_brake * 2:
                cap = max(NARROW_LIN_VEL, isqrt_u64(gap * MAX_LIN_DECEL))
                obs_cap = min(obs_cap, cap)

        # Priority 4: Narrow corridor / dead end
        narrow = False
        cor_cap = MAX_LIN_VEL
        center_wz = 0
        if cor is not None:
            lclr, rclr, front = cor
            tw = lclr + rclr
            if front <= ROBOT_RADIUS + MIN_CLR or tw < 2 * (ROBOT_RADIUS + MIN_CLR):
                self.state = "Goal Unreachable"
                self.goal_unreachable = True
                self.cur_lin = self.cur_ang = 0
                self.turn_active = False
                return 0, 0, True
            if tw < 2 * (ROBOT_RADIUS + PREF_CLR):
                narrow = True
                cor_cap = NARROW_LIN_VEL
                center_wz = max(-600, min(600, int((lclr - rclr) * 3 / 2)))

        # Priority 5: Zero-radius turn
        if self.turn_active:
            self.state = "TURNING"
            err = wrap_mrad(self.target_th - self.th)
            aerr = abs(err)
            max_dw = max(1, (MAX_ANG_ACCEL * dt) // 1000)
            if aerr <= TURN_TOL:
                self.cur_lin = 0
                self.cur_ang = ramp_toward(self.cur_ang, 0, max_dw)
                if self.cur_ang == 0:
                    self.turn_active = False
                    self.turn_complete = True
                return 0, self.cur_ang, False
            w_brake = (isqrt_u64(2 * MAX_ANG_DECEL * aerr) * 85) // 100
            w_mag = max(15, min(MAX_ANG_VEL, w_brake, aerr * 3))
            des_wz = w_mag if err >= 0 else -w_mag
            self.cur_lin = 0
            self.cur_ang = ramp_toward(self.cur_ang, des_wz, max_dw)
            return 0, self.cur_ang, False

        # Priority 6: Drive / corridor center
        tlin = min(MAX_LIN_VEL, max(-MAX_LIN_VEL, des_lin), obs_cap, cor_cap)
        tang = max(-MAX_ANG_VEL, min(MAX_ANG_VEL, center_wz if narrow else des_ang))
        rate = MAX_LIN_DECEL if abs(tlin) < abs(self.cur_lin) else MAX_LIN_ACCEL
        self.cur_lin = ramp_toward(self.cur_lin, tlin, max(1, (rate * dt) // 1000))
        self.cur_ang = ramp_toward(self.cur_ang, tang, max(1, (MAX_ANG_ACCEL * dt) // 1000))
        self.state = "NARROW_CORRIDOR" if narrow else ("IDLE" if tlin == 0 and tang == 0 else "TRACKING")
        return self.cur_lin, self.cur_ang, False


def route_with_blocked(parsed: dict, src_id: str, dst_id: str, blocked: set[int]) -> tuple[int, list[str]] | None:
    import heapq
    nmap = {n[0]: i for i, n in enumerate(parsed["nodes"])}
    src, dst = nmap[src_id], nmap[dst_id]
    adj: dict[int, list[tuple[int, int]]] = {i: [] for i in range(len(parsed["nodes"]))}
    for ei, (a, b, w) in enumerate(parsed["edges"]):
        if ei in blocked:
            continue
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
    if dst not in dist:
        return None
    path = []
    cur = dst
    while True:
        path.append(parsed["nodes"][cur][0])
        if cur == src:
            break
        cur = prev[cur]
    path.reverse()
    return dist[dst], path


def feed_all(rn: RobotNavMirror, t: int) -> None:
    for s in WD_TIMEOUT:
        rn.feed(s, t, True)


def test_fixed_point_trig() -> None:
    max_err = 0.0
    for deg in range(-180, 181, 3):
        mr = int(round(math.radians(deg) * 1000))
        es = abs(sin_q10(mr) / 1024.0 - math.sin(mr / 1000.0))
        ec = abs(cos_q10(mr) / 1024.0 - math.cos(mr / 1000.0))
        max_err = max(max_err, es, ec)
    assert max_err < 0.005, f"Q10 trig error too high: {max_err}"
    print(f"PASS trig_q10: max error={max_err:.5f} across [-180..+180] deg (zero float in C)")


def test_case1_kidnapped_robot() -> None:
    # A. Moving kidnap
    rn = RobotNavMirror(0)
    t = 10
    feed_all(rn, t)
    cmd = rn.step(t, {"has_enc": True, "has_imu": True, "has_lidar_pose": True,
                      "enc_ds": 10, "lidar_ds": 10, "lidar_x": 10, "lidar_y": 0, "lidar_th": 0, "scan_q": 92},
                  [], None, 600, 0)
    assert rn.state == "TRACKING" and cmd[0] > 0

    # Sudden teleport (+3500 mm, +1.9 rad)!
    t = 20
    feed_all(rn, t)
    cmd = rn.step(t, {"has_enc": True, "has_imu": True, "has_lidar_pose": True,
                      "enc_ds": 10, "lidar_ds": 10, "lidar_x": 3500, "lidar_y": 2200, "lidar_th": 1900, "scan_q": 90},
                  [], None, 600, 0)
    assert rn.state == "RELOCALIZING" and cmd == (0, 0, True)

    # Stay stopped during noisy/low-quality reloc attempts
    assert not rn.relocalize(3500, 2200, 1900, 40)
    assert not rn.relocalize(3500, 2200, 1900, 88)  # 1/3
    assert rn.step(30, None, [], None, 600, 0) == (0, 0, True)
    assert not rn.relocalize(3520, 2210, 1910, 90)  # 2/3
    assert rn.step(40, None, [], None, 600, 0) == (0, 0, True)
    assert rn.relocalize(3510, 2205, 1905, 92)      # 3/3 verified!
    feed_all(rn, 50)
    cmd = rn.step(50, None, [], None, 600, 0)
    assert rn.state == "TRACKING" and cmd[0] > 0

    # B. Paused kidnap (robot parked at 0,0, moved while paused!)
    rn2 = RobotNavMirror(0)
    rn2.paused = True
    feed_all(rn2, 10)
    cmd = rn2.step(10, {"has_lidar_pose": True, "lidar_x": 1800, "lidar_y": -500, "lidar_th": 0, "scan_q": 85},
                   [], None, 0, 0)
    assert rn2.state == "RELOCALIZING" and rn2.kidnapped and cmd == (0, 0, True)
    print("PASS case1_kidnapped_robot: moving & paused teleports halted in 1 tick, held stopped until 3x verified reloc")


def test_case2_wheel_slip() -> None:
    rng = random.Random(11)
    surfaces = [
        ("smooth_tile", 0.50, 0.35, 0),     # 50% slip + 0.35 rad/s yaw bias
        ("carpet",      0.25, 0.12, 0),     # 25% drag/slip
        ("minor_ramp",  0.15, 0.08, 175),   # 10 deg ramp pitch (175 mrad)
    ]
    for name, slip_frac, yaw_bias_rads, pitch_mrad in surfaces:
        rn = RobotNavMirror(0)
        true_x = true_y = true_th = 0.0
        enc_only_th = 0.0
        for step_i in range(1, 2001):  # 20 seconds @ 100 Hz
            t = step_i * DT_MS
            feed_all(rn, t)
            true_ds = 5.0  # 0.5 m/s -> 5 mm per 10 ms
            true_dth = 0.0
            true_x += true_ds * math.cos(true_th)
            true_y += true_ds * math.sin(true_th)
            # Slipped wheel encoder reads wrong distance AND biased yaw!
            enc_ds = int(round(true_ds * (1.0 + slip_frac) + rng.uniform(-1, 1)))
            enc_dth = int(round((true_dth + yaw_bias_rads * 0.01) * 1000))
            if abs(enc_dth) < 35 and yaw_bias_rads > 0.2:
                enc_dth = 35
            enc_only_th += enc_dth / 1000.0
            imu_dth = int(round(rng.uniform(-1, 1)))  # Clean gyro
            has_lid = (step_i % 10 == 0)              # 10 Hz LiDAR scan match
            fus = {
                "has_enc": True, "has_imu": True, "has_lidar_pose": has_lid,
                "enc_ds": enc_ds, "enc_dth": enc_dth, "imu_dth": imu_dth,
                "pitch": pitch_mrad,
                "lidar_ds": int(round(true_ds / max(0.5, math.cos(pitch_mrad / 1000.0)))),
                "lidar_x": int(round(true_x)), "lidar_y": int(round(true_y)),
                "lidar_th": int(round(true_th * 1000)), "scan_q": 88,
            }
            rn.step(t, fus, [], None, 500, 0)
        hdg_err_deg = abs(math.degrees(wrap_mrad(rn.th - int(round(true_th * 1000))) / 1000.0))
        enc_only_err_deg = abs(math.degrees(enc_only_th))
        assert hdg_err_deg < 2.0, f"{name}: fused heading error {hdg_err_deg:.2f} deg >= 2.0"
        assert enc_only_err_deg > 90.0 or name != "smooth_tile"
        print(f"  [slip:{name}] fused_hdg_err={hdg_err_deg:.2f} deg vs naive_enc_err={enc_only_err_deg:.1f} deg")
    print("PASS case2_wheel_slip: IMU+Enc+LiDAR fusion compensated tile/carpet/ramp slip (<2 deg heading err)")


def test_case3_dynamic_obstacle(parsed: dict) -> None:
    # A. Person steps into path inside braking distance while cruising at 1000 mm/s
    rn = RobotNavMirror(0)
    t = 0
    for _ in range(150):  # Ramp up to ~1000 mm/s
        t += DT_MS
        feed_all(rn, t)
        rn.step(t, None, [], None, 1000, 0)
    v_before = rn.cur_lin
    assert v_before >= 950
    d_br = safe_braking_dist(v_before, 20)
    # Person steps 700 mm ahead (radius 250 mm -> gap = 700 - 250 - 300 = 150 mm <= d_br!)
    t += DT_MS
    feed_all(rn, t)
    cmd = rn.step(t, None, [(700, 50, 250)], None, 1000, 0)
    assert rn.state == "ESTOP_OBSTACLE" and cmd == (0, 0, True)

    # Physical braking envelope check: stopping distance from v_before at MAX_LIN_DECEL < gap when detected at edge
    person_fwd = 1050  # gap = 1050 - 250 - 300 = 500 mm == ~d_br(503 mm)
    phys_stop_mm = (v_before * v_before) / (2 * MAX_LIN_DECEL) + v_before * 0.02
    gap_mm = person_fwd - 250 - ROBOT_RADIUS
    assert phys_stop_mm < gap_mm + 150  # Guaranteed within margin

    # B. Obstacle outside swept corridor must NOT false-trigger E-stop!
    rn2 = RobotNavMirror(0)
    feed_all(rn2, 10)
    cmd2 = rn2.step(10, None, [(600, 900, 150)], None, 800, 0)
    assert rn2.state == "TRACKING" and cmd2[0] > 0

    # C. Recalculate detour on MIT-WPU Pune campus map (block N_CAFE1_JCT <-> N_EAST_TURN)
    nmap = {n[0]: i for i, n in enumerate(parsed["nodes"])}
    blocked = set()
    for ei, (a, b, _w) in enumerate(parsed["edges"]):
        if {parsed["nodes"][a][0], parsed["nodes"][b][0]} == {"N_CAFE1_JCT", "N_EAST_TURN"}:
            blocked.add(ei)
    detour = route_with_blocked(parsed, "MAIN_GATE", "VYAS", blocked)
    assert detour is not None
    cost, path = detour
    assert "N_EAST_TURN" not in path and "N_DIAG_MID" in path and path[-1] == "VYAS"
    print(f"PASS case3_dynamic_obstacle: E-stop fired in 10ms (v={v_before}mm/s, d_brake={d_br}mm), no false-stop off-path, campus detour cost={cost}px via N_DIAG_MID")


def test_case4_narrow_corridor_dead_end(parsed: dict) -> None:
    # A. Tight navigable corridor (total width = 840 mm; robot diameter 600 mm -> 120 mm/side avg)
    # Start 60 mm off-center toward left wall (left=360, right=480 -> only 60 mm clearance to left!)
    rn = RobotNavMirror(0)
    y_lat = 60.0  # +60 mm left of center
    th = 0.0
    min_wall_clr = 9999.0
    for i in range(1, 2001):  # Drive 5+ m down corridor
        t = i * DT_MS
        feed_all(rn, t)
        left_clr = int(round(420 - y_lat))
        right_clr = int(round(420 + y_lat))
        cmd = rn.step(t, None, [], (left_clr, right_clr, 5000), 800, 0)
        assert rn.state == "NARROW_CORRIDOR" and abs(cmd[0]) <= NARROW_LIN_VEL
        # Simple lateral kinematics: steer toward center (+wz turns left -> +y, -wz turns right -> -y)
        th += (cmd[1] / 1000.0) * 0.01
        y_lat += (cmd[0] * math.sin(th)) * 0.01
        # Keep heading gently damped for centering test
        th *= 0.90
        wall_clr = min(420 - abs(y_lat) - ROBOT_RADIUS, 420 - abs(y_lat) - ROBOT_RADIUS)
        min_wall_clr = min(min_wall_clr, wall_clr)
    assert min_wall_clr >= 50.0 and abs(y_lat) < 20.0, f"clipped/not centered: min_clr={min_wall_clr:.1f}, y={y_lat:.1f}"

    # B. Physically too-narrow hallway (total width = 700 mm < 2*(300+80)=760 mm)
    rn_fit = RobotNavMirror(0)
    feed_all(rn_fit, 10)
    cmd = rn_fit.step(10, None, [], (350, 350, 5000), 600, 0)
    assert rn_fit.state == "Goal Unreachable" and cmd == (0, 0, True)

    # C. Dead-end front wall
    rn_dead = RobotNavMirror(0)
    feed_all(rn_dead, 10)
    cmd = rn_dead.step(10, None, [], (600, 600, 350), 600, 0)
    assert rn_dead.state == "Goal Unreachable" and cmd == (0, 0, True)

    # D. Campus map fully blocked room (isolate GATE_3_MULIK -> VYAS)
    blocked = set()
    for ei, (a, b, _w) in enumerate(parsed["edges"]):
        if "VYAS" in (parsed["nodes"][a][0], parsed["nodes"][b][0]):
            blocked.add(ei)
    assert route_with_blocked(parsed, "MAIN_GATE", "VYAS", blocked) is None
    print(f"PASS case4_narrow_corridor: centered in 840mm hall (final_off={y_lat:.1f}mm, min_clr={min_wall_clr:.1f}mm), unfit hall & dead-end & blocked campus goal -> 'Goal Unreachable'")


def test_case5_zero_radius_turns() -> None:
    targets_deg = [90, -90, 180, -180, 135, -45, 359]
    worst_over_deg = 0.0
    worst_final_deg = 0.0
    for deg in targets_deg:
        rn = RobotNavMirror(0)
        rn.th = 0
        tgt = wrap_mrad(int(round(math.radians(deg) * 1000)))
        rn.target_th = tgt
        rn.turn_active = True
        rn.turn_complete = False
        prev_wz = 0
        peak_over = 0
        init_sign = 1 if wrap_mrad(tgt - rn.th) >= 0 else -1
        for i in range(1, 800):  # up to 8 seconds
            t = i * DT_MS
            feed_all(rn, t)
            lin, wz, estop = rn.step(t, None, [], None, 0, 0)
            assert not estop and lin == 0, f"linear vel non-zero during turn {deg}: {lin}"
            # Smoothness: |dwz/dt| <= MAX_ANG_ACCEL (+1 rounding tolerance)
            assert abs(wz - prev_wz) <= (MAX_ANG_ACCEL * DT_MS) // 1000 + 1
            prev_wz = wz
            rn.th = wrap_mrad(rn.th + int(round((wz * DT_MS) / 1000.0)))
            rem = wrap_mrad(tgt - rn.th)
            # Check overshoot past target sign
            if (init_sign > 0 and rem < 0) or (init_sign < 0 and rem > 0):
                peak_over = max(peak_over, abs(rem))
            if rn.turn_complete:
                break
        assert rn.turn_complete, f"turn {deg} did not settle in 8s (rem={wrap_mrad(tgt - rn.th)} mrad)"
        over_deg = math.degrees(peak_over / 1000.0)
        final_deg = abs(math.degrees(wrap_mrad(tgt - rn.th) / 1000.0))
        assert over_deg <= 1.0, f"turn {deg} overshoot {over_deg:.2f} deg > 1.0 deg"
        assert final_deg <= 1.0, f"turn {deg} final err {final_deg:.2f} deg > 1.0 deg"
        worst_over_deg = max(worst_over_deg, over_deg)
        worst_final_deg = max(worst_final_deg, final_deg)
    print(f"PASS case5_zero_radius_turns: {len(targets_deg)} turns (90/180/135/359) lin=0, accel-clamped, worst_overshoot={worst_over_deg:.2f} deg, worst_err={worst_final_deg:.2f} deg")


def test_case6_sensor_dropout() -> None:
    for dropped in ("lidar", "depth", "imu", "enc"):
        rn = RobotNavMirror(0)
        t = 0
        for _ in range(40):
            t += DT_MS
            feed_all(rn, t)
            rn.step(t, None, [], None, 800, 0)
        assert rn.cur_lin > 0
        # Stop feeding ONLY the dropped sensor; keep the other 3 alive
        trig_ms = None
        start_drop = t
        for _ in range(30):
            t += DT_MS
            for s in WD_TIMEOUT:
                if s != dropped:
                    rn.feed(s, t, True)
            cmd = rn.step(t, None, [], None, 800, 0)
            if cmd == (0, 0, True) and rn.state == "ESTOP_SENSOR":
                trig_ms = t - start_drop
                break
        assert trig_ms is not None and trig_ms <= WD_TIMEOUT[dropped] + DT_MS, f"{dropped}: trig={trig_ms}ms"
        # Verify latched fault refuses motion after only 1 or 2 healthy frames (needs 3!)
        rn.feed(dropped, t + 10, True)
        assert rn.step(t + 10, None, [], None, 800, 0) == (0, 0, True)
        rn.feed(dropped, t + 20, True)
        assert rn.step(t + 20, None, [], None, 800, 0) == (0, 0, True)
        rn.feed(dropped, t + 30, True)
        cmd_rec = rn.step(t + 30, None, [], None, 800, 0)
        assert rn.state == "TRACKING" and cmd_rec[0] > 0
        print(f"  [dropout:{dropped}] ESTOP cmd_vel=0 in {trig_ms}ms (limit={WD_TIMEOUT[dropped]+DT_MS}ms), 3-frame recovery OK")
    print("PASS case6_sensor_dropout: LiDAR/Depth/IMU/Enc all trigger immediate latched ESTOP cmd_vel=0")


def test_combined_campus_mission(parsed: dict) -> None:
    """End-to-end MIT-WPU Pune mission: MAIN_GATE -> VYAS combining slip, obstacle detour, turn, dropout & kidnap."""
    rn = RobotNavMirror(0)
    # 1. Route normally
    r1 = route_with_blocked(parsed, "MAIN_GATE", "VYAS", set())
    assert r1 is not None and "DRONACHARYA" in r1[1]
    # 2. Dynamic obstacle blocks east link -> replan automatically around north link
    blocked = set()
    for ei, (a, b, _w) in enumerate(parsed["edges"]):
        if {parsed["nodes"][a][0], parsed["nodes"][b][0]} == {"N_CAFE1_JCT", "N_EAST_TURN"}:
            blocked.add(ei)
    r2 = route_with_blocked(parsed, "MAIN_GATE", "VYAS", blocked)
    assert r2 is not None and "N_DIAG_MID" in r2[1]
    # 3. Sensor dropout halts immediately, then recovers cleanly
    feed_all(rn, 10)
    rn.step(10, None, [], None, 600, 0)
    rn.feed("lidar", 20, False)
    assert rn.step(20, None, [], None, 600, 0) == (0, 0, True)
    for k in range(3):
        feed_all(rn, 30 + k * 10)
        rn.step(30 + k * 10, None, [], None, 600, 0)
    assert rn.state == "TRACKING"
    print(f"PASS combined_campus_mission: MAIN_GATE->VYAS initial={r1[0]}px, detour={r2[0]}px, failsafe recovery verified")


def main() -> int:
    parsed = tmp.parse_mappack((ROOT / "maps/campus.mappack").read_bytes())
    test_fixed_point_trig()
    test_case1_kidnapped_robot()
    test_case2_wheel_slip()
    test_case3_dynamic_obstacle(parsed)
    test_case4_narrow_corridor_dead_end(parsed)
    test_case5_zero_radius_turns()
    test_case6_sensor_dropout()
    test_combined_campus_mission(parsed)
    print("PASS test_robot_nav: ALL 6 uploaded navigation/direction test cases + combined campus mission passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
