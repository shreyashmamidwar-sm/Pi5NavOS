#include "storage.h"
#include "kernel.h"

/*
 * BCM2712 SDHCI (sdio1 @ 0x10_00FFF000) minimal read-only skeleton + RAM disk backend.
 *
 * WARNING: SDHCI register bring-up for BCM2712 is HARDWARE-UNTESTED without a real
 * Raspberry Pi 5 / CM5 board (no public BCM2712 SDHCI glue register manual exists;
 * reference is raspberrypi/linux drivers/mmc/host/sdhci-brcmstb.c).
 * Phase 5 completes card init, 1.8V SDR104/HS200/HS400 tuning, DMA, and RPMB.
 */
#define SDHCI_PRESENT_STATE 0x24u
#define SDHCI_SW_RESET      0x2Fu
#define SDHCI_CAPABILITIES  0x40u
#define SDHCI_HOST_VERSION  0xFEu

status_t sdhci_bcm2712_init(uintptr_t base) {
    if (base == 0u) return STATUS_ERR_UNSUPP;
    /* Read-only probe only — refuses unsafe writes before Phase 5 board bring-up */
    uint32_t present = mmio_read32(base + SDHCI_PRESENT_STATE);
    uint32_t caps    = mmio_read32(base + SDHCI_CAPABILITIES);
    kprintf("[sdhci] BCM2712 sdio1 probe @ 0x%lx: present=0x%08x caps=0x%08x (PIO/tuning pending Phase 5)\n",
            (unsigned long)base, present, caps);
    return STATUS_ERR_UNSUPP;
}

typedef struct {
    uint8_t *base;
    uint32_t blocks;
} ramdisk_ctx_t;

static ramdisk_ctx_t g_ram_ctx;
static blkdev_t      g_ram_dev;

static status_t ram_read(blkdev_t *dev, uint32_t lba, uint32_t count, uint8_t *buf) {
    ramdisk_ctx_t *ctx = (ramdisk_ctx_t *)dev->ctx;
    if (!buf || lba >= ctx->blocks || count > ctx->blocks - lba) return STATUS_ERR_BOUNDS;
    kmemcpy(buf, ctx->base + ((size_t)lba * BLK_SIZE), (size_t)count * BLK_SIZE);
    return STATUS_OK;
}

static status_t ram_write(blkdev_t *dev, uint32_t lba, uint32_t count, const uint8_t *buf) {
    ramdisk_ctx_t *ctx = (ramdisk_ctx_t *)dev->ctx;
    if (dev->read_only) return STATUS_ERR_RO;
    if (!buf || lba >= ctx->blocks || count > ctx->blocks - lba) return STATUS_ERR_BOUNDS;
    kmemcpy(ctx->base + ((size_t)lba * BLK_SIZE), buf, (size_t)count * BLK_SIZE);
    return STATUS_OK;
}

static status_t ram_sync(blkdev_t *dev) {
    UNUSED(dev);
    dsb_sy();
    return STATUS_OK;
}

blkdev_t *ramdisk_create(uint8_t *backing, uint32_t num_blocks) {
    if (!backing || num_blocks == 0u) return NULL;
    g_ram_ctx.base = backing;
    g_ram_ctx.blocks = num_blocks;
    g_ram_dev.name = "ramdisk0";
    g_ram_dev.block_count = num_blocks;
    g_ram_dev.read_only = false;
    g_ram_dev.ctx = &g_ram_ctx;
    g_ram_dev.read = ram_read;
    g_ram_dev.write = ram_write;
    g_ram_dev.sync = ram_sync;
    return &g_ram_dev;
}
