#include "fdt.h"
#include "kernel.h"

/*
 * Fuzz-hardened, read-only Flattened Device Tree (FDT) parser.
 * Strict bounds checks prevent OOB reads on malformed DTBs.
 */
#define FDT_MAGIC       0xD00DFEEDu
#define FDT_BEGIN_NODE  1u
#define FDT_END_NODE    2u
#define FDT_PROP        3u
#define FDT_NOP         4u
#define FDT_END         9u
#define FDT_MAX_TOTAL   (16u * 1024u * 1024u)

static bool in_range(size_t off, size_t len, size_t total) {
    return off <= total && len <= (total - off);
}

static size_t bounded_strnlen(const char *s, size_t max_len) {
    size_t i = 0u;
    while (i < max_len && s[i] != '\0') i++;
    return i;
}

static void copy_str_safe(char *dst, size_t dst_cap, const uint8_t *src, size_t src_len) {
    if (dst_cap == 0u) return;
    size_t n = bounded_strnlen((const char *)src, src_len);
    if (n >= dst_cap) n = dst_cap - 1u;
    kmemcpy(dst, src, n);
    dst[n] = '\0';
}

status_t fdt_parse(uintptr_t dtb_phys, fdt_info_t *out) {
    if (!out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));
    if (dtb_phys == 0u || (dtb_phys & 3u) != 0u) {
        return STATUS_ERR_INVALID;
    }

    const uint8_t *base = (const uint8_t *)dtb_phys;
    if (read_be32(base) != FDT_MAGIC) {
        return STATUS_ERR_INVALID;
    }
    uint32_t totalsize   = read_be32(base + 4u);
    uint32_t off_struct  = read_be32(base + 8u);
    uint32_t off_strings = read_be32(base + 12u);
    uint32_t sz_strings  = read_be32(base + 32u);
    uint32_t sz_struct   = read_be32(base + 36u);

    if (totalsize < 40u || totalsize > FDT_MAX_TOTAL) return STATUS_ERR_BOUNDS;
    if (!in_range(off_struct, sz_struct, totalsize))  return STATUS_ERR_BOUNDS;
    if (!in_range(off_strings, sz_strings, totalsize)) return STATUS_ERR_BOUNDS;

    size_t pos = off_struct;
    size_t end = (size_t)off_struct + sz_struct;
    int depth = 0;
    bool in_mem = false;
    bool in_chosen = false;
    uint32_t iters = 0u;

    while (pos + 4u <= end && iters++ < 131072u) {
        uint32_t tok = read_be32(base + pos);
        pos += 4u;

        if (tok == FDT_BEGIN_NODE) {
            size_t avail = end - pos;
            size_t nlen = bounded_strnlen((const char *)(base + pos), avail);
            if (nlen == avail) return STATUS_ERR_BOUNDS;
            const char *name = (const char *)(base + pos);
            depth++;
            if (depth > 32) return STATUS_ERR_BOUNDS;
            if (depth == 2) {
                in_mem = (kstrncmp(name, "memory", 6u) == 0);
                in_chosen = (kstrcmp(name, "chosen") == 0);
            }
            size_t step = ALIGN_UP(nlen + 1u, 4u);
            if (!in_range(pos, step, end)) return STATUS_ERR_BOUNDS;
            pos += step;
        } else if (tok == FDT_END_NODE) {
            if (depth <= 0) return STATUS_ERR_INVALID;
            if (depth == 2) { in_mem = false; in_chosen = false; }
            depth--;
        } else if (tok == FDT_PROP) {
            if (!in_range(pos, 8u, end)) return STATUS_ERR_BOUNDS;
            uint32_t plen = read_be32(base + pos);
            uint32_t nameoff = read_be32(base + pos + 4u);
            pos += 8u;
            if ((size_t)plen > end - pos) return STATUS_ERR_BOUNDS;
            size_t step = ALIGN_UP((size_t)plen, 4u);
            if (!in_range(pos, step, end)) return STATUS_ERR_BOUNDS;
            if (nameoff >= sz_strings) return STATUS_ERR_BOUNDS;
            const char *pname = (const char *)(base + off_strings + nameoff);
            const uint8_t *pval = base + pos;
            size_t pmax = sz_strings - nameoff;

            if (depth == 1 && bounded_strnlen(pname, pmax) == 5u && kstrncmp(pname, "model", 5u) == 0) {
                copy_str_safe(out->model, sizeof(out->model), pval, plen);
            } else if (in_mem && kstrncmp(pname, "reg", 3u) == 0 && plen >= 16u && out->mem_size == 0u) {
                out->mem_base = read_be64(pval);
                out->mem_size = read_be64(pval + 8u);
            } else if (in_chosen && kstrncmp(pname, "stdout-path", 11u) == 0) {
                copy_str_safe(out->stdout_path, sizeof(out->stdout_path), pval, plen);
            }
            pos += step;
        } else if (tok == FDT_NOP) {
            continue;
        } else if (tok == FDT_END) {
            out->valid = true;
            return STATUS_OK;
        } else {
            return STATUS_ERR_INVALID;
        }
    }
    return STATUS_ERR_BOUNDS;
}
