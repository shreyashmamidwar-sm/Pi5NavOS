# Pi5NavOS Architecture & Build Guide

`Pi5NavOS` is the **Track A freestanding AArch64 OS kernel** derived directly from the Phase 0 [Hard Subsystems Register](HARD_SUBSYSTEMS_REGISTER.md).

## 1. Memory Map (Raspberry Pi 5 / BCM2712 vs QEMU `virt`)

### Raspberry Pi 5 (`TARGET=rpi5`, `kernel_2712.img`)

| Region | Physical Address Range | Size | Memory Attr | Notes / Source |
|---|---|---|---|---|
| Kernel Load Base | `0x00_0008_0000` | — | Normal WB | Standard ARM64 Pi `kernel_2712.img` load address (verify `arm_64bit=1`) |
| Primary RAM Window | `0x00_0000_0000` – `0x00_3FFF_FFFF` | 1 GiB (identity-mapped baseline; expand via FDT) | Normal WB (RO+X `.text`, RW+XN `.data`/`.bss`) | Parsed from FDT `/memory` at boot |
| BCM2712 `sdio1` (SD/eMMC) | `0x10_00FF_F000` | 4 KiB | Device-nGnRnE | `raspberrypi/linux` `1000fff000.mmc` |
| BCM2712 `uart10` (Debug PL011) | `0x10_7D00_1000` | 4 KiB | Device-nGnRnE | `bcm2712.dtsi` `serial@7d001000`, `GIC_SPI 121` |
| BCM2712 GIC-400 (GICv2) | `0x10_7FFF_8000` – `0x10_7FFF_FFFF` | 32 KiB | Device-nGnRnE | `GICD=0x10_7FFF_9000`, `GICC=0x10_7FFF_A000` (`bcm2712.dtsi`) |
| RP1 PCIe BAR1 MMIO | `0x1F_0000_0000` | 4 MiB | Device-nGnRnE | `RP1` southbridge BAR1 (`0x40000000` internal); `UART0` at `+0x30000`, `IO_BANK0` at `+0xD0000`, `PADS_BANK0` at `+0xF0000` |

> **Important:** The exact RP1 BAR1 CPU-physical address (`0x1F_0000_0000` vs `0x1C_0000_0000`) depends on how the BCM2712 EEPROM firmware programs the PCIe outbound window. Always confirm against the live FDT `/axi/pcie@1000120000` `ranges` property on the target firmware release before writing to RP1 MMIO!

### QEMU `virt` (`TARGET=qemu_virt`, `qemu_virt.elf`)

| Region | Physical Address | Notes |
|---|---|---|
| Kernel Load Base | `0x4008_0000` | Standard QEMU `-machine virt -cpu cortex-a76` |
| RAM | `0x4000_0000` – `0x7FFF_FFFF` | 1 GiB |
| PL011 UART0 | `0x0900_0000` | `GIC_SPI 1` (INTID 33) |
| GICv2 `GICD` / `GICC` | `0x0800_0000` / `0x0801_0000` | `-machine virt,gic-version=2` |

## 2. Boot Flow & Exception Levels

1. Firmware enters `_start` on core 0 (AArch64, EL2 or EL1) with `x0 = dtb_phys`.
2. Cores 1–3 (`MPIDR_EL1.Aff0 != 0`) park cleanly in `wfe` awaiting an SMP release mailbox write (safe until Phase 3 SMP rasterizer workers are enabled).
3. Core 0 drops from EL2 → EL1h if entered at EL2 (`HCR_EL2.RW=1`, `CNTHCTL_EL2` timer access enabled, `CPTR_EL2` un-trapped).
4. Enable FP/NEON (`CPACR_EL1.FPEN = 0b11`).
5. Zero `.bss`, install 16-entry `VBAR_EL1` exception vector table, set 16-byte aligned SP.
6. Build identity-mapped L1/L2 page tables (1 GiB / 2 MiB blocks, strict Normal WB vs Device-nGnRnE attributes; W^X fine-grained 4 KiB split planned in Phase 4).
7. Enable MMU + D/I caches (`SCTLR_EL1`) with `MAIR_EL1` and `TCR_EL1` (40-bit PA, 39-bit VA / T0SZ=25 -> 512 GiB covers `0x1F_0000_0000`).
8. Jump to `kmain(dtb_phys)`:
   - Initialize PL011 early console → print banner.
   - Parse FDT (bounds-checked) for `/memory` and `/chosen`.
   - Initialize PMM (`mm_init`), GIC-400 (`gic_init`), ARM Generic Timer (`timer_init`).
   - Run Phase 0 self-checks for all 5 hard subsystems:
     1. USB default-deny guard (`usb_guard_self_test`) + RP1/NMEA GNSS parser check
     2. Radio kill policy (`radio_policy_init`)
     3. Software 2D NEON rasterizer benchmark stub (`gfx_init`)
     4. `NAVIMG1` RSA-2048/SHA-256 verification + lockdown audit (`lockdown_audit`)
     5. Power-fail-safe A/B KV store (`pfkv_mount` on RAM disk backend) + health monitor
   - Enter interactive UART shell (`kernel/shell.c`).

## 3. Building & Running

> **Note:** On the machine where this repository was generated, no AArch64 cross-compiler (`aarch64-elf-gcc` / `aarch64-linux-gnu-gcc` / `clang`) or `qemu-system-aarch64` was installed. Run on a Linux/WSL2 workstation or install `aarch64-none-elf` toolchain + QEMU.

### Build for Raspberry Pi 5
```sh
make TARGET=rpi5 CROSS=aarch64-none-elf-
# Produces build/rpi5/kernel_2712.img
# Copy config/config.txt + build/rpi5/kernel_2712.img + bcm2712-rpi-5-b.dtb to FAT boot partition
```

### Build & Boot on QEMU `virt`
```sh
make TARGET=qemu_virt CROSS=aarch64-none-elf-
qemu-system-aarch64 \
  -machine virt,gic-version=2 \
  -cpu cortex-a76 -smp 4 -m 1024 \
  -nographic \
  -kernel build/qemu_virt/qemu_virt.elf
```

### Sign a Kernel / Map Pack into `NAVIMG1`
```sh
python tools/sign_navimg.py keygen --priv dev_priv.pem --pub dev_pub.json
python tools/sign_navimg.py sign --priv dev_priv.pem --in build/rpi5/kernel_2712.img --out kernel.navimg --version 1 --type kernel
python tools/sign_navimg.py verify --pub dev_pub.json --in kernel.navimg --min-version 1
```

### Verify Firmware Blob Governance Manifest & Run Host Tests
```sh
python tools/verify_blobs.py
python tests/run_host_tests.py
```
