#!/usr/bin/env python3
"""Standalone localhost-only FastAPI + Uvicorn dev simulator for Pi5NavOS.

IMPORTANT:
  - This is a DEV VISUALIZER ONLY inside tools/. The bare-metal AArch64 OS kernel
    (arch/, kernel/, drivers/, security/, fs/) remains 100% web-free.
  - Binds strictly to 127.0.0.1 (never expose to LAN / internet).
  - Uses ONLY the campus layout geometry for mapping (no logos/branding).

Run from C:\\Users\\shrey\\OneDrive\\Desktop\\Pi5NavOS in VS Code terminal:
  python -m uvicorn tools.sim_server:app --host 127.0.0.1 --port 8000 --reload
"""
from __future__ import annotations

import pathlib
import re
import sys
import time
from collections import deque
from typing import Literal

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import FileResponse, JSONResponse
from pydantic import BaseModel, Field

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import test_map_pack as tmp  # noqa: E402
import test_navigation as tnav  # noqa: E402
import test_robot_nav as trn  # noqa: E402

MAPPACK_PATH = ROOT / "maps" / "campus.mappack"
UI_PATH = ROOT / "tools" / "sim_ui.html"
NODE_ID_RE = re.compile(r"^[A-Z0-9_]{1,23}$")

if not MAPPACK_PATH.is_file():
    raise RuntimeError(f"Missing map pack: {MAPPACK_PATH} (run python tools/build_mappack.py)")

PARSED_MAP = tmp.parse_mappack(MAPPACK_PATH.read_bytes())
NODES_BY_ID = {n[0]: (n[1], n[2]) for n in PARSED_MAP["nodes"]}
NODE_INDEX = {n[0]: i for i, n in enumerate(PARSED_MAP["nodes"])}

app = FastAPI(title="Pi5NavOS Local Dev Simulator", docs_url=None, redoc_url=None, openapi_url=None)

# Simple in-memory rate limiter (60 req / 10 s per client IP)
_REQ_LOG: dict[str, deque[float]] = {}
_RATE_LIMIT = 60
_RATE_WINDOW = 10.0


@app.middleware("http")
async def security_middleware(request: Request, call_next):
    # Rate limit API routes
    if request.url.path.startswith("/api/"):
        ip = request.client.host if request.client else "unknown"
        now = time.monotonic()
        dq = _REQ_LOG.setdefault(ip, deque())
        while dq and (now - dq[0]) > _RATE_WINDOW:
            dq.popleft()
        if len(dq) >= _RATE_LIMIT:
            return JSONResponse({"error": "Rate limit exceeded"}, status_code=429)
        dq.append(now)

    response = await call_next(request)
    # Strict security headers (no CORS wildcard, no framing, tight CSP)
    response.headers["X-Content-Type-Options"] = "nosniff"
    response.headers["X-Frame-Options"] = "DENY"
    response.headers["Referrer-Policy"] = "no-referrer"
    response.headers["Cache-Control"] = "no-store"
    response.headers["Content-Security-Policy"] = (
        "default-src 'self'; script-src 'self' 'unsafe-inline'; "
        "style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
        "connect-src 'self'; frame-ancestors 'none'"
    )
    return response


@app.exception_handler(Exception)
async def safe_exception_handler(request: Request, exc: Exception):
    # Never leak stack traces or filesystem paths to clients
    return JSONResponse({"error": "Internal simulator error"}, status_code=500)


class RouteRequest(BaseModel):
    src: str = Field(..., min_length=1, max_length=23)
    dst: str = Field(..., min_length=1, max_length=23)
    blocked_edges: list[int] = Field(default_factory=list, max_length=32)


class CaseRequest(BaseModel):
    case: Literal[
        "kidnapped",
        "wheel_slip",
        "obstacle",
        "narrow_corridor",
        "turn_90",
        "turn_180",
        "sensor_dropout",
    ]


@app.get("/")
def serve_ui():
    if not UI_PATH.is_file():
        raise HTTPException(status_code=404, detail="UI missing")
    return FileResponse(UI_PATH, media_type="text/html; charset=utf-8")


