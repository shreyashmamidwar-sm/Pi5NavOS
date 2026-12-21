# Hard Subsystems Register — Phase 0 Deliverable

- **Target Hardware:** Raspberry Pi 5 (Model B, BCM2712 + RP1) — primary; Compute Module 5 (CM5, BCM2712 + RP1 + optional soldered eMMC) — industrial production target where noted.
- **Product Core Promise:** Offline navigation and GIS on a secure, responsive embedded device.
- **Dual-Track Engineering Model:**
  - **Track A (`Pi5NavOS`):** Custom freestanding AArch64 bare-metal OS kernel (implemented in this repository) — minimal attack surface, deterministic latency, software 2D NEON rasterizer, USB disabled by default, radios omitted.
  - **Track B (Hardened Linux):** Maintained mainline/Raspberry Pi Linux kernel + read-only `dm-verity` rootfs + `vc4`/`v3d` Mesa DRM/KMS + signed A/B updates + strict lockdown (`track_b/` companion configs in this repository).
- **Verification Discipline:** Every hardware fact cites an official/primary source checked during Phase 0 (`2026-12-21`). Anything not directly verified against official silicon/source documentation is explicitly marked **`UNVERIFIED`**.
- **Phase Structure:** Phase 0 delivers this register and baseline `Pi5NavOS` scaffold. Phases 1–5 dedicate one phase each to Subsystems 1–5 in risk/dependency order.

---

## Key Verified Platform Baseline (BCM2712 + RP1)

