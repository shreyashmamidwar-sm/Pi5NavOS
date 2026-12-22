# Pi5NavOS

**Pi5NavOS** is a **custom, bare-metal 64-bit ARM (AArch64) OS kernel written from scratch** in freestanding **C11 + AArch64 Assembly** (`-ffreestanding -nostdlib -nostdinc`). It is **not** based on Linux, Windows, Android, or a third-party RTOS.

It is designed for **secure, deterministic, offline navigation and robotics** on the **Raspberry Pi 5 / Compute Module 5 (`BCM2712` + `RP1`)**, with an optional **Track B hardened Linux** configuration alongside it.

---

## What It Is Based On

| Layer | Technology / Spec |
|---|---|
| **Track A Kernel Base** | Scratch-built freestanding **C11 + AArch64 Assembly** (`-mgeneral-regs-only`, zero `float`/`double`, zero external libraries, zero dynamic deps) |
| **Target Silicon** | **Raspberry Pi 5 / Compute Module 5** — Broadcom `BCM2712` (quad-core Arm Cortex-A76), `RP1` PCIe Gen 2 ×4 southbridge (`1de4:0001`) |
| **Interrupts & Timer** | **ARM GIC-400 (GICv2)** (`GICD=0x10_7FFF_9000`, `GICC=0x10_7FFF_A000`) + drift-free absolute **`CNTP_CVAL_EL0`** ARM Generic Timer |
| **Console & Buses** | `PL011 UART10` (`0x10_7D00_1000`, `GIC_SPI 121`), `RP1` UART/SPI/I2C sensor-bus drivers (USB disabled by default); external SPI-CAN (`MCP2515`/`MCP2518FD` class) frame & ISO 11898-1 state machine *(Pi 5 has no native CAN controller)* |
| **Emulation Target** | **QEMU `virt`** (`-machine virt,gic-version=2 -cpu cortex-a76`) |
| **Track B Alternative** | Hardened **Linux** companion configs in [`track_b/`](track_b/) (signed `boot.img`, `dm-verity` RO root, `nftables`, USB allowlist, `vc4`/`v3d` Mesa GPU) |
| **3D Dev Simulator** | Standalone **Python + FastAPI + Uvicorn** tool in [`tools/sim_server.py`](tools/sim_server.py) & [`tools/sim_ui.html`](tools/sim_ui.html) (`127.0.0.1:8000` only) — **not** part of the OS kernel |

---

## Repository Structure

```text
Pi5NavOS/
├── arch/aarch64/     # boot.S (EL2->EL1, NEON, core parking), vectors.S, context.S, mmu.c, gic400.c, cache.c, linker.ld
├── kernel/           # kmain.c, sched.c (PIP mutex + preemption), mm.c (coalescing heap + canaries + OOM),
│                     # fdt.c, console.c, exceptions.c (IRQ storm guard), map_engine.c,
│                     # nav_fusion.c, nav_planner.c, nav_control.c, robot_nav.c, shell.c
├── drivers/          # pl011.c (UART), arch_timer.c (CVAL), rp1_io.c, i2c_rp1.c, spi_rp1.c, can_frame.c,
│                     # nmea_uart.c (GNSS), xhci_guard.c (USB allowlist/fuzz guard), radio_policy.c,
│                     # framebuffer.c, sdhci_bcm2712.c (probe skeleton)
├── gfx/              # raster2d.c, raster2d_neon.c (ARM64 NEON 2D software renderer + C fallback)
├── security/         # sha256.c, crc32c.c, rsa2048.c (CIOS Montgomery), boot_verify.c (NAVIMG1),
│                     # auth.c (salted 2048-round SHA-256 + lockout), lockdown.c
├── fs/               # powerfail_kv.c (A/B dual-superblock CRC32C store, persistent degraded RO, compaction)
├── include/          # Freestanding headers & embedded campus_map_data.h
├── maps/             # campus_layout.json (MIT-WPU Pune geometry ONLY — no logos/branding) & campus.mappack (MAPK1)
├── config/           # Track A Pi 5 dev config.txt, boot.conf, and hardened config.txt.prod
├── track_b/          # Track B hardened Linux configs (config.txt.prod, boot.conf.prod, nftables.conf, udev rules, dm-verity-ab.md)
├── governance/       # firmware_inventory.json (blob licence, version pin, SHA-256 status, SLA)
├── docs/             # HARD_SUBSYSTEMS_REGISTER.md (Phase 0 deliverable) & ARCHITECTURE.md
├── tools/            # verify_blobs.py, sign_navimg.py, build_mappack.py, security_scan.py,
│                     # sim_server.py & sim_ui.html (3D local dev simulator)
├── tests/            # run_host_tests.py + crypto, power-fail, USB fuzz, map, direction, RT & robot nav suites
├── Makefile          # TARGET=rpi5 | qemu_virt, LOCKDOWN=0 | 1, prod target
└── build.ps1         # PowerShell wrapper for governance & host tests
```