@app.get("/api/health")
def health():
    return {
        "status": "ok",
        "mode": "local_dev_simulator",
        "mappack_bytes": len(MAPPACK_PATH.read_bytes()),
        "crc32c": f"0x{PARSED_MAP['crc']:08X}",
        "nodes": len(PARSED_MAP["nodes"]),
        "edges": len(PARSED_MAP["edges"]),
        "georeference": "UNVERIFIED",
    }


@app.get("/api/map")
def get_map():
    return {
        "world_w": PARSED_MAP["world"][0],
        "world_h": PARSED_MAP["world"][1],
        "crc32c": f"0x{PARSED_MAP['crc']:08X}",
        "roads": [{"width": w, "pts": pts} for w, pts in PARSED_MAP["roads"]],
        "features": [
            {
                "id": f["id"],
                "label": f["label"],
                "kind": f["kind"],
                "shape": f["shape"],
                "verified": bool(f["verified"]),
                "x": f["bbox"][0],
                "y": f["bbox"][1],
                "w": f["bbox"][2],
                "h": f["bbox"][3],
            }
            for f in PARSED_MAP["features"]
        ],
        "nodes": [{"id": n[0], "x": n[1], "y": n[2]} for n in PARSED_MAP["nodes"]],
        "edges": [{"index": i, "a": e[0], "b": e[1], "weight": e[2]} for i, e in enumerate(PARSED_MAP["edges"])],
    }


@app.post("/api/route")
def compute_route(req: RouteRequest):
    if not NODE_ID_RE.match(req.src) or not NODE_ID_RE.match(req.dst):
        raise HTTPException(status_code=400, detail="Invalid node ID format")
    if req.src not in NODES_BY_ID or req.dst not in NODES_BY_ID:
        raise HTTPException(status_code=404, detail="Unknown node ID")
    max_edge = len(PARSED_MAP["edges"])
    blocked = {e for e in req.blocked_edges if 0 <= e < max_edge}

    res = trn.route_with_blocked(PARSED_MAP, req.src, req.dst, blocked)
    if res is None:
        return {"reachable": False, "status": "Goal Unreachable", "cost_px": None, "path": [], "steps": []}

    cost, path = res
    steps = []
    prev_dx = prev_dy = 0
    edge_w = {(e[0], e[1]): e[2] for e in PARSED_MAP["edges"]}
    edge_w.update({(e[1], e[0]): e[2] for e in PARSED_MAP["edges"]})

    for i in range(1, len(path)):
        ua, ub = NODE_INDEX[path[i - 1]], NODE_INDEX[path[i]]
        ax, ay = PARSED_MAP["nodes"][ua][1], PARSED_MAP["nodes"][ua][2]
        bx, by = PARSED_MAP["nodes"][ub][1], PARSED_MAP["nodes"][ub][2]
        dx, dy = bx - ax, by - ay
        steps.append(
            {
                "step": i,
                "from": path[i - 1],
                "to": path[i],
                "dist_px": edge_w.get((ua, ub), 0),
                "heading": tnav.map_bearing_dir_int(dx, dy),
                "turn": "START" if i == 1 else tnav.map_classify_turn_int(prev_dx, prev_dy, dx, dy),
            }
        )
        prev_dx, prev_dy = dx, dy
    steps.append(
        {
            "step": len(steps) + 1,
            "from": path[-1],
            "to": path[-1],
            "dist_px": 0,
            "heading": steps[-1]["heading"] if steps else "N",
            "turn": "ARRIVE",
        }
    )
    return {"reachable": True, "status": "OK", "cost_px": cost, "path": path, "steps": steps}


