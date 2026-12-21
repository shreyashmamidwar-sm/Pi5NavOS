#pragma once
#include "types.h"

/*
 * Verified hardware addresses for Raspberry Pi 5 (BCM2712 + RP1)
 * and QEMU virt (-machine virt,gic-version=2 -cpu cortex-a76).
 *
 * Citations:
 *  - BCM2712 uart10, GIC-400, sdio1:
 *    raspberrypi/linux arch/arm64/boot/dts/broadcom/bcm2712.dtsi
 *  - RP1 southbridge peripheral offsets (BAR1 internal base 0x40000000):
 *    https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf
 */

#ifndef CONFIG_LOCKDOWN
#define CONFIG_LOCKDOWN 0
#endif

#ifndef CONFIG_ENABLE_RADIOS
#define CONFIG_ENABLE_RADIOS 0
#endif

#ifndef CONFIG_ENABLE_USB
#define CONFIG_ENABLE_USB 0
#endif

#if defined(TARGET_RPI5)
  #define PLATFORM_NAME       "Raspberry Pi 5 / CM5 (BCM2712 + RP1)"
  #define RAM_BASE            0x00000000UL
  #define RAM_DEFAULT_SIZE    0x40000000UL /* 1 GiB baseline; expanded from FDT */

  /* BCM2712 debug PL011 UART10 (3-pin debug header, /dev/ttyAMA10) */
  #define UART_CONSOLE_BASE   0x107D001000UL
  #define UART_CONSOLE_CLK_HZ 44236800u    /* UNVERIFIED exact VPU-derived clk; firmware pre-inits 115200 */
  #define UART_CONSOLE_IRQ    (32u + 121u) /* GIC_SPI 121 */

  /* ARM GIC-400 (GICv2) — NOT GICv3! Base 0x10_7FFF_8000 */
  #define GIC_BASE            0x107FFF8000UL
  #define GICD_BASE           0x107FFF9000UL /* +0x1000 */
  #define GICC_BASE           0x107FFFA000UL /* +0x2000 */

  /* BCM2712 SDHCI (sdio1 / 1000fff000.mmc) */
  #define BCM2712_SDIO1_BASE  0x1000FFF000UL

  /* RP1 BAR1 window mapped via PCIe Gen 2 x4 (verify live FDT ranges on target firmware!) */
  #define RP1_BAR1_DEFAULT    0x1F00000000UL
  #define RP1_BAR1_SIZE       0x00400000UL /* 4 MiB */

  /* RP1 peripheral offsets from BAR1 base (RP1 Peripherals Datasheet) */
  #define RP1_UART0_OFFSET    0x00030000UL
  #define RP1_IO_BANK0_OFFSET 0x000D0000UL
  #define RP1_PADS_BANK0_OFF  0x000F0000UL
  #define RP1_USBHOST0_OFFSET 0x00160000UL /* usbhost0_cfg APB 0x40160000 */
  #define RP1_USBHOST1_OFFSET 0x00164000UL /* usbhost1_cfg APB 0x40164000 */

  /* ARM Generic Physical Timer PPI (EL1 NS physical timer) */
  #define TIMER_PHYS_IRQ      30u

#elif defined(TARGET_QEMU_VIRT)
  #define PLATFORM_NAME       "QEMU virt (Cortex-A76, GICv2)"
  #define RAM_BASE            0x40000000UL
  #define RAM_DEFAULT_SIZE    0x40000000UL /* 1 GiB */

  #define UART_CONSOLE_BASE   0x09000000UL
  #define UART_CONSOLE_CLK_HZ 24000000u
  #define UART_CONSOLE_IRQ    (32u + 1u)

  #define GIC_BASE            0x08000000UL
  #define GICD_BASE           0x08000000UL
  #define GICC_BASE           0x08010000UL

  #define BCM2712_SDIO1_BASE  0x0UL
  #define RP1_BAR1_DEFAULT    0x0UL
  #define RP1_BAR1_SIZE       0x0UL
  #define RP1_UART0_OFFSET    0x0UL
  #define RP1_IO_BANK0_OFFSET 0x0UL
  #define RP1_PADS_BANK0_OFF  0x0UL
  #define RP1_USBHOST0_OFFSET 0x0UL
  #define RP1_USBHOST1_OFFSET 0x0UL

  #define TIMER_PHYS_IRQ      30u
#else
  #error "Define TARGET_RPI5=1 or TARGET_QEMU_VIRT=1"
#endif

#define NUM_CORES 4u
#define PAGE_SIZE 4096UL
