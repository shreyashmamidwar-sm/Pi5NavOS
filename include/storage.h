#pragma once
#include "types.h"

#define BLK_SIZE 512u

typedef struct blkdev {
    const char *name;
    uint32_t block_count;
    bool     read_only;
    void    *ctx;
    status_t (*read)(struct blkdev *dev, uint32_t lba, uint32_t count, uint8_t *buf);
    status_t (*write)(struct blkdev *dev, uint32_t lba, uint32_t count, const uint8_t *buf);
    status_t (*sync)(struct blkdev *dev);
} blkdev_t;

/* BCM2712 SDHCI (sdio1) skeleton — marked HARDWARE-UNTESTED without Pi 5 target */
status_t sdhci_bcm2712_init(uintptr_t base);
blkdev_t *ramdisk_create(uint8_t *backing, uint32_t num_blocks);

/* Power-fail-safe A/B dual-superblock CRC32C append-only store (fs/powerfail_kv.c) */
#define PFKV_MAGIC_SB     0x50465342u /* "PFSB" */
#define PFKV_MAGIC_REC    0x50465243u /* "PFRC" */
#define PFKV_MAX_KEY      32u
#define PFKV_MAX_VAL      256u

typedef struct {
    uint64_t generation;
    uint64_t total_writes;
    uint64_t crc_errors;
    uint64_t io_errors;
    uint32_t wear_pct;
    uint32_t records_valid;
    uint32_t free_blocks;
    bool     degraded_ro;
    bool     mounted;
} pfkv_health_t;

typedef struct {
    blkdev_t      *dev;
    uint32_t       data_start_lba;
    uint32_t       data_blocks;
    uint32_t       write_cursor_lba;
    uint64_t       generation;
    uint64_t       total_writes;
    uint64_t       crc_errors;
    uint64_t       io_errors;
    uint32_t       wear_limit_writes;
    uint32_t       records_valid;
    bool           degraded_ro;
    bool           mounted;
} pfkv_t;

status_t pfkv_format(pfkv_t *fs, blkdev_t *dev, uint32_t wear_limit_writes);
status_t pfkv_mount(pfkv_t *fs, blkdev_t *dev, uint32_t wear_limit_writes);
status_t pfkv_put(pfkv_t *fs, const char *key, const uint8_t *val, uint32_t val_len);
status_t pfkv_get(pfkv_t *fs, const char *key, uint8_t *out, uint32_t max_len, uint32_t *out_len);
status_t pfkv_compact(pfkv_t *fs);
void     pfkv_health(const pfkv_t *fs, pfkv_health_t *out);
status_t pfkv_self_test(void);
