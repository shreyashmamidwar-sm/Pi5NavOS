#include "platform.h"
#include "kernel.h"

/*
 * Physical page bitmap allocator (hinted cursor + double-free guard) +
 * coalescing free-list kernel heap with header magic & footer redzone canary +
 * dedicated emergency OOM reserve (64 KiB) for panic/health telemetry.
 */
#define MAX_MANAGED_PAGES 65536u /* 256 MiB max */
static uint8_t   g_bitmap[MAX_MANAGED_PAGES / 8u];
static uintptr_t g_mem_start = 0u;
static size_t    g_total_pages = 0u;
static size_t    g_used_pages = 0u;
static size_t    g_pmm_hint = 0u;

#define KHEAP_SIZE      (4u * 1024u * 1024u)
#define EMERG_SIZE      (64u * 1024u)
#define BLK_MAGIC_USED  0xA110CA7Eu
#define BLK_MAGIC_FREE  0xF4EEB10Cu
#define CANARY_VAL      0xDEADC0DEu

typedef struct heap_hdr {
    uint32_t         magic;
    uint32_t         req_size;
    size_t           block_size; /* total bytes incl. hdr + payload + 8-byte aligned footer */
    struct heap_hdr *next;
    struct heap_hdr *prev;
} heap_hdr_t;

static uint8_t     g_heap[KHEAP_SIZE] ALIGNED(64);
static uint8_t     g_emerg[EMERG_SIZE] ALIGNED(64);
static size_t      g_emerg_off = 0u;
static heap_hdr_t *g_head = NULL;
static mm_stats_t  g_stats;

static void bm_set(size_t idx)   { g_bitmap[idx >> 3] |=  (uint8_t)(1u << (idx & 7u)); }
static void bm_clear(size_t idx) { g_bitmap[idx >> 3] &= (uint8_t)~(1u << (idx & 7u)); }
static bool bm_test(size_t idx)  { return (g_bitmap[idx >> 3] & (1u << (idx & 7u))) != 0u; }

static uint32_t *blk_footer(heap_hdr_t *h) {
    return (uint32_t *)((uint8_t *)h + h->block_size - sizeof(uint32_t));
}

static bool valid_heap_ptr(const void *p) {
    uintptr_t a = (uintptr_t)p;
    uintptr_t base = (uintptr_t)g_heap;
    return a >= base && a < base + KHEAP_SIZE;
}

void mm_init(uintptr_t mem_start, size_t mem_size) {
    kmemset(g_bitmap, 0, sizeof(g_bitmap));
    kmemset(&g_stats, 0, sizeof(g_stats));
    g_mem_start = ALIGN_UP(mem_start, PAGE_SIZE);
    size_t pages = (mem_size >= PAGE_SIZE) ? (mem_size / PAGE_SIZE) : 0u;
    if (pages > MAX_MANAGED_PAGES) pages = MAX_MANAGED_PAGES;
    g_total_pages = pages;
    g_used_pages = 0u;
    g_pmm_hint = 0u;
    g_emerg_off = 0u;

    /* Initialize single large free block across g_heap */
    g_head = (heap_hdr_t *)(void *)g_heap;
    g_head->magic = BLK_MAGIC_FREE;
    g_head->req_size = 0u;
    g_head->block_size = KHEAP_SIZE;
    g_head->next = NULL;
    g_head->prev = NULL;
    *blk_footer(g_head) = CANARY_VAL;
    g_stats.total_pages = g_total_pages;
    g_stats.heap_total = KHEAP_SIZE;
}

void *pmm_alloc_page(void) {
    for (size_t step = 0u; step < g_total_pages; step++) {
        size_t i = (g_pmm_hint + step) % g_total_pages;
        if (!bm_test(i)) {
            bm_set(i);
            g_used_pages++;
            g_stats.used_pages = g_used_pages;
            g_pmm_hint = (i + 1u) % g_total_pages;
            void *p = (void *)(g_mem_start + i * PAGE_SIZE);
            kmemset(p, 0, PAGE_SIZE);
            return p;
        }
    }
    g_stats.oom_count++;
    return NULL;
}

void pmm_free_page(void *page) {
    if (!page) return;
    uintptr_t addr = (uintptr_t)page;
    if (addr < g_mem_start || (addr & (PAGE_SIZE - 1u)) != 0u) return;
    size_t idx = (addr - g_mem_start) / PAGE_SIZE;
    if (idx >= g_total_pages) return;
    if (!bm_test(idx)) {
        g_stats.double_free_count++;
        return;
    }
    bm_clear(idx);
    g_used_pages--;
    g_stats.used_pages = g_used_pages;
    if (idx < g_pmm_hint) g_pmm_hint = idx;
}