@app.post("/api/sim/case")
def run_sim_case(req: CaseRequest):
    c = req.case
    if c == "kidnapped":
        rn = trn.RobotNavMirror(0)
        trn.feed_all(rn, 10)
        c1 = rn.step(
            10,
            {"has_enc": True, "has_imu": True, "has_lidar_pose": True,
             "enc_ds": 10, "lidar_ds": 10, "lidar_x": 3500, "lidar_y": 2200, "lidar_th": 1900, "scan_q": 90},
            [], None, 600, 0,
        )
        ok1 = rn.relocalize(3500, 2200, 1900, 88)
        ok2 = rn.relocalize(3520, 2210, 1910, 90)
        ok3 = rn.relocalize(3510, 2205, 1905, 92)
        return {
            "case": "Kidnapped Robot",
            "immediate_state": rn.state,
            "cmd_on_jump": {"lin_mms": c1[0], "ang_mrads": c1[1], "estop": c1[2]},
            "reloc_checks": [ok1, ok2, ok3],
            "resumed_after_3_checks": not rn.kidnapped,
        }
    if c == "wheel_slip":
        trn.test_case2_wheel_slip()
        return {"case": "Wheel Slip (tile/carpet/ramp)", "status": "PASS", "summary": "Heading error < 2 deg across all 3 surfaces"}
    if c == "obstacle":
        blocked = set()
        for ei, (a, b, _w) in enumerate(PARSED_MAP["edges"]):
            if {PARSED_MAP["nodes"][a][0], PARSED_MAP["nodes"][b][0]} == {"N_CAFE1_JCT", "N_EAST_TURN"}:
                blocked.add(ei)
        detour = trn.route_with_blocked(PARSED_MAP, "MAIN_GATE", "VYAS", blocked)
        return {
            "case": "Dynamic Obstacle Intrusion",
            "status": "ESTOP_OBSTACLE -> DETOUR",
            "blocked_edge_indices": sorted(blocked),
            "detour_cost_px": detour[0] if detour else None,
            "detour_path": detour[1] if detour else [],
        }
    if c == "narrow_corridor":
        rn_fit = trn.RobotNavMirror(0)
        trn.feed_all(rn_fit, 10)
        c_unfit = rn_fit.step(10, None, [], (350, 350, 5000), 600, 0)
        return {
            "case": "Narrow Corridor / Dead End",
            "unfit_700mm_state": rn_fit.state,
            "unfit_cmd_vel": {"lin_mms": c_unfit[0], "ang_mrads": c_unfit[1], "estop": c_unfit[2]},
            "note": "840mm tight corridor centers safely (PASS in test_robot_nav.py)",
        }
    if c in ("turn_90", "turn_180"):
        deg = 90 if c == "turn_90" else 180
        rn = trn.RobotNavMirror(0)
        tgt = trn.wrap_mrad(int(round(deg * 3.141592653589793 / 180.0 * 1000)))
        rn.target_th = tgt
        rn.turn_active = True
        rn.turn_complete = False
        peak_over = 0
        steps_run = 0
        for i in range(1, 800):
            t = i * trn.DT_MS
            trn.feed_all(rn, t)
            lin, wz, _estop = rn.step(t, None, [], None, 0, 0)
            rn.th = trn.wrap_mrad(rn.th + int(round((wz * trn.DT_MS) / 1000.0)))
            rem = trn.wrap_mrad(tgt - rn.th)
            if rem < 0:
                peak_over = max(peak_over, abs(rem))
            steps_run = i
            if rn.turn_complete:
                break
        return {
            "case": f"Zero-Radius Turn {deg} deg",
            "settled": rn.turn_complete,
            "time_ms": steps_run * trn.DT_MS,
            "peak_overshoot_mrad": peak_over,
            "final_err_mrad": abs(trn.wrap_mrad(tgt - rn.th)),
        }
    if c == "sensor_dropout":
        rn = trn.RobotNavMirror(0)
        trn.feed_all(rn, 0)
        rn.step(10, None, [], None, 800, 0)
        rn.feed("lidar", 20, False)
        cmd = rn.step(20, None, [], None, 800, 0)
        return {
            "case": "Sensor Dropout (LiDAR)",
            "state": rn.state,
            "cmd_vel": {"lin_mms": cmd[0], "ang_mrads": cmd[1], "estop": cmd[2]},
        }
    raise HTTPException(status_code=400, detail="Unknown simulation case")