---

## Core Capabilities

1. **Phase 0 Hard Subsystems Register** ([`docs/HARD_SUBSYSTEMS_REGISTER.md`](docs/HARD_SUBSYSTEMS_REGISTER.md)): USB, WiFi/BT, GPU Acceleration, Secure Boot, SD/eMMC Storage, firmware-blob governance, and descoping ladder.
2. **Offline Vector Map & Directions** (`maps/campus.mappack`, `kernel/map_engine.c`):
   - Uses the MIT-WPU Pune campus layout **strictly for mapping geometry** (16 roads, 51 features, 33 routing nodes, 33 edges, `CRC32C = 0x9C0AFC6C`).
   - Zero-float Dijkstra shortest-path routing + integer 8-point compass headings (`N..NW`) and turn-by-turn directions (`START`, `STRAIGHT`, `SLIGHT/LEFT/RIGHT/SHARP`, `U-TURN`, `ARRIVE`).
3. **Real-Time Robot Navigation & Safety Stack** (`kernel/nav_*.c`, `kernel/robot_nav.c`):
   - **Case 1 — Kidnapped Robot:** detects localization mismatch (moving or paused), halts (`cmd_vel = 0`), requires 3 verified relocalization fixes before resuming.
   - **Case 2 — Wheel Slip / Surface Change:** adaptive `IMU + Encoder + LiDAR` fusion compensates tile, carpet, and ramp pitch slip.
   - **Case 3 — Dynamic Obstacle Intrusion:** kinematic safe braking distance E-stop + automatic detour rerouting on `MAPK1`.
   - **Case 4 — Narrow Corridor / Dead End:** proportional centering in tight halls, clean `"Goal Unreachable"` abort when blocked/unfit.
   - **Case 5 — Zero-Radius / Sharp Turns:** smooth accel/decel + `sqrt(2·α·|err|)` braking profile without overshoot (`lin_vel = 0`).
   - **Case 6 — Sensor Dropout Watchdog:** immediate latched `cmd_vel = 0` on LiDAR, Depth Camera, IMU, or Encoder timeout.
4. **Hardened Kernel Internals:**
   - **Scheduler:** Priority Inheritance Protocol (PIP) mutexes (transitive boost + deadlock cycle detection), time-slice preemption, RT band protection.
   - **Memory:** Coalescing free-list heap, header magic, redzone canaries, double-free detection, `0xA5` poison-on-free, 64 KiB emergency OOM reserve.
   - **Storage:** Dual-superblock CRC32C A/B store, persistent `degraded_ro` mode at ≥90% wear / ≥5 errors, overflow-safe wear calc, compaction.
   - **Security:** `NAVIMG1` RSA-2048 + SHA-256 verification, anti-rollback, `make prod` (`LOCKDOWN=1` + `--strict` blobs), salted 2,048-round SHA-256 admin gate with masked echo & exponential lockout, static secret scanner.

---

## Quick Start

### 1. Run Host Tests, Security Scan & Blob Governance (Python 3)
```powershell
cd 'C:\Users\shrey\OneDrive\Desktop\Pi5NavOS'
.\build.ps1
# Or directly:
python tests\run_host_tests.py
```

