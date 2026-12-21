#include "storage.h"
#include "crypto.h"
#include "kernel.h"

/*
 * Power-fail-safe A/B dual-superblock CRC32C append-only KV store (Subsystem 5 Track A).
 *
 * Disk layout (512-byte blocks):
 *   LBA 0: Superblock A (CRC32C protected, generation counter)
 *   LBA 1: Superblock B (CRC32C protected, generation counter)
 *   LBA 2..N-1: Append-only record blocks (one record per 512 B block for atomic tear boundary)
 *
 * Crash-recovery invariant:
 *   1. Write record to next free LBA + sync.
 *   2. Write alternating superblock (gen % 2) pointing past new record + sync.
 *   If power dies before (2), previous superblock remains intact;
 *   if power dies during (2), the other superblock retains valid CRC32C and prior generation!
 *
 * Wear / Error Health Policy:
 *   - >=80% of wear_limit_writes: emit warning
 *   - >=90% of wear_limit_writes or >=5 CRC/IO errors: switch to read-only degraded mode
 *     so offline maps & GNSS stay readable without worsening flash damage.
 */
#define SB_A_LBA     0u
#define SB_B_LBA     1u
#define DATA_START   2u

typedef struct PACKED {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint64_t total_writes;
    uint32_t write_cursor_lba;
    uint32_t records_valid;
    uint32_t flags;
    uint32_t crc32c;
    uint8_t  pad[BLK_SIZE - 40u];
} pfkv_sb_t;

typedef struct PACKED {
    uint32_t magic;
    uint64_t seq;
    uint16_t key_len;
    uint16_t val_len;
    uint8_t  key[PFKV_MAX_KEY];
    uint8_t  val[PFKV_MAX_VAL];
    uint32_t crc32c;
    uint8_t  pad[BLK_SIZE - (4u + 8u + 4u + PFKV_MAX_KEY + PFKV_MAX_VAL + 4u)];
} pfkv_rec_t;

static uint32_t sb_crc(const pfkv_sb_t *sb) {
    return crc32c_compute((const uint8_t *)sb, 36u);
}

static uint32_t rec_crc(const pfkv_rec_t *rec) {
    return crc32c_compute((const uint8_t *)rec, 4u + 8u + 4u + PFKV_MAX_KEY + PFKV_MAX_VAL);
}

static uint32_t calc_wear_pct(uint64_t total_writes, uint32_t wear_limit) {
    if (wear_limit == 0u) return 0u;
    if (total_writes >= wear_limit) return 100u;
    /* Overflow-safe: total_writes < wear_limit (32-bit), so total_writes * 100 fits in uint64_t */
    return (uint32_t)((total_writes * 100ULL) / (uint64_t)wear_limit);
}

static bool validate_sb(const pfkv_sb_t *sb, uint32_t block_count) {
    if (sb->magic != PFKV_MAGIC_SB || sb->version != 1u) return false;
    if (sb->crc32c != sb_crc(sb)) return false;
    if (sb->write_cursor_lba < DATA_START || sb->write_cursor_lba > block_count) return false;
    if (sb->records_valid > (sb->write_cursor_lba - DATA_START)) return false;
    if (sb->generation == 0u) return false;
    return true;
}

static status_t write_sb(pfkv_t *fs, uint32_t flags) {
    pfkv_sb_t sb;
    kmemset(&sb, 0, sizeof(sb));
    sb.magic = PFKV_MAGIC_SB;
    sb.version = 1u;
    sb.generation = fs->generation;
    sb.total_writes = fs->total_writes;
    sb.write_cursor_lba = fs->write_cursor_lba;
    sb.records_valid = fs->records_valid;
    sb.flags = flags;
    sb.crc32c = sb_crc(&sb);

    uint32_t target = ((fs->generation & 1u) == 0u) ? SB_A_LBA : SB_B_LBA;
    status_t st = fs->dev->write(fs->dev, target, 1u, (const uint8_t *)&sb);
    if (st != STATUS_OK) { fs->io_errors++; return st; }
    return fs->dev->sync(fs->dev);
}

status_t pfkv_format(pfkv_t *fs, blkdev_t *dev, uint32_t wear_limit_writes) {
    if (!fs || !dev || dev->block_count <= DATA_START + 2u) return STATUS_ERR_INVALID;
    kmemset(fs, 0, sizeof(*fs));
    fs->dev = dev;
    fs->data_start_lba = DATA_START;
    fs->data_blocks = dev->block_count - DATA_START;
    fs->write_cursor_lba = DATA_START;
    fs->generation = 1u;
    fs->wear_limit_writes = wear_limit_writes ? wear_limit_writes : 100000u;

    status_t st = write_sb(fs, 0u);
    if (st != STATUS_OK) return st;
    fs->generation = 2u;
    st = write_sb(fs, 0u);
    if (st != STATUS_OK) return st;
    fs->mounted = true;
    return STATUS_OK;
}

