# Pi5NavOS - Track A freestanding AArch64 kernel build
# Targets:
#   make TARGET=rpi5      -> build/rpi5/kernel_2712.img (Raspberry Pi 5 / CM5)
#   make TARGET=qemu_virt -> build/qemu_virt/qemu_virt.elf (QEMU -machine virt,gic-version=2 -cpu cortex-a76)

TARGET  ?= rpi5
CROSS   ?= aarch64-none-elf-
LOCKDOWN ?= 0

CC      := $(CROSS)gcc
AS      := $(CROSS)gcc
LD      := $(CROSS)ld
OBJCOPY := $(CROSS)objcopy
SIZE    := $(CROSS)size

BUILD_DIR := build/$(TARGET)

ifeq ($(TARGET),rpi5)
  LOAD_ADDR   := 0x00080000
  TARGET_DEF  := -DTARGET_RPI5=1
  CPU_FLAGS   := -mcpu=cortex-a76
  ARTIFACT    := $(BUILD_DIR)/kernel_2712.img
else ifeq ($(TARGET),qemu_virt)
  LOAD_ADDR   := 0x40080000
  TARGET_DEF  := -DTARGET_QEMU_VIRT=1
  CPU_FLAGS   := -mcpu=cortex-a76
  ARTIFACT    := $(BUILD_DIR)/qemu_virt.elf
else
  $(error Unknown TARGET '$(TARGET)'. Use rpi5 or qemu_virt)
endif

CFLAGS := -std=c11 -O2 -g -ffreestanding -fno-builtin -fno-stack-protector \
          -fno-pic -fno-pie -nostdlib -nostdinc \
          -mgeneral-regs-only -mno-outline-atomics \
          -Wall -Wextra -Werror -Wpedantic -Wshadow -Wstrict-prototypes \
          -Wconversion -Wno-unused-parameter \
          $(CPU_FLAGS) $(TARGET_DEF) -DCONFIG_LOCKDOWN=$(LOCKDOWN) \
          -DCONFIG_ENABLE_RADIOS=0 -DCONFIG_ENABLE_USB=0 \
          -Iinclude

# NEON compilation unit enables SIMD explicitly (safe because boot.S sets CPACR_EL1.FPEN=0b11)
NEON_CFLAGS := -std=c11 -O2 -g -ffreestanding -fno-builtin -fno-stack-protector \
               -fno-pic -fno-pie -nostdlib -nostdinc \
               -Wall -Wextra -Werror -Wstrict-prototypes \
               $(CPU_FLAGS) $(TARGET_DEF) -Iinclude

ASFLAGS := -g -ffreestanding -nostdlib $(CPU_FLAGS) $(TARGET_DEF) -Iinclude
LDFLAGS := -nostdlib -T $(BUILD_DIR)/linker.ld -z max-page-size=4096 --gc-sections

ASM_SRCS := \
  arch/aarch64/boot.S \
  arch/aarch64/vectors.S \
  arch/aarch64/context.S

C_SRCS := \
  arch/aarch64/mmu.c \
  arch/aarch64/gic400.c \
  arch/aarch64/cache.c \
  lib/string.c \
  kernel/console.c \
  kernel/exceptions.c \
  kernel/mm.c \
  kernel/sched.c \
  kernel/fdt.c \
  kernel/map_engine.c \
  kernel/nav_fusion.c \
  kernel/nav_planner.c \
  kernel/nav_control.c \
  kernel/robot_nav.c \
  kernel/shell.c \
  kernel/kmain.c \
  drivers/uart/pl011.c \
  drivers/timer/arch_timer.c \
  drivers/bus/rp1_io.c \
  drivers/bus/i2c_rp1.c \
  drivers/bus/spi_rp1.c \
  drivers/bus/can_frame.c \
  drivers/gnss/nmea_uart.c \
  drivers/usb/xhci_guard.c \
  drivers/radio/radio_policy.c \
  drivers/fb/framebuffer.c \
  drivers/storage/sdhci_bcm2712.c \
  gfx/raster2d.c \
  security/sha256.c \
  security/crc32c.c \
  security/rsa2048.c \
  security/auth.c \
  security/boot_verify.c \
  security/lockdown.c \
  fs/powerfail_kv.c

NEON_SRCS := gfx/raster2d_neon.c

OBJS := $(patsubst %.S,$(BUILD_DIR)/%.o,$(ASM_SRCS)) \
        $(patsubst %.c,$(BUILD_DIR)/%.o,$(C_SRCS)) \
        $(patsubst %.c,$(BUILD_DIR)/%.o,$(NEON_SRCS))

ELF := $(BUILD_DIR)/pi5navos.elf

.PHONY: all prod clean check-blobs check-blobs-strict

all: check-blobs $(ARTIFACT)
	$(SIZE) $(ELF)

# Production locked-down build: disables UART shell, enforces strict blob hashes
prod:
	$(MAKE) TARGET=$(TARGET) CROSS=$(CROSS) LOCKDOWN=1 check-blobs-strict $(ARTIFACT)

check-blobs:
	python3 tools/verify_blobs.py || python tools/verify_blobs.py

check-blobs-strict:
	python3 tools/verify_blobs.py --strict || python tools/verify_blobs.py --strict

$(BUILD_DIR)/linker.ld: arch/aarch64/linker.ld
	@mkdir -p $(dir $@)
	sed 's/@LOAD_ADDR@/$(LOAD_ADDR)/g' $< > $@

$(BUILD_DIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/gfx/raster2d_neon.o: gfx/raster2d_neon.c
	@mkdir -p $(dir $@)
	$(CC) $(NEON_CFLAGS) -c $< -o $@

$(ELF): $(BUILD_DIR)/linker.ld $(OBJS)
	$(LD) $(LDFLAGS) -Map=$(BUILD_DIR)/pi5navos.map $(OBJS) -o $@

$(BUILD_DIR)/kernel_2712.img: $(ELF)
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/qemu_virt.elf: $(ELF)
	cp $< $@

clean:
	rm -rf build
