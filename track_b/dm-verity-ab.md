# Track B: Signed `boot.img` + `dm-verity` + A/B Atomic Update Layout

1. **Partition Layout (CM5 32 GB eMMC example)**
   - `p1` (`boot_a`, 256 MiB, FAT32, RO): `boot.img` + `boot.sig` (Slot A)
   - `p2` (`boot_b`, 256 MiB, FAT32, RO): `boot.img` + `boot.sig` (Slot B)
   - `p3` (`root_a`, 2 GiB, squashfs/erofs, RO + `dm-verity` hash tree appended)
   - `p4` (`root_b`, 2 GiB, squashfs/erofs, RO + `dm-verity` hash tree appended)
   - `p5` (`data`, remaining, `ext4` with `barrier=1,errors=remount-ro` inside `dm-crypt` LUKS2 — key sealed to external OPTIGA TPM 2.0 `SLB 9673`/`9670` PCRs when fitted)

2. **Chain Verification**
   - `pieeprom.bin` verifies `boot.img` via `boot.sig` (RSA-2048 + SHA-256).
   - Signed initramfs inside `boot.img` carries the **pinned `dm-verity` root hash** for `root_a`/`root_b` and refuses to mount on any mismatch (`verity_mode=restart` -> reboot into previous good slot via `tryboot`).

3. **Atomic Update Sequence**
   1. Verify incoming update bundle signature & monotonic ARB version (TPM NV counter or eMMC RPMB) before writing.
   2. Write inactive slot (`boot_b` + `root_b`) + `fsync`.
   3. Re-read & verify SHA-256 of written partitions.
   4. Set `tryboot` next-boot slot (`reboot 0 tryboot`).
   5. After health self-test (display init + GNSS read + storage check + zero panics for 60 s), commit Slot B permanently; otherwise watchdog resets into Slot A.