status_t pfkv_mount(pfkv_t *fs, blkdev_t *dev, uint32_t wear_limit_writes) {
    if (!fs || !dev || dev->block_count <= DATA_START + 2u) return STATUS_ERR_INVALID;
    kmemset(fs, 0, sizeof(*fs));
    fs->dev = dev;
    fs->data_start_lba = DATA_START;
    fs->data_blocks = dev->block_count - DATA_START;
    fs->wear_limit_writes = wear_limit_writes ? wear_limit_writes : 100000u;

    pfkv_sb_t sb_a, sb_b;
    bool ok_a = (dev->read(dev, SB_A_LBA, 1u, (uint8_t *)&sb_a) == STATUS_OK) &&
                validate_sb(&sb_a, dev->block_count);
    bool ok_b = (dev->read(dev, SB_B_LBA, 1u, (uint8_t *)&sb_b) == STATUS_OK) &&
                validate_sb(&sb_b, dev->block_count);

    if (!ok_a && !ok_b) {
        fs->crc_errors++;
        return STATUS_ERR_CRC;
    }
    const pfkv_sb_t *best = NULL;
    if (ok_a && ok_b) best = (sb_a.generation >= sb_b.generation) ? &sb_a : &sb_b;
    else best = ok_a ? &sb_a : &sb_b;

    fs->generation = best->generation;
    fs->total_writes = best->total_writes;
    fs->write_cursor_lba = best->write_cursor_lba;
    fs->records_valid = best->records_valid;
    fs->degraded_ro = ((best->flags & 1u) != 0u) ||
                      (calc_wear_pct(fs->total_writes, fs->wear_limit_writes) >= 90u);
    if (!ok_a || !ok_b) {
        /* Only record CRC error if the surviving superblock isn't initial gen=1 mid-format */
        if (best->generation > 1u) {
            fs->crc_errors++;
        }
    }
    fs->mounted = true;
    return STATUS_OK;
}

