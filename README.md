# Pi5NavOS — Hard Subsystems Register & Track A AArch64 OS Kernel

Raspberry Pi 5 / Compute Module 5 (`BCM2712` + `RP1`) engineering repository implementing:

1. **Phase 0 Hard Subsystems Register** — [`docs/HARD_SUBSYSTEMS_REGISTER.md`](docs/HARD_SUBSYSTEMS_REGISTER.md) (verified against official sources, explicit `UNVERIFIED` tags, dual-track plans, attacker models, tests, BUILD/REUSE/AVOID estimates, descoping ladder).
2. **Firmware-Blob Governance** — [`governance/firmware_inventory.json`](governance/firmware_inventory.json) + [`tools/verify_blobs.py`](tools/verify_blobs.py).
3. **Track A Freestanding AArch64 OS Kernel (`Pi5NavOS`)** — [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), `arch/aarch64/`, `kernel/`, `drivers/`, `gfx/`, `security/`, `fs/`.
4. **Track B Hardened Linux Companion Configs** — [`track_b/`](track_b/) (`config.txt.prod`, `boot.conf.prod`, `nftables.conf`, `udev-usb-allowlist.rules`, `dm-verity-ab.md`).
5. **Executable Host Verification Suite** — [`tests/run_host_tests.py`](tests/run_host_tests.py) (RSA-2048 `NAVIMG1` + CIOS Montgomery verification, 2,000 power-cut cycles, 10,000 USB descriptor fuzz cases, NMEA checksum & static C audits).

## Quick Start

```powershell
# Run host verification & blob governance check (Python 3)
.\build.ps1

# Build kernel (requires Arm GNU Toolchain aarch64-none-elf-gcc + make)
make TARGET=rpi5 CROSS=aarch64-none-elf-
make TARGET=qemu_virt CROSS=aarch64-none-elf-
```