### 2. Run the 3D Local Dev Simulator in VS Code (`127.0.0.1:8000`)
Requires `fastapi`, `uvicorn`, and `pydantic`. Keep `--host 127.0.0.1` (localhost only).
```powershell
cd 'C:\Users\shrey\OneDrive\Desktop\Pi5NavOS'
python -m uvicorn tools.sim_server:app --host 127.0.0.1 --port 8000 --reload
```
Open **`http://127.0.0.1:8000`** in your browser (`Ctrl + F5` after UI updates):
- **Drag** to rotate 3D view, **Shift+drag** to pan, **scroll** to zoom, or switch `3D View` / `2D Top`.
- Blue route ribbon displays **animated directional arrows (`START → END`)** plus floating `START` / `END` pins.
- Click **Case 1–6** buttons to run the navigation & failsafe scenarios.

### 3. Build & Boot the OS Kernel (QEMU / Raspberry Pi 5)
Requires **Arm GNU Toolchain (`aarch64-none-elf-gcc`)**, `make`, and (for emulation) `qemu-system-aarch64` (e.g., inside WSL2 or Linux):
```sh
# QEMU virt (interactive pi5nav> UART shell)
make TARGET=qemu_virt CROSS=aarch64-none-elf-
qemu-system-aarch64 -machine virt,gic-version=2 -cpu cortex-a76 -smp 4 -m 1024 -nographic -kernel build/qemu_virt/qemu_virt.elf

# Raspberry Pi 5 / CM5 dev build -> build/rpi5/kernel_2712.img
make TARGET=rpi5 CROSS=aarch64-none-elf-

# Locked-down production build (disables UART shell, fails closed on UNVERIFIED blob hashes)
make prod TARGET=rpi5 CROSS=aarch64-none-elf-
```

---

## How to Update Your GitHub Repository

Before pushing any change, always run the test & secret scan:
```powershell
python tools\security_scan.py
python tests\run_host_tests.py
```

### Option A — GitHub Desktop (Recommended)
1. Open **GitHub Desktop** (if not added yet: **File → Add Local Repository…** → choose `C:\Users\shrey\OneDrive\Desktop\Pi5NavOS`).
2. Review the changed files in the left pane (confirm no `.env`, `.pem`, `.key`, or `build/` files appear — `.gitignore` already blocks them).
3. Enter a short commit **Summary** (e.g. `Add 3D map view, route arrows, and update README`).
4. Click **Commit to main**.
5. Click **Push origin** (or **Publish repository** on first push, checking **☑ Keep this code private** if you want it private).

### Option B — Command Line (PowerShell)
If `git` is not on your `PATH`, use GitHub Desktop's bundled `git.exe`:
```powershell
cd 'C:\Users\shrey\OneDrive\Desktop\Pi5NavOS'
$git = "$env:LOCALAPPDATA\GitHubDesktop\app-3.6.6\resources\app\git\cmd\git.exe"

# First time only (replace with your real Private repo URL):
# & $git remote add origin https://github.com/shreyashmamidwar-sm/Pi5NavOS.git

# Every update:
& $git status
& $git add .
& $git commit -m "Describe your update"
& $git push -u origin main
```
*(After the first `-u origin main`, subsequent pushes can just run `& $git push`. If GitHub Desktop updates its folder version later, update `app-3.6.6` or install standard Git for Windows.)*

---

## Honest Status & Limitations

- **Host-tested vs. silicon-tested:** All Python host tests/simulations mirror the C kernel logic and pass, **but** C/assembly cross-compilation, QEMU booting, and live Pi 5 / CM5 hardware bring-up have not been executed on this Windows host (no `aarch64-none-elf-gcc`, `make`, or `qemu-system-aarch64` installed).
- **`UNVERIFIED` items to resolve before production:**
  - Pin exact SHA-256 hashes & release tags in [`governance/firmware_inventory.json`](governance/firmware_inventory.json) (needed for `make prod`).
  - Survey ≥3 campus gate GPS control points to convert local `MAPK1` layout pixels to WGS84 `lat`/`lon`, and confirm the 7 `label_verified: false` tiny map labels.
  - Verify live FDT `/axi/pcie@1000120000` `ranges` for RP1 BAR1 (`0x1F_0000_0000` vs `0x1C_0000_0000`), RP1 GPIO alt-function mappings, and BCM2712 `sdhci` / `I2C` / `SPI` / external `CAN` hardware timings on real hardware.