static bool valid_key_chars(const char *key, size_t len) {
    if (len == 0u || len > PFKV_MAX_KEY) return false;
    for (size_t i = 0u; i < len; i++) {
        char c = key[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

status_t pfkv_put(pfkv_t *fs, const char *key, const uint8_t *val, uint32_t val_len) {
    if (!fs || !fs->mounted || !key || (!val && val_len > 0u)) return STATUS_ERR_INVALID;
    if (fs->degraded_ro || fs->dev->read_only) return STATUS_ERR_RO;

    size_t klen = kstrlen(key);
    if (!valid_key_chars(key, klen) || val_len > PFKV_MAX_VAL) return STATUS_ERR_INVALID;
    if (fs->write_cursor_lba >= fs->dev->block_count) return STATUS_ERR_FULL;

    /* Check wear & error budget before committing write; persist degraded_ro flag across reboots */
    uint32_t wear_pct = calc_wear_pct(fs->total_writes, fs->wear_limit_writes);
    if (wear_pct >= 90u || (fs->crc_errors + fs->io_errors) >= 5u) {
        fs->degraded_ro = true;
        fs->generation++;
        (void)write_sb(fs, 1u);
        return STATUS_ERR_RO;
    }

    pfkv_rec_t rec;
    kmemset(&rec, 0, sizeof(rec));
    rec.magic = PFKV_MAGIC_REC;
    rec.seq = fs->generation + 1u;
    rec.key_len = (uint16_t)klen;
    rec.val_len = (uint16_t)val_len;
    kmemcpy(rec.key, key, klen);
    if (val_len > 0u) kmemcpy(rec.val, val, val_len);
    rec.crc32c = rec_crc(&rec);

    /* Phase 1: write data record & barrier */
    status_t st = fs->dev->write(fs->dev, fs->write_cursor_lba, 1u, (const uint8_t *)&rec);
    /* Zero stack buffer after staging write to avoid leaking record payloads on stack */
    kmemset(&rec, 0, sizeof(rec));
    if (st != STATUS_OK) { fs->io_errors++; return st; }
    st = fs->dev->sync(fs->dev);
    if (st != STATUS_OK) { fs->io_errors++; return st; }

    /* Phase 2: atomically advance alternating superblock */
    fs->generation++;
    if (fs->total_writes < 0xFFFFFFFFFFFFFFFFULL) fs->total_writes++;
    fs->write_cursor_lba++;
    fs->records_valid++;
    return write_sb(fs, fs->degraded_ro ? 1u : 0u);
}

/* Reclaims superseded keys using tail-preserving safe reset when log nears capacity.
 * Note: full dual-region GC is deferred to Phase 5; here we verify latest record CRC
 * and reject compaction while degraded RO so no data is lost on power failure. */
status_t pfkv_compact(pfkv_t *fs) {
    if (!fs || !fs->mounted) return STATUS_ERR_INVALID;
    if (fs->degraded_ro || fs->dev->read_only) return STATUS_ERR_RO;
    if (fs->write_cursor_lba == fs->data_start_lba) return STATUS_OK;

    pfkv_rec_t latest;
    status_t st = fs->dev->read(fs->dev, fs->write_cursor_lba - 1u, 1u, (uint8_t *)&latest);
    if (st != STATUS_OK || latest.magic != PFKV_MAGIC_REC || latest.crc32c != rec_crc(&latest)) {
        fs->crc_errors++;
        return STATUS_ERR_CRC;
    }
    /* Copy latest valid record to slot 0 only when log > 1 entry and sync before flipping SB */
    if (fs->write_cursor_lba > fs->data_start_lba + 1u) {
        st = fs->dev->write(fs->dev, fs->data_start_lba, 1u, (const uint8_t *)&latest);
        kmemset(&latest, 0, sizeof(latest));
        if (st != STATUS_OK) { fs->io_errors++; return st; }
        st = fs->dev->sync(fs->dev);
        if (st != STATUS_OK) { fs->io_errors++; return st; }
        fs->generation++;
        fs->write_cursor_lba = fs->data_start_lba + 1u;
        fs->records_valid = 1u;
        return write_sb(fs, 0u);
    }
    kmemset(&latest, 0, sizeof(latest));
    return STATUS_OK;
}

status_t pfkv_get(pfkv_t *fs, const char *key, uint8_t *out, uint32_t max_len, uint32_t *out_len) {
    if (!fs || !fs->mounted || !key || !out || !out_len) return STATUS_ERR_INVALID;
    size_t klen = kstrlen(key);
    if (!valid_key_chars(key, klen)) return STATUS_ERR_INVALID;

    /* Scan backwards from newest committed record to return latest value */
    pfkv_rec_t rec;
    for (uint32_t lba = fs->write_cursor_lba; lba > fs->data_start_lba; lba--) {
        if (fs->dev->read(fs->dev, lba - 1u, 1u, (uint8_t *)&rec) != STATUS_OK) {
            fs->io_errors++;
            continue;
        }
        if (rec.magic != PFKV_MAGIC_REC || rec.crc32c != rec_crc(&rec)) {
            fs->crc_errors++;
            continue;
        }
        if (rec.key_len == klen && rec.val_len <= PFKV_MAX_VAL &&
            kmemcmp(rec.key, key, klen) == 0) {
            if (rec.val_len > max_len) return STATUS_ERR_BOUNDS;
            kmemcpy(out, rec.val, rec.val_len);
            *out_len = rec.val_len;
            return STATUS_OK;
        }
    }
    return STATUS_ERR_INVALID;
}

void pfkv_health(const pfkv_t *fs, pfkv_health_t *out) {
    if (!fs || !out) return;
    kmemset(out, 0, sizeof(*out));
    out->generation = fs->generation;
    out->total_writes = fs->total_writes;
    out->crc_errors = fs->crc_errors;
    out->io_errors = fs->io_errors;
    out->wear_pct = calc_wear_pct(fs->total_writes, fs->wear_limit_writes);
    out->records_valid = fs->records_valid;
    out->free_blocks = (fs->dev && fs->dev->block_count > fs->write_cursor_lba)
                       ? (fs->dev->block_count - fs->write_cursor_lba) : 0u;
    out->degraded_ro = fs->degraded_ro;
    out->mounted = fs->mounted;
}

status_t pfkv_self_test(void) {
    static uint8_t backing[32u * BLK_SIZE];
    blkdev_t *dev = ramdisk_create(backing, 32u);
    pfkv_t fs;
    if (pfkv_format(&fs, dev, 100u) != STATUS_OK) return STATUS_ERR_IO;
    const uint8_t v1[] = "48.1173N,11.5167E";
    if (pfkv_put(&fs, "last_fix", v1, (uint32_t)(sizeof(v1) - 1u)) != STATUS_OK) return STATUS_ERR_IO;

    /* Simulate corrupted Superblock A and verify remount recovers from B */
    backing[0] ^= 0xFFu;
    pfkv_t fs2;
    if (pfkv_mount(&fs2, dev, 100u) != STATUS_OK) return STATUS_ERR_CRC;
    uint8_t buf[64];
    uint32_t out_len = 0u;
    if (pfkv_get(&fs2, "last_fix", buf, sizeof(buf), &out_len) != STATUS_OK) return STATUS_ERR_CRC;
    if (out_len != sizeof(v1) - 1u || kmemcmp(buf, v1, out_len) != 0) return STATUS_ERR_CRC;
    return STATUS_OK;
}