| Property | Verified Value | Primary Source |
|---|---|---|
| Main SoC | Broadcom BCM2712, quad-core Arm Cortex-A76 @ 2.4 GHz (16 nm) | [Raspberry Pi Processors Docs](https://www.raspberrypi.com/documentation/computers/processors.html) |
| Armv8 Crypto Extensions (AArch64) | `aes`, `pmull`, `sha1`, `sha2`, `crc32` (64-bit OS required; absent in 32-bit mode) | Cortex-A76 / Pi 5 `/proc/cpuinfo` feature flags; verify exact silicon stepping on target unit |
| Interrupt Controller | ARM GIC-400 (GICv2), `GICD` at `0x10_7FFF_9000` (`+0x1000` from `0x10_7FFF_8000` base), `GICC` at `0x10_7FFF_A000`, `GICH` `0x10_7FFF_C000`, `GICV` `0x10_7FFF_E000` | `raspberrypi/linux` `arch/arm64/boot/dts/broadcom/bcm2712.dtsi` (`reg = <0x0 0x7fff9000 ...>`) |
| Debug Console UART | `uart10` (PL011) at `0x7d001000` (CPU phys `0x10_7D00_1000`), `GIC_SPI 121`, exposed on 3-pin debug header (`/dev/ttyAMA10`) | `raspberrypi/linux` `bcm2712.dtsi` & [Pi 5 Hardware Docs](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html) |
| Southbridge I/O Chip | Raspberry Pi RP1 (`1de4:0001`), linked to BCM2712 via PCIe Gen 2 ×4; MMIO BAR1 (4 MiB, `0x40000000` internal -> mapped around `0x1F_0000_0000` or `0x1C_0000_0000` depending on firmware/outbound window) | [RP1 Peripherals Datasheet](https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf), `raspberrypi/linux` `rp1_pci.c` |
| BCM2712 Public Datasheet | **Not publicly released** (restricted/NDA; no public low-level register manual for BCM2712, VideoCore VII, or HVS) | Raspberry Pi engineering statements on official forums; upstream Linux/Mesa drivers serve as reference |
| RP1 Public Datasheet | **Publicly available** (`rp1-peripherals.pdf`) covering USB, GPIO, UART, SPI, I2C, MIPI, Ethernet, SDIO/MSHC | [datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf](https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf) |
| Boot Flow | ROM → SPI flash EEPROM (`pieeprom.bin`) → embedded firmware (NO external `bootcode.bin`, NO `start4.elf`/`fixup4.dat` on SD) → `config.txt` / `boot.img` → kernel (`kernel_2712.img`) | [Raspberry Pi Boot Flow Docs](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html), `raspberrypi/rpi-eeprom` |
| Wireless Combo Chip | Infineon (Cypress/Broadcom) CYW43455 (802.11ac + BT 5.0/BLE); WLAN on BCM2712 `sdio2` (UHS-DDR50, 4-bit), BT on `uarta` (4-wire RTS/CTS UART, max 3 Mbaud, `shutdown-gpios = <&gio 29>`) | `raspberrypi/linux` `arch/arm64/boot/dts/broadcom/bcm2712-rpi-5-b.dts` |
| Storage Controllers | `sdio1` (`1000fff000.mmc`, `brcm,bcm2712-sdhci` / `sdhci-brcmstb`): microSD (SDR104) on Pi 5; soldered eMMC (16/32/64 GB, HS200/HS400 — verify CQE stability) on CM5 | `raspberrypi/linux` `bcm2712.dtsi`, `bcm2712-rpi-cm5`, CM5 datasheet |
| Discrete TPM | None onboard by default; external Infineon OPTIGA SLB 9670/9672/9673 over SPI/I2C supported on Linux 6.12+ | Infineon / Linux `tpm_tis_spi` & `tpm_i2c` docs |
| BCM2712 IOMMU | `brcm,bcm2712-iommu` exists (display/internal paths); **no generic VFIO/arbitrary PCIe device isolation** on external slot | `raspberrypi/linux` / upstream mailing lists (`lwn.net`) |

> [!WARNING]
> **Critical Correction vs. Legacy Pi 4 Assumptions:**
> 1. **Do NOT use Pi 4 `VL805` mailbox firmware-load flow** — Pi 5 USB xHCI sits inside the RP1 over PCIe 2.0 ×4.
> 2. **Do NOT assume `start4.elf` / `fixup4.dat` exist on Pi 5 boot media** — their functionality is absorbed into the SPI EEPROM image.
> 3. **Do NOT assume per-port USB VBUS control** — Pi 5 onboard USB ports advertise LPSM to Linux but share **ganged VBUS power** (`uhubctl` v2.6.0+ required; cutting power cuts all ports). Verify on schematic/revision (`UNVERIFIED` on non-standard CM5 carrier boards).
> 4. **Do NOT assume GICv3** — BCM2712 uses **GIC-400 (GICv2)**; third-party blogs claiming GICv3/ITS for BCM2712 are inaccurate.

---

## Firmware-Blob Governance (Applies to ALL Subsystems)

All binary blobs shipped or loaded by either Track A or Track B are tracked in [`governance/firmware_inventory.json`](../governance/firmware_inventory.json) and verified by [`tools/verify_blobs.py`](../tools/verify_blobs.py).

| Blob / Artifact | Subsystem | Where Loaded | Licence / Redistribution | Verification & Status |
|---|---|---|---|---|
| `pieeprom.bin` (BCM2712 SPI EEPROM) | Boot / SoC / Secure Boot | Onboard SPI flash (ROM loads it) | Proprietary binary, redistributable unmodified per `raspberrypi/rpi-eeprom` license terms (verify exact release `LICENSE` before commercial shipping) | Version pinned by git commit + SHA-256; hash **`UNVERIFIED`** until release image fetched and pinned in build CI |
| `recovery.bin` (BCM2712) | Secure Boot provisioning | `rpiboot` / recovery only | Proprietary, `raspberrypi/usbboot` / `rpi-eeprom` terms | Counter-signed with customer RSA-2048 key once OTP fused; hash **`UNVERIFIED`** until pinned |
| `brcmfmac43455-sdio.bin` | WiFi (Track B only) | Kernel `brcmfmac` → CYW43455 RAM | `LICENCE.broadcom_bcm43xx` / `LICENCE.cypress` — unmodified redistribution allowed with license bundled; no modification/disassembly | Omitted in Track A (`CONFIG_ENABLE_RADIOS=0`). Hash **`UNVERIFIED`** until exact `linux-firmware` / `firmware-brcm80211` commit pinned |
| `brcmfmac43455-sdio.clm_blob` | WiFi regulatory (Track B only) | Kernel `brcmfmac` → CYW43455 | `LICENCE.cypress` / Broadcom CLM terms (verify exact country-domain redistribution rights) | Required to avoid Country 99/NO-IR fallback; hash **`UNVERIFIED`** until pinned |
| `brcmfmac43455-sdio.txt` (NVRAM) | WiFi board RF cal (Track B only) | Kernel `brcmfmac` | Board calibration data (`raspberrypi/firmware-nonfree`); verify exact `bcm2712`/Pi 5 symlink `raspberrypi,5-model-b.txt` | Hash **`UNVERIFIED`** until pinned |
| `BCM4345C0.hcd` | Bluetooth (Track B only) | BlueZ / HCI UART → CYW43455 | `LICENCE.broadcom_bcm43xx` / `LICENCE.cypress` | Disabled unless feature requires BT; hash **`UNVERIFIED`** until pinned |
| VideoCore / V3D Firmware | GPU / Display | Embedded in `pieeprom.bin` (Pi 5); no standalone `start4.elf` on SD | Included in SPI EEPROM release | No separate SD blob on Pi 5; Mesa `v3d`/`v3dv` userspace is open source (MIT) |
| RP1 Internal Cortex-M3 Firmware | RP1 I/O | Internal RP1 ROM/SRAM initialized by bootloader | Proprietary inside RP1 silicon/EEPROM (`UNVERIFIED` whether any patch blob is pushed by newer `pieeprom.bin` releases) | Track `pieeprom.bin` changelog per release |

**Mandatory Governance Process:**
1. **Pinning:** Every blob is pinned to an immutable upstream release tag + commit hash + SHA-256 digest in `governance/firmware_inventory.json`. Builds fail closed if any hash mismatches or remains `UNVERIFIED` in production builds (`verify_blobs.py --strict`).
2. **Build-time verification:** CI computes SHA-256 before embedding into `boot.img`, `pieeprom.bin`, or `dm-verity` rootfs image and records the SBOM manifest.
3. **Boot-time verification:**
   - Track B: `pieeprom.bin` verified by BCM2712 Boot ROM; `boot.img` verified by `pieeprom.bin` via `boot.sig` (RSA-2048 + SHA-256); `/lib/firmware/*` resides on the `dm-verity`-protected read-only rootfs.
   - Track A: `NAVIMG1` container verified via RSA-2048 + SHA-256 (`security/boot_verify.c`) before loading kernel/map assets; zero WiFi/BT blobs present.
4. **Vulnerability monitoring & update SLA:** Automated weekly watch on `raspberrypi/rpi-eeprom`, `raspberrypi/linux`, `linux-firmware`, Infineon security advisories (CYW43455), and NVD/CVE feeds. Critical (CVSS ≥ 9.0 or remotely exploitable radio/boot flaw) → triage ≤ 48 h, signed A/B rollback-safe patch ≤ 14 days (if field-updatable).

---

## Subsystem 1: USB (Phase 1)

### (a) Why it is hard on Raspberry Pi 5
- Unlike Pi 1–3 (on-SoC DWC2) and Pi 4 (external VL805 PCIe controller needing a VideoCore mailbox firmware-load notification), the Pi 5 places **two identical Synopsys `dwc_usb3` v3.30b xHCI 1.2 host controllers** inside the **RP1** southbridge (`0x1de4:0001`), reached from BCM2712 over a **PCIe Gen 2 ×4** link.
  - *Source:* [RP1 Peripherals Datasheet Ch. 5 (USB)](https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf).
- Bring-up order is strictly: **BCM2712 PCIe root complex** → **RP1 enumeration & BAR setup** (`BAR1` 4 MiB MMIO; `usbhost0_cfg` APB `0x40160000`, `usbhost1_cfg` APB `0x40164000`) → **MSI-X / GIC-400 interrupt routing** → **xHCI host controller init** (each controller: 1× USB 2.0 PHY + 1× USB 3.0 PHY, 64 device slots, 64 periodic endpoints, 4 interrupt vectors; no ACA/debug port/VBUS sensing/device mode).
- DMA over PCIe requires careful `dma-ranges` window setup and non-coherent cache maintenance (`dc civac` / `dc ivac` + `dsb sy`) — generic VFIO/IOMMU isolation for external DMA masters is **not** available (`UNVERIFIED` whether RP1 internal DMA masters are strictly isolated by `iommu5` from arbitrary system RAM in bare-metal mode).
- Onboard USB port power is **ganged** across all 4 ports on Pi 5 (false per-port LPSM advertisement reported by `uhubctl`).
- **Exact source verification status:** RP1 datasheet confirms xHCI v1.2, `dwc_usb3` v3.30b, 64 slots/endpoints, 4 IRQs/controller, `0x40160000`/`0x40164000`. Exact PCIe outbound window configuration sequence when firmware does *not* pre-initialize PCIe (`pci_enable_link` / clock / reset timings on BCM2712) has no public BCM2712 datasheet (`UNVERIFIED` — must derive from `raspberrypi/linux` `pcie-brcmstb.c`).

### (b) Dual-Track Plan
- **Product-level mitigation (EVALUATE FIRST):** Route **GNSS → RP1 UART**, **IMU → RP1 SPI/I2C**, **Touch → RP1 I2C** via the 40-pin header / CM5 carrier board (`drivers/bus/rp1_io.c` + `drivers/gnss/nmea_uart.c` in this repo). This allows shipping the entire offline GIS/navigation product **with USB disabled**.
- **Track A (`Pi5NavOS`):**
  1. Rely on `pieeprom.bin` early init where possible OR implement BCM2712 `pcie-brcmstb` root complex driver (BAR setup, MSI/MSI-X, cache-coherent/non-coherent DMA bounce allocator).
  2. RP1 endpoint init (`1de4:0001`, clock/reset blocks, AXI fabric, PCIe BAR mapping).
  3. Full xHCI 1.2 driver (DCBAA, Command Ring, Event Ring, Transfer Rings, TRB state machines, interrupter throttling, hub support, USB 2/3 link recovery, slot context error handling).
  4. Only required classes: HID (optional), CDC-ACM (only if GNSS not on UART), MSC (avoid if possible; signed update pack only).
  - *Delivered in Phase 0 scaffold:* `drivers/usb/xhci_guard.c` — bounds-checked descriptor parser & default-deny VID/PID/class allowlist ready to sit in front of any xHCI enumerator.
- **Track B (Hardened Linux):**
  - Use maintained `pcie-brcmstb`, `rp1`, `xhci-hcd`.
  - Compile only needed class drivers (`CONFIG_USB_ACM`, minimal `HID`; exclude exotic network/audio/debug/storage gadget drivers unless required).
  - Default-deny authorization via udev (`authorized_default=0`) + strict VID/PID + interface-class allowlist (`track_b/udev-usb-allowlist.rules`).
  - No automount (`udisks2` absent); kernel lockdown (`lockdown=confidentiality`).
  - Disable unused ports via Device Tree / `uhubctl` (bearing in mind ganged VBUS on Pi 5 — design per-port MOSFET load switch on CM5 carrier board for true isolation).

### (c) Security Risks & Attacker Model
- **Physical attacker / rogue peripheral:** BadUSB (keyboard injection disguised as charger/GNSS), malicious/oversized USB descriptors (integer overflow in `wTotalLength`, `bLength=0` infinite loops, hub recursion bombs), DMA attacks via PCIe/Thunderbolt (external M.2 slot has no generic IOMMU isolation), VBUS back-powering / ESD surges.
- **Mitigations:** Disable USB entirely in production if UART/SPI/I2C covers sensors; default-deny allowlist; strict descriptor length/recursion checks (max hub depth ≤ 3, max descriptors, max config size); fuzz parser with AFL++/libFuzzer; physical port plugs/epoxied enclosure or carrier board without exposed USB.

### (d) Failure Modes & Recovery Behavior
- **Stalled endpoint / halted ring / xHCI Host Controller Error (`HSE`):** Reset endpoint → reset device slot → disable/re-enable port → full xHCI reset (max 3 retries with exponential backoff) → quarantine port and fall back to degraded mode (alert user; UART GNSS unaffected).
- **RP1 PCIe link drop (`AER`/uncorrectable):** Log telemetry, trigger watchdog-guarded soft reset (since RP1 hosts GPIO/Ethernet/USB, loss of RP1 requires clean reboot).
- **Over-current / VBUS brownout:** All 4 Pi 5 ports share ganged power; brownout can drop all USB devices simultaneously (further reason to keep GNSS/IMU/Touch off USB).

### (e) Test Plan
- **Unit:** Descriptor parser boundary tests (`bLength=0`, `bLength=1`, `bLength > remaining`, `wTotalLength` mismatch, hub depth > max).
- **Integration:** Enumeration across USB 2.0 LS/FS/HS and 3.0 SS devices; CDC-ACM GNSS sustained stream; HID input latency.
- **Fuzz:** Mutated device/config/BOS/string descriptors via libFuzzer / Facedancer / `tests/fuzz_usb_desc.py` (10,000+ cases).
- **Fault injection:** Mid-transfer physical disconnect, hub power-cycle, synthetic VBUS glitch/brownout, hub chaining (depth 1–5).
- **Endurance:** 72-hour continuous hot-plug storm + full-duplex transfer soak checking zero memory/TRB leaks and zero kernel panics.

### (f) Recommendation & Effort Estimate
- **Product-level (UART/SPI/I2C sensors, USB disabled):** **AVOID USB in production** — **2–3 person-weeks** for RP1 UART/SPI/I2C + NMEA/IMU/Touch drivers.
- **Track B (Hardened Linux USB):** **REUSE** — **3–5 person-weeks** (allowlist, kernel pruning, fuzz harness, 72 h soak).
- **Track A (Custom PCIe + RP1 + xHCI + classes):** **AVOID** unless USB is a hard contractual requirement — **18–30 person-weeks** (PCIe/MSI/DMA: 5–8 pw; RP1 bring-up: 2–3 pw; xHCI + hubs + recovery: 8–13 pw; classes + fuzzing + 72 h hardware soak: 3–6 pw).

### (g) Fallback Design (if USB is descoped)
- GNSS on RP1 UART0/UART2 (`NMEA-0183` / `UBX`), IMU on RP1 SPI0 or I2C1, capacitive touch on RP1 I2C, map updates via signed A/B SD/eMMC image or internal maintenance pogo-pins (unlocked only in factory jig mode).

---

## Subsystem 2: WiFi and Bluetooth (Phase 2)

### (a) Why it is hard on Raspberry Pi 5
- Onboard radio is the **Infineon (formerly Cypress/Broadcom) CYW43455** single-chip combo module (dual-band 802.11ac + Bluetooth 5.0/BLE), retained from Pi 4 but powered via a dedicated switched rail managed by the Renesas DA9091 PMIC.
  - *Source:* `raspberrypi/linux` `bcm2712-rpi-5-b.dts`, [Raspberry Pi 5 Product Info](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html).
- **Split host buses:**
  - **WiFi (WLAN):** BCM2712 **`sdio2`** (4-bit SDIO, UHS-DDR50, `vmmc-supply = <&wl_on_reg>`, `compatible = "brcm,bcm4329-fmac"`).
  - **Bluetooth:** BCM2712 **`uarta`** (4-wire high-speed UART with hardware RTS/CTS, 96 MHz refclk, max 3 Mbaud, `shutdown-gpios = <&gio 29>`).
  - *Note:* Community reports on OpenWrt/bcm2712 note occasional `HT Avail timeout` SDIO hangs on AP+STA churn requiring cold power-cycle — verify on target kernel version (`UNVERIFIED` whether resolved in latest `rpi-6.18.y`).
- **Proprietary FullMAC firmware & regulatory blobs:** Requires `brcmfmac43455-sdio.bin`, `.clm_blob` (missing CLM drops radio to Country 99/NO-IR), `.txt` (NVRAM calibration, board-qualified symlinks e.g. `raspberrypi,5-model-b.*`), and `BCM4345C0.hcd` for BT.
- **Protocol surface:** 802.11 management frames, WPA2/WPA3-SAE, 4-way handshake, DFS/regulatory enforcement, and BLE/GAP/GATT stacks are huge, historically vulnerability-rich state machines.

### (b) Dual-Track Plan
- **Track A (`Pi5NavOS`):** Implementing 802.11 + WPA3 + BT from scratch is **NOT realistic for a product (AVOID)**. Evaluated alternatives:
  1. **Option 1 (Recommended for Track A core SKU): No radios — offline-only.** Updates via signed physical media (verified `NAVIMG1` pack on SD/eMMC). Zero RF attack surface, zero radio firmware blobs, smallest FCC/CE scope (unintentional radiator only).
  2. **Option 2 (Recommended if OTA map updates are required): External pre-certified WiFi coprocessor** (e.g., ESP32-C6 / nRF7002 class) speaking a minimal, length-prefixed, authenticated framing protocol (ChaCha20-Poly1305/Ed25519 or HMAC-SHA256 + monotonic nonce) over **RP1 UART or SPI**. Keeps full TCP/TLS/802.11 complexity off the navigation host CPU (`drivers/radio/radio_policy.c` defines this envelope stub).
  3. **Option 3: Pre-certified cellular modem** (LTE-M/Cat-1 via AT/MBIM over UART/USB) — higher BOM/subscription/antenna complexity; use only for remote field telemetry without WiFi APs.
- **Track B (Hardened Linux):**
  - Maintained `brcmfmac` + `hci_uart` with **pinned** firmware blobs inside `dm-verity` rootfs.
  - Client (STA) mode only; AP/monitor/P2P disabled; WPS off; **WPA3-SAE** preferred (WPA2-CCMP fallback only if required by customer fleet).
  - Default-deny `nftables` (`track_b/nftables.conf`): outbound TCP 443 to pinned map-update endpoint only; zero unsolicited inbound listeners.
  - `rfkill` soft-block by default + hardware kill switch pulling `WL_ON`/`BT_ON` power rail low on carrier board (`CM5` variant without wireless module is ideal for air-gapped SKUs).
  - Bluetooth disabled (`dtoverlay=disable-bt`) unless explicitly required; if enabled, LE Secure Connections (Numeric Comparison/Passkey), no Just Works, no discoverable mode in normal operation.
  - Mutual TLS 1.3 or TLS 1.3 with SPKI certificate pinning (with dual backup pin for rotation) for map update server.

### (c) Security Risks & Attacker Model
- **Remote / RF-adjacent attacker:** CYW43455 **FullMAC firmware bugs** (e.g. historic Broadcom/Cypress WiFi SoC memory corruption — Broadpwn-class — executes on the radio ARM core *outside* host kernel visibility!), evil-twin APs, deauth/disassoc DoS, KRACK/Dragonblood-style downgrade attacks, BLE spoofing/MITM.
- **Explicitly outside host control:** Zero-day execution inside closed-source CYW43455 firmware; host isolation is limited to **SDIO/UART protocol boundary** (and DMA restrictions — confirm SDIO2 DMA cannot corrupt arbitrary kernel memory on BCM2712; `UNVERIFIED` without hardware IOMMU audit). Also RF jamming/deauth DoS cannot be prevented in software.

### (d) Compliance & Regulatory (FCC/CE)
- **CM5 wireless module** holds modular approvals including **FCC ID `2ABCB-RPICM5`** and CE EMC/radio declarations (official Product Information Portal: [pip.raspberrypi.com](https://pip.raspberrypi.com); exact grantee/antenna conditions for your carrier enclosure must be verified against the final grant).
- **Pre-certified module advantage:** Using the module with an approved antenna keeps intentional-radiator testing scoped to spot-check/colocation/SAR + unintentional-radiator EMC (Part 15B / EN 55032), rather than full modular FCC/RED certification. Adding a non-approved external antenna invalidates the modular grant.
- **No-radio CM5 Lite/non-wireless SKU:** Eliminates intentional-radiator FCC/CE/RED RF certification completely.

### (e) Failure Modes & Recovery Behavior
- **Firmware crash / SDIO `HT Avail timeout`:** Trigger `WL_ON` GPIO power-cycle (dedicated PMIC rail on Pi 5), reload pinned firmware, exponential backoff (max 3 resets) → fail offline with UI status indicator; **never block navigation loop**.
- **AP loss / roaming failure:** Fall back seamlessly to cached offline vector maps (core promise unaffected).
- **Regulatory blob missing (Country 99 lock):** Refuse TX, emit governance alert, remain offline.

### (f) Test Plan
- **Unit:** Coprocessor frame parser & replay-counter rejection; TLS pin verification (expired, mismatched, backup pin).
- **Integration:** Multi-AP roaming, captive portal detection, sudden link drop mid-map-download (resumable + atomic hash verify).
- **Hostile network / Fuzz:** Evil-twin SSID, forged deauth flood, WPA downgrade attempt, malformed DHCP/DNS/TLS packets, fuzzing of any exposed socket/coprocessor frame parser.
- **Firmware recovery:** Forced SDIO fault / hung radio core recovery timing.
- **Offline verification:** Confirm zero RF emissions & zero sockets listening when `dtoverlay=disable-wifi`, `dtoverlay=disable-bt` (or non-wireless SKU) active.

### (g) Recommendation & Effort Estimate
- **Track A (In-kernel WiFi/BT stack):** **AVOID** (unrealistic: **100+ person-weeks**, ongoing CVE burden, regulatory risk).
- **Track A Option 1 (Offline-only, no radios):** **BUILD/OMIT** — **<1 person-week** (kill switch + policy enforcement + signed physical media workflow).
- **Track A Option 2 (External coprocessor over UART/SPI):** **REUSE/BUILD glue** — **4–7 person-weeks** (authenticated framing, OTA state machine, fault recovery).
- **Track B (Hardened Linux `brcmfmac` + pinned blobs):** **REUSE** — **4–6 person-weeks** (firewall, WPA3, TLS pinning, hostile-RF tests, blob governance).

### (h) Fallback Design (if WiFi/BT descoped)
- Ship non-wireless **CM5** SKU (no CYW43455 populated, no RF blobs, lower BOM and certification cost). Deliver map packs and signed OS updates via verified physical media (`NAVIMG1` / signed pack on SD/USB service cradle).

---

## Subsystem 3: GPU Acceleration (Phase 3)

### (a) Why it is hard on Raspberry Pi 5
- **VideoCore VII (V3D 7.1, 800 MHz–960 MHz per product brief / `UNVERIFIED` exact max boost clock per stepping)** lacks a **public official register map, ISA manual, or HVS (Hardware Video Scaler) / PixelValve datasheet** — Broadcom holds specs under NDA.
  - *Source:* Raspberry Pi engineering responses; [Mesa V3D Docs](https://docs.mesa3d.org/drivers/v3d.html) ("the driver is the documentation").
- Open-source Linux support splits across **two kernel DRM drivers** (`v3d` for 3D rendering queues, `vc4` for display scanout/HVS) plus Mesa `v3d` (Gallium3D, OpenGL ES 3.1), `v3dv` (Vulkan 1.2/1.3), and `kmsro` buffer sharing.
- Writing a bare-metal V3D 7.1 driver + shader compiler + display composer without NDAs is high-risk, fragile across firmware updates, and difficult to maintain.

### (b) Dual-Track Plan
- **Track A (`Pi5NavOS` — Full GPU driver: AVOID; Software 2D NEON: BUILD):**
  - Linear framebuffer (`drivers/fb/framebuffer.c`) provided by boot firmware / `simplefb` (double-buffered, VSync-aware when display mailbox available).
  - Custom C + **AArch64 NEON SIMD** 2D rasterizer (`gfx/raster2d.c`, `gfx/raster2d_neon.c`): tile fills, Porter-Duff alpha blend, integer/AA lines, polygon scanline fills, 8×8/atlas glyph blit, dirty-rect partial redraw, `CNTPCT_EL0` per-frame budget timer.
  - **Target resolution & frame rate (HYPOTHESIS — `UNVERIFIED` until benchmarked on real Pi 5 hardware):**
    - On 4× Cortex-A76 @ 2.4 GHz (sustained throttled ~1.5 GHz conservative target) with NEON SIMD:
      - `800×480` (5″–7″ embedded GPS panel, 1.5 MiB RGBA8888): **60 fps feasible** (target ≤ 8 ms/frame raster + ≤ 2 ms blit on 2–3 worker cores with cached tile layers).
      - `1280×720` (3.7 MiB RGBA8888): **30–60 fps feasible** with dirty-rect caching and pre-rasterized road/polygon tile cache; worst-case dense city full-screen re-tessellation may drop to 20–30 fps.
      - `1920×1080` (8.3 MiB RGBA8888): **15–30 fps software-only** full redraw; 60 fps **panning** achievable via pre-rendered offscreen tile blit (`memcpy` bandwidth ~10–15 GB/s DRAM — **`UNVERIFIED`** exact Pi 5 LPDDR4X effective rate; measure in Phase 3!).
    - *Benchmark plan:* `gfx-bench` command in `kernel/shell.c` measures fill, alpha-blend, line batch, dense vector tile replay, and label blit at cold + thermally soaked clocks (80–85 °C throttle point).
- **Track B (Hardened Linux — DRM/KMS + Mesa, no heavy desktop):**
  - `dtoverlay=vc4-kms-v3d-pi5,cma-256` (or `cma-512` for 1080p+/4K multi-layer; verify exact OS default CMA size — **`UNVERIFIED`** as it varies by RAM/kernel release).
  - Renderer comparison:
    | Renderer | Pros | Cons | Fit |
    |---|---|---|---|
    | Custom C tile renderer + GLES/Vulkan | Smallest code, predictable VRAM, deterministic frame times | More up-front work for curves/AA | **Best for Track B map core** |
    | Cairo / Skia (SW or GL backend) | Mature AA paths, gradients, clipping | Large C++ footprint (Skia) / slower SW CPU paths (Cairo) | Good rapid prototype |
    | OpenGL ES 3.1 (`v3d` Mesa) | Hardware pan/zoom/rotation, low CPU power at 1080p60 | Shader/Mesa attack surface & CMA pressure | **Best for smooth 1080p+ GPU mode** |
  - **Text shaping & labels:** HarfBuzz (complex scripts/bidi) + FreeType (hinted outlines) → packed RGBA/SDF glyph atlas in GPU/RAM cache, screen-space collision grid.
  - **Tile cache:** Bounded LRU (e.g., 128–256 MiB RAM, 64–128 MiB textures inside CMA/VRAM budget).
  - **CMA memory budget (example 4 GiB Pi 5 / CM5, `cma-256`):** Double/triple scanout buffers (~25 MiB @ 1080p32), tile atlas (~64 MiB), glyph atlas (~8 MiB), command/shader buffers (~32 MiB), ~127 MiB headroom for camera/video/fragmentation.
  - **Mandatory fallback:** Automatic watchdog-detected fallback from GLES (`v3d`) → Track A / Skia / Pixman software rasterizer on `vc4` dumb-buffer scanout if GPU hangs or driver fails to init.

### (c) Security Risks & Attacker Model
- **Risks:** Untrusted vector map styles/glyphs or malformed shaders causing GPU hangs/DoS or Mesa compiler memory corruption; unrestricted `/dev/dri/renderD128` allowing unauthorized processes to submit jobs or exfiltrate GPU buffers; CMA exhaustion OOM DoS.
- **Mitigations:** Single dedicated renderer process with restricted `renderD*` group/MAC (`seccomp-bpf` + read-only filesystem); **no untrusted user-supplied shaders** (precompiled/pinned SPIR-V or static GLSL); strict bounds on tile geometry/vertex counts and glyph bitmap sizes; DRM job timeout & reset recovery.

### (d) Failure Modes & Recovery Behavior
- **GPU hang / V3D reset timeout (`sched` timeout):** Kernel DRM resets V3D job queue; after 2 consecutive resets within 30 s, userspace switches cleanly to **software rasterizer** on dumb framebuffer (`vc4`) and logs fault.
- **Thermal throttling (80–85 °C):** Dynamic level-of-detail (LOD) reduction, cap target fps 60 → 30 fps, disable MSAA/tilt blur, keep labels legible.
- **CMA fragmentation / allocation failure:** Evict LRU textures first, downscale cache tier, alert user if degraded.

### (e) Test Plan
- **Benchmark / Endurance:** Sustained 60 fps pan/zoom trace (2 h), worst-case dense city tiles (e.g., Tokyo/NYC road+building density), label collision stress (10,000 POIs), thermal soak without fan to trigger throttling (verify frame budget holds with LOD fallback), forced GPU hang injection verifying <2 s switch to software fallback.
- **Security:** Fuzz vector tile decoder (PBF/MVT) + FreeType/HarfBuzz font parser with malformed fonts/tiles.

### (f) Recommendation & Effort Estimate
- **Track A (Full VideoCore VII / V3D 7.1 driver):** **AVOID** (**50–100+ person-weeks**, NDA-blocked, fragile).
- **Track A (NEON 2D software tile rasterizer on linear FB):** **BUILD** — **6–10 person-weeks** (raster primitives, vector tiles, glyph atlas, benchmarks, dirty-rect engine).
- **Track B (DRM/KMS + Mesa `v3d`/`vc4` + GLES 3.1 + SW fallback):** **REUSE** — **8–14 person-weeks** (custom renderer + HarfBuzz/FreeType + fallback + thermal tuning).

### (g) Fallback Design (if GPU acceleration is descoped)
- Ship Track A / Track B with **software 2D NEON rasterizer** rendering to `simplefb` / `vc4` dumb buffer on an `800×480` or `1280×720` panel (30–60 fps cached pan/zoom, zero shader/V3D attack surface).

---

## Subsystem 4: Secure Boot (Phase 4)

### (a) Why it is hard on Raspberry Pi 5
- Boot chain on Pi 5 (BCM2712):
  1. **BCM2712 Boot ROM** (immutable silicon, holds Raspberry Pi ROM public key + checks OTP customer key hash).
  2. **SPI Flash EEPROM bootloader (`pieeprom.bin`)** — dual-signed/verified against Raspberry Pi ROM key and (once OTP fused) customer RSA-2048 key hash. Absorbs `start*.elf` duties on Pi 5.
  3. **`boot.img` + `boot.sig`** — FAT ramdisk image containing `config.txt`, kernel (`kernel_2712.img`), DTBs, and initramfs; verified by `pieeprom.bin` via RSA-2048 PKCS#1 v1.5 + SHA-256 (`rpi-eeprom-digest` format with `ts:` and `rsa2048:`).
  4. **Kernel & RootFS** — **TRUST GAP** unless *you* verify rootfs (`dm-verity` root hash locked inside signed `boot.img` initramfs) or verify next-stage payloads in Track A.
  - *Sources:* [Raspberry Pi Security Architecture](https://www.raspberrypi.com/documentation/computers/security.html), [`raspberrypi/usbboot` `secure-boot-recovery5`](https://github.com/raspberrypi/usbboot/tree/master/secure-boot-recovery5), [`raspberrypi/rpi-eeprom`](https://github.com/raspberrypi/rpi-eeprom).
- **OTP fusing is IRREVERSIBLE:** `program_pubkey=1`, `revoke_devkey=1`, `program_jtag_lock=1`, and `program_arb=1` permanently alter BCM2712 OTP fuses. Losing the RSA-2048 private key **permanently bricks the fleet**.

### Chain-of-Trust Diagram (and Exact Trust Gap)

```mermaid
flowchart TD
    ROM["Stage 1: BCM2712 Boot ROM (Immutable Silicon)\nRoot key hash in OTP"] -->|"Verifies signature"| EEPROM["Stage 2: SPI Flash pieeprom.bin\n(Contains embedded firmware; NO start4.elf)"]
    EEPROM -->|"Verifies RSA-2048 + SHA-256\nvia boot.sig (SIGNED_BOOT=1)"| BOOTIMG["Stage 3: boot.img (FAT Ramdisk)\nconfig.txt + kernel + DTB + initramfs"]
    BOOTIMG -->|"TRUST GAP ENDS HERE FOR RPI HW\nSoftware must enforce next hops"| NEXT{"Track A vs Track B"}
    NEXT -->|"Track B: Hardened Linux"| VERITY["Stage 4B: Signed kernel/initramfs\npins dm-verity root hash → RO RootFS\n+ A/B slot selector + TPM/SE attestation"]
    NEXT -->|"Track A: Pi5NavOS"| NAVIMG["Stage 4A: NAVIMG1 RSA-2048 + SHA-256\nverify map packs, plugins & A/B slot\n+ monotonic ARB check"]
    VERITY --> DATA["Encrypted Data Partition\n(dm-crypt; key sealed to TPM/SE if fitted)"]
    NAVIMG --> DATA2["CRC32C A/B Power-Fail KV Store\n(gnss tracks, config, health)"]
```

### (b) Dual-Track Plan
- **Track B (Hardened Linux):**
  - Enable `SIGNED_BOOT=1` in `pieeprom.bin` (`track_b/boot.conf.prod`), `boot_ramdisk=1` in `config.txt` (`track_b/config.txt.prod`), sign `boot.img` with offline RSA-2048 key (`boot.sig`).
  - Pack kernel + DTB + minimal initramfs + **pinned `dm-verity` root hash** (and optionally FIT image signature inside `boot.img` for defense-in-depth).
  - Read-only `squashfs`/`erofs` rootfs verified by `dm-verity` (corruption → panic/reboot to fallback slot).
  - **A/B atomic updates** (e.g., RAUC/Mender style): two `boot.img`+rootfs slots, `tryboot` flag switch (`reboot 0 tryboot`), commit only after health self-test passes, automatic rollback on boot failure (within ARB bounds).
- **Track A (`Pi5NavOS`):**
  - `boot.img` contains signed `kernel_2712.img` + DTB + `config.txt` (verified by Pi 5 EEPROM).
  - `Pi5NavOS` enforces **next-stage verification** using `NAVIMG1` (`security/boot_verify.c`, `security/rsa2048.c`, `security/sha256.c`, `tools/sign_navimg.py`): RSA-2048 PKCS#1 v1.5 + SHA-256 + magic/length/bounds check + monotonic `arb_version` anti-rollback check against OTP/SE/persistent counter interface. Fail-closed on any error.

### Key Management, Rotation, Revocation & Rollback
- **Offline key generation:** Generate RSA-2048 signing key on an **air-gapped HSM** (FIPS 140-3 Level 3 preferred, PKCS#11) or air-gapped signing workstation with Shamir m-of-n backup of encrypted key shares stored in geographically separate vaults. Never place private keys on developer laptops or CI runners.
- **Per-fleet vs. per-device keys:**
  - Secure boot `CUSTOMER_PK_HASH` is typically **per-fleet / per-product-line** (shared across devices so one signed OTA serves the fleet; *optional* per-device identity key lives in external TPM 2.0 / secure element for TLS/mTLS & encryption).
  - **Key rotation limit (OTP):** Because BCM2712 OTP burns a single `CUSTOMER_PK_HASH`, **you CANNOT rotate the root RSA-2048 EEPROM key after fusing**. (Two-tier mitigation: keep the OTP root key strictly offline to sign *only* `pieeprom.bin` and a secondary intermediate `boot.img` / `NAVIMG1` verifier key; rotate intermediate keys via signed bootloader/kernel updates.)
  - **Revocation limit:** You cannot revoke the OTP-fused root key on shipped hardware. If compromised, attackers can sign arbitrary images for devices sharing that key. Revocation of *intermediate* keys works only by pushing a newer signed bootloader/kernel carrying a higher anti-rollback version (`program_arb=1` for bootloader).
- **Device states:** `DEV` (unfused, UART/JTAG open, test keys only) → `PRE-PROD` (`boot_ramdisk=1` + signed `boot.img` tested **without** fusing OTP) → `PROD` (OTP `program_pubkey=1`, `revoke_devkey=1`, `program_jtag_lock=1`, `program_arb=1`, `BOOT_UART=0`, `uart_2ndstage=0`).
- **Anti-Rollback (ARB) Support:**
  - `raspberrypi/usbboot` documents **`program_arb=1`** advancing the BCM2712 bootloader anti-rollback version in OTP ("typically up to 8 versions" per `usbboot` docs — **exact max bit count for BCM2712 OTP ARB counter is `UNVERIFIED` against silicon fuse map**; confirm in target `rpi-eeprom` release notes before relying on >8 revocations!).
  - **For OS/map-pack ARB:** Hardware OTP cannot burn a counter per OS update. Use an **external TPM 2.0 NV monotonic counter** (`SLB 9670`/`9672`/`9673`) or **eMMC RPMB** (authenticated replay-protected counter on CM5 eMMC; Track B `mmc-utils` / OP-TEE seam, verify exact key-provisioning one-time write!). Without TPM/RPMB, a software counter on writable flash is tamperable by an attacker with offline disk write access.

### Hardware Root of Trust (External TPM 2.0 / Secure Element)
- No onboard TPM on Pi 5/CM5.
- **Recommended part:** **Infineon OPTIGA TPM SLB 9673 (I2C)** or **SLB 9670/9672 (SPI)** — supported on Linux 6.12+ (`tpm_i2c_infineon` / `tpm_tis_spi`).
- **Note:** BCM2712 Boot ROM **does not** natively extend PCRs into an external TPM; measured boot starts once your signed kernel/initramfs (`boot.img`) executes (hash `boot.img` + `dm-verity` root hash + config into PCRs, seal `dm-crypt` disk key to PCR policy).

### Production Lockdown
- `BOOT_ORDER`: lock strictly to internal eMMC/SD (`0xf1` / `0x1` — **remove** USB-MSD `4`, NVMe `6`, Network `2` fallbacks unless signed-update recovery explicitly requires them).
- `program_pubkey=1` (also blocks unsigned `recovery.bin` on SD/eMMC), `revoke_devkey=1`, `program_jtag_lock=1` (permanently disables VideoCore JTAG; confirm whether ARM JTAG is also fused/disabled via `enable_jtag_gpio=0` — **verify exact JTAG coverage on sacrificial Pi 5 unit; `UNVERIFIED` if VideoCore + ARM JTAG share lock bit**).
- `BOOT_UART=0`, `uart_2ndstage=0`, remove `enable_jtag_gpio`, strip serial getty/shell in Track B, compile out/lock interactive shell in Track A production builds (`CONFIG_LOCKDOWN=1`).

### Bricking Risk Mitigation & Factory Provisioning
1. **Sacrificial unit protocol (MANDATORY):** Test full signed `boot.img` flow on **unfused** dev units first (`boot_ramdisk=1`!). Then sacrifice **minimum 3 units** through: (a) fuse `program_pubkey=1` + `revoke_devkey=1`, (b) cold boot, (c) verify unsigned image rejection, (d) `tryboot` A/B update + forced rollback, (e) `program_jtag_lock=1` + `program_arb=1` verification. Only after 100% pass across sacrificial units approve factory batch.
2. **Factory provisioning:** Use `rpi-sb-provisioner` / `usbboot` `secure-boot-recovery5` on an isolated fixture with `nRPIBOOT` jumper, HSM-backed signing server (no raw key on station!), log `(board_serial, otp_status, eeprom_ver, image_hash)` per unit to manufacturing audit DB, perform post-fuse reboot + self-test verification before sealing enclosure.

### (c) Security Risks & Attacker Model
- Physical attacker swapping SD card, modifying `config.txt`/kernel/rootfs, attaching JTAG/debug UART, replaying old vulnerable signed image, offline reading/modifying writable data partition, voltage/clock glitching Boot ROM (out of scope for commodity SoC — BCM2712 fault-injection resistance is `UNVERIFIED`!).

### (d) Failure Modes & Recovery Behavior
- Tampered `boot.img` or `dm-verity` mismatch → refuse boot, trigger `tryboot`/slot-B fallback via watchdog.
- Power loss mid-update → inactive slot corrupted, active slot untouched, atomic slot flag switches *only* after full hash + signature verify.
- Lost RSA-2048 private key → **irrecoverable for fused fleet** (no recovery bypass exists by design).

### (e) Test Plan
- Boot tampered kernel, tampered initramfs, tampered `config.txt`, tampered DTB, truncated `boot.img`, wrong-key `boot.sig`, replayed old `arb_version` image, corrupted Slot B, random power-loss mid-update (100 cycles), recovery into good Slot A after 3 failed `tryboot` attempts.
- Verify `NAVIMG1` crypto tests via [`tests/test_navimg.py`](../tests/test_navimg.py).

### (f) Recommendation & Effort Estimate
- **Track B (Pi 5 Secure Boot + `boot.img` + `dm-verity` + A/B + TPM 2.0):** **REUSE + integrate** — **8–12 person-weeks** (key ceremony, `rpi-sb-provisioner`, A/B updater, TPM sealing, sacrificial board testing, fault matrix).
- **Track A (`NAVIMG1` next-stage verify + ARB + lockdown):** **BUILD** (layered atop Pi 5 hardware secure boot) — **5–8 person-weeks** (verified crypto + RPMB/TPM counter driver + HSM signing integration).

### (g) Fallback Design (if full OTP fusing/TPM is descoped)
- Keep `boot_ramdisk=1` + signed `boot.img` + `dm-verity` **without** fusing OTP on non-high-assurance prototype runs (stops casual tampering, **not** physical SD swap attacks; clearly document reduced threat model). Never drop `dm-verity` + checksummed A/B updates.

---

## Subsystem 5: SD / eMMC Storage (Phase 5)

### (a) Why it is hard on Raspberry Pi 5 / CM5
- **Pi 5 Model B** boots from a removable **microSD card** connected to BCM2712 **`sdio1`** (`1000fff000.mmc`, `brcm,bcm2712-sdhci` / `sdhci-brcmstb`, SDR104 up to 104 MB/s). Consumer microSD cards exhibit erratic FTL garbage collection stalls, opaque wear leveling, counterfeit capacity, and catastrophic metadata loss on sudden power cuts.
- **Compute Module 5 (CM5)** replaces the slot with soldered **eMMC** (16/32/64 GB; CM5 Lite has no eMMC and exposes SD lines to carrier board) on the same `sdio1` controller, supporting high-speed modes (HS200/HS400; note upstream issue discussions on `supports-cqe` / command queueing stability — **`UNVERIFIED`** for latest production `rpi-6.18.y`; benchmark & soak-test with and without CQE!).
- **No public BCM2712 SDHCI glue register manual** (`sdhci-brcmstb.c` in `raspberrypi/linux` is the de facto reference).
- **eMMC specifics** on CM5: `boot0`/`boot1` hardware partitions, **RPMB** (authenticated replay-protected partition requiring one-time key provisioning), `TRIM`/`DISCARD`, `EXT_CSD` health registers (`DEVICE_LIFE_TIME_EST_TYP_A/B`, `PRE_EOL_INFO`).

### (b) Dual-Track Plan
- **Track A (`Pi5NavOS`):**
  - BCM2712 SDHCI controller driver (`drivers/storage/sdhci_bcm2712.c` — single-block PIO skeleton in Phase 0, marked `HARDWARE-UNTESTED`), card init state machine (`CMD0`/`CMD8`/`ACMD41`/`CMD2`/`CMD3`/`CMD7`/`CMD6`), 3.3 V → 1.8 V signal switching + tuning for SDR104/HS200/HS400, ADMA2/DMA cache sync, strict timeouts & reset recovery.
  - **Power-fail-safe store (`fs/powerfail_kv.c`):** dual-superblock (A/B) generation-counted, **CRC32C-checksummed append-only log/store** with atomic commit barrier, torn-write skip/recovery, write batching, wear counter, error counter, and automatic read-only degraded mode.
- **Track B (Hardened Linux):**
  - Mainline `sdhci-brcmstb` MMC driver.
  - **Read-only rootfs** (`squashfs`/`erofs` + `dm-verity`).
  - **`tmpfs`** for `/tmp`, `/run`, volatile caches, transient logs.
  - **Separate writable data partition:** **ext4 (`data=journal` or `data=ordered`, `barrier=1`, `commit=30`)** vs. **F2FS**:
    - *Justification:* For **CM5 eMMC** with small random DB WAL + GNSS logs + industrial power-loss protection, **ext4 (`barrier=1`, `errors=remount-ro`)** is recommended for mature crash recovery, predictable fsck, and lower write-amp surprise on small partitions; **F2FS** excels on raw managed-NAND large sequential/log patterns *if* TRIM and sudden-power-off recovery (roll-forward fsync) are soak-tested on the exact eMMC part. Benchmark both during Phase 5 power-cut tests!
  - **`dm-crypt` encryption on data partition:** BCM2712 Cortex-A76 implements **Armv8 `aes`/`pmull`/`sha2` instructions** (64-bit kernel required). Community-reported memory-only `cryptsetup benchmark` on Pi 5: `aes-xts 256b` ~1,055 MiB/s enc / ~1,207 MiB/s dec; `512b` ~950 / ~1,045 MiB/s (**`UNVERIFIED`** community measurement — re-measure on target CM5 with real storage I/O & without HW crypto `aes-generic` for delta!). Encryption throughput far exceeds SDR104/eMMC speeds, so CPU overhead is small.

### Endurance Budget (Worst-Case Daily Write Model)

Assumptions (**verify exact DB/log rates & chosen eMMC TBW datasheet before manufacturing**):

| Write Source | Raw Daily Volume | Policy / Mitigation | Effective Written / Day |
|---|---:|---|---:|
| GNSS track logging (1 Hz × 12 h = 43,200 pts × ~64 B) | ~2.8 MB | Batch in RAM, flush every 60 s (or 4 KiB page) | ~3.0 MB |
| GIS DB WAL / waypoints / route edits | ~15 MB | Batch transactions; `fsync` on user-save / 30 s window | ~25 MB |
| System / security / health logs | ~20 MB (uncapped) | Volatile in `tmpfs`; persist only warnings/errors + rotate (max 10 MB/day) | ~2 MB |
| OTA map pack + OS A/B updates (amortized: 1 GB/month) | ~33 MB/day | Atomic slot write, no partial rewrite churn | ~33 MB |
| **Subtotal logical writes/day** | — | — | **~63 MB/day (~23 GB/yr)** |
| **With conservative WAF = 3.0** (journal + FTL + small-file overhead) | — | — | **~189 MB/day (~69 GB/yr)** |

- **Medium sizing example:**
  - *Consumer 32 GB TLC microSD* (typically ~300–500 P/E cycles, **`UNVERIFIED`** per SKU): ~9.6–16 TBW worst-case → ~140 yr theoretical? Wait — **NO**: consumer SD FTL hot-block amplification + unbuffered power-cut wearout fails in **1–3 years** under continuous sync writes, not nominal TBW!
  - *Industrial pSLC microSD / CM5 eMMC* (e.g., 32 GB industrial pSLC rated ~30,000 P/E cycles → ~960 TBW nominal; standard industrial CM5 eMMC MLC/TLC ~3,000 P/E cycles → ~32–96 TBW nominal — **verify exact CM5 eMMC vendor datasheet; `UNVERIFIED`**): **>10 years** margin at 69 GB/yr with power-loss protection & read-only root.
- **Policy:** RAM write-batching (60 s track flush; immediate flush only on explicit save/shutdown signal), `fsync` on commit boundaries only (never per NMEA sentence), strict journaled log rotation + `tmpfs` `/var/log`, WAF measured empirically via `EXT_CSD` counters during accelerated write run.

### Health Monitoring & Degraded Mode
- **CM5 eMMC:** Poll `EXT_CSD` bytes `[267]` (`PRE_EOL_INFO`: 0x01 normal, 0x02 ≥80% reserved blocks, 0x03 urgent), `[268]`/`[269]` (`DEVICE_LIFE_TIME_EST_TYP_A/B`, 10% buckets 0x01–0x0B), plus kernel MMC CRC/timeout/retry error counters (`mmc_err`, I/O retries).
- **microSD (Pi 5):** Most consumer cards expose **no** standard wear register (only industrial cards like Swissbit/ATP/Delkin expose vendor SMART registers via `CMD56` — verify vendor NDA/spec). Track write volume, bad-sector/I/O error counts, latency spikes, and CRC failures in `powerfail_kv`.
- **Safe degraded mode:** ≥80% wear or persistent write errors → banner warning ("Export tracks & service storage"); ≥90% wear / repeated CRC failures / `PRE_EOL_INFO == 0x03` → **remount data partition read-only**, preserve map reading & live GNSS display (non-logged) so core navigation keeps working safely!

### Data Integrity & Recovery
- Every map pack carries a SHA-256 manifest + per-page CRC32C checksums (`security/crc32c.c`).
- Database/KV pages carry CRC32C + generation counter (`fs/powerfail_kv.c`).
- Atomic A/B updates write to inactive slot → verify full checksum/signature → atomically flip superblock generation.
- Recovery: on mount, validate both superblocks A & B, select highest valid CRC32C generation, scan log tail stopping at first invalid/torn record, never expose half-written records.

### (c) Security Risks & Attacker Model
- Physical extraction of SD card (mitigated by `dm-crypt` with sealed key + read-only `dm-verity` root); maliciously crafted map pack or DB page causing parser memory corruption; rollback of data partition snapshots.

### (d) Failure Modes & Recovery Behavior
- Sudden power cut mid-write → replay from last committed CRC32C record/superblock.
- Bad sector / silent bit-rot → CRC32C mismatch triggers error counter, skips bad block or enters RO degraded mode.
- Full disk → reserve 10% emergency headroom; pause track logging & rotate old logs before critical metadata stalls; UI warning.
- Card removal (Pi 5 SD) / slow-card timeout (>500 ms GC stall) → bounded retries + timeout reset + non-blocking UI queue so map rendering never freezes.

### (e) Test Plan
- **Automated power-cut test:** ≥1,000 (scaffold runs **2,000** in `tests/sim_powerfail.py`!) random mid-write power-cut cycles + hardware relay power-pull rig on Phase 5 real board.
- **Fault injection:** Bit-flips/corrupted sectors on superblock A, superblock B, and data tail; full-disk (0 free bytes); live SD card removal; artificial slow-card stall injection.
- **Accelerated endurance:** Continuous representative write profile measuring real `EXT_CSD` wear increment and empirical WAF.

### (f) Recommendation & Effort Estimate
- **Production hardware:** **CM5 soldered eMMC (or industrial pSLC SD on carrier)** — **AVOID consumer microSD** for shipped products.
- **Track B (mainline `sdhci-brcmstb` + RO `dm-verity` + `ext4`/`F2FS` + `dm-crypt`):** **REUSE** — **4–6 person-weeks** (partitioning, `dm-crypt` benchmark, health daemon, 1,000+ hardware power-cut rig).
- **Track A (`sdhci_bcm2712` full HS200/SDR104 DMA + `powerfail_kv`):** **BUILD (minimal)** — **10–14 person-weeks** (SDHCI tuning/DMA/eMMC specifics + RPMB + hardware power-cut soak).

### (g) Fallback Design (if full eMMC/custom SDHCI is descoped)
- Track A boots **read-only RAM-loaded image + map pack** into RAM (from signed `boot.img` loaded by Pi 5 EEPROM — no custom SDHCI write driver needed!), disabling persistent logging (volatile RAM track buffer exported only via service interface). Zero flash-corruption risk!

---

## Descoping Ladder (Cut Order Under Time/Budget Pressure)

Core invariant preserved at **every** rung: **offline navigation and GIS on a secure, responsive device.**

| Cut Order | What to Cut | Impact | Core Promise Preserved? | Effort Saved (est.) |
|---|---|---|---|---|
| **1 (Cut first)** | **Bluetooth** (keep `disable-bt`, omit `BCM4345C0.hcd`) | No BLE accessories/phone pairing | **Yes** — offline GIS unaffected; shrinks attack surface | 2–3 pw |
| **2** | **WiFi** (switch to non-wireless CM5 SKU; signed physical updates) | No OTA updates; manual cradle/media updates | **Yes** — eliminates radio firmware risk & FCC intentional-radiator scope | 4–6 pw |
| **3** | **USB Host** (GNSS→UART, IMU→SPI/I2C, Touch→I2C) | No plug-in USB accessories | **Yes** — eliminates BadUSB/xHCI/DMA surface completely | 3–30 pw |
| **4** | **GPU Acceleration (V3D/GLES)** (use NEON 2D software tile renderer on 800×480/720p) | Lower max fps on dense 1080p tilt/3D maps; flat 2D cartography | **Yes** — responsive 2D offline maps, zero shader/V3D attack surface | 8–100+ pw |
| **5** | **Persistent Track Logging / Custom Flash Writes** (RO RAM-loaded maps; volatile session tracks) | Tracks not retained across power loss | **Yes** — device always boots clean & navigates offline | 6–10 pw |
| **6** | **External TPM 2.0 + `dm-crypt` data encryption** *(only if threat model allows unencrypted tracks)* | Loses hardware-backed PCR-sealed disk key & OS monotonic ARB counter | **Partial** — keeps `boot.img` + `dm-verity` read-only integrity; state reduced physical-theft guarantee explicitly | 3–5 pw |
| **NEVER CUT** | **Signed boot/image verification (`boot.img` / `NAVIMG1`), read-only root (`dm-verity`), CRC32C map checksums, firmware-blob hash pinning, atomic A/B updates, UART GNSS + offline map engine** | — | Required floor for "secure offline navigation" | — |

---

## Dedicated Phase Roadmap

| Phase | Scope | Exit Gate |
|---|---|---|
| **Phase 0 (This deliverable)** | Hard Subsystems Register, blob governance manifest, Track A `Pi5NavOS` kernel scaffold, Track B hardened configs, host verification suite | Register verified; host tests & crypto/power-fail/fuzz suites pass |
| **Phase 1 — USB** | RP1 UART/SPI/I2C bring-up for GNSS/IMU/Touch; USB default-deny audit & disable verification (or xHCI allowlist if un-descoped) | Sensors operate 72 h with USB disabled; 10k descriptor fuzz clean |
| **Phase 2 — WiFi/BT** | Confirm offline-only SKU *or* coprocessor/hardened `brcmfmac` + `nftables` + TLS pinning + compliance review | Zero unauthenticated listeners; kill switch verified; CVE watch live |
| **Phase 3 — GPU** | Real Pi 5 NEON SW benchmark (`800×480`, `720p`, `1080p`) + Track B `v3d`/`vc4` GLES + SW fallback + thermal soak | Sustained frame budget met at throttle temp; hang→SW fallback <2 s |
| **Phase 4 — Secure Boot** | Sacrificial Pi 5 OTP test (3 units), HSM signing ceremony, A/B `tryboot` + `dm-verity`, TPM 2.0 / RPMB ARB counter, factory script | Tamper/replay/mid-update power-loss matrix 100% pass |
| **Phase 5 — SD/eMMC** | CM5 eMMC HS200/HS400 (CQE tested), `ext4` vs `F2FS` + `dm-crypt` benchmark, `EXT_CSD` health daemon, 1,000+ HW power-cut rig | Zero silent corruption; empirical WAF matches ≥5–10 yr endurance |