void *kmalloc(size_t size) {
    /* Strict integer-overflow & zero-size checks */
    if (size == 0u || size > KHEAP_SIZE - sizeof(heap_hdr_t) - 16u) {
        g_stats.oom_count++;
        return NULL;
    }
    size_t payload = ALIGN_UP(size, 16u);
    size_t need = sizeof(heap_hdr_t) + payload + 16u; /* 16-byte footer slot keeps next hdr aligned */

    for (heap_hdr_t *cur = g_head; cur != NULL; cur = cur->next) {
        if (cur->magic != BLK_MAGIC_FREE && cur->magic != BLK_MAGIC_USED) {
            g_stats.canary_faults++;
            return NULL;
        }
        if (cur->magic == BLK_MAGIC_FREE && cur->block_size >= need) {
            /* Split block if remainder can hold a meaningful allocation */
            size_t rem = cur->block_size - need;
            if (rem >= sizeof(heap_hdr_t) + 32u) {
                heap_hdr_t *split = (heap_hdr_t *)(void *)((uint8_t *)cur + need);
                split->magic = BLK_MAGIC_FREE;
                split->req_size = 0u;
                split->block_size = rem;
                split->prev = cur;
                split->next = cur->next;
                if (cur->next) cur->next->prev = split;
                cur->next = split;
                cur->block_size = need;
                *blk_footer(split) = CANARY_VAL;
            }
            cur->magic = BLK_MAGIC_USED;
            cur->req_size = (uint32_t)size;
            *blk_footer(cur) = CANARY_VAL;

            g_stats.active_allocs++;
            g_stats.heap_used += cur->block_size;
            if (g_stats.heap_used > g_stats.heap_peak) g_stats.heap_peak = g_stats.heap_used;
            void *p = (void *)((uint8_t *)cur + sizeof(heap_hdr_t));
            kmemset(p, 0, payload);
            return p;
        }
    }
    g_stats.oom_count++;
    return NULL;
}

void kfree(void *ptr) {
    if (!ptr) return;
    if (!valid_heap_ptr(ptr)) {
        g_stats.canary_faults++;
        return;
    }
    heap_hdr_t *h = (heap_hdr_t *)(void *)((uint8_t *)ptr - sizeof(heap_hdr_t));
    if (!valid_heap_ptr(h)) {
        g_stats.canary_faults++;
        return;
    }
    if (h->magic == BLK_MAGIC_FREE) {
        g_stats.double_free_count++;
        return;
    }
    if (h->magic != BLK_MAGIC_USED) {
        g_stats.canary_faults++;
        return;
    }
    if (*blk_footer(h) != CANARY_VAL) {
        g_stats.canary_faults++;
    }
    /* Poison freed payload to surface use-after-free bugs quickly */
    size_t pay_len = h->block_size - sizeof(heap_hdr_t) - sizeof(uint32_t);
    kmemset(ptr, 0xA5, pay_len);

    h->magic = BLK_MAGIC_FREE;
    h->req_size = 0u;
    if (g_stats.active_allocs > 0u) g_stats.active_allocs--;
    if (g_stats.heap_used >= h->block_size) g_stats.heap_used -= h->block_size;
    *blk_footer(h) = CANARY_VAL;

    /* Coalesce with next block */
    if (h->next && h->next->magic == BLK_MAGIC_FREE) {
        heap_hdr_t *nxt = h->next;
        h->block_size += nxt->block_size;
        h->next = nxt->next;
        if (nxt->next) nxt->next->prev = h;
        *blk_footer(h) = CANARY_VAL;
    }
    /* Coalesce with previous block */
    if (h->prev && h->prev->magic == BLK_MAGIC_FREE) {
        heap_hdr_t *prv = h->prev;
        prv->block_size += h->block_size;
        prv->next = h->next;
        if (h->next) h->next->prev = prv;
        *blk_footer(prv) = CANARY_VAL;
    }
}

void *kmalloc_emergency(size_t size) {
    if (size == 0u || size > EMERG_SIZE) return NULL;
    size_t need = ALIGN_UP(size, 16u);
    if (need > EMERG_SIZE - g_emerg_off) return NULL;
    void *p = &g_emerg[g_emerg_off];
    g_emerg_off += need;
    kmemset(p, 0, need);
    return p;
}

/* Aligned DMA allocation backed by coalescing heap (stores original pointer before aligned slot) */
void *dma_alloc_aligned(size_t size, size_t align) {
    if (size == 0u || size > KHEAP_SIZE) {
        g_stats.oom_count++;
        return NULL;
    }
    if (align < 64u) align = 64u;
    if (align > 4096u || (align & (align - 1u)) != 0u) return NULL;
    if (size > KHEAP_SIZE - align - sizeof(void *) - 64u) {
        g_stats.oom_count++;
        return NULL;
    }
    size_t raw_sz = size + align + sizeof(void *) + 64u;
    uint8_t *raw = (uint8_t *)kmalloc(raw_sz);
    if (!raw) return NULL;
    uintptr_t aligned_addr = ALIGN_UP((uintptr_t)raw + sizeof(void *), align);
    ((void **)aligned_addr)[-1] = raw;
    dcache_clean_inv_range(aligned_addr, ALIGN_UP(size, 64u));
    return (void *)aligned_addr;
}

void dma_free_aligned(void *ptr) {
    if (!ptr) return;
    void *raw = ((void **)ptr)[-1];
    kfree(raw);
}

bool mm_check_heap_integrity(void) {
    size_t sum = 0u;
    for (heap_hdr_t *cur = g_head; cur != NULL; cur = cur->next) {
        if (cur->magic != BLK_MAGIC_FREE && cur->magic != BLK_MAGIC_USED) {
            g_stats.canary_faults++;
            return false;
        }
        if (*blk_footer(cur) != CANARY_VAL) {
            g_stats.canary_faults++;
            return false;
        }
        sum += cur->block_size;
        if (sum > KHEAP_SIZE) return false;
    }
    return sum == KHEAP_SIZE;
}

void mm_get_stats(size_t *total_pages, size_t *used_pages, size_t *heap_used) {
    if (total_pages) *total_pages = g_total_pages;
    if (used_pages)  *used_pages  = g_used_pages;
    if (heap_used)   *heap_used   = g_stats.heap_used;
}

void mm_get_full_stats(mm_stats_t *out) {
    if (!out) return;
    *out = g_stats;
}
