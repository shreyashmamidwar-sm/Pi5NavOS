#pragma once
#include "types.h"

/* Freestanding string/memory helpers (lib/string.c) */
void *kmemcpy(void *dst, const void *src, size_t n);
void *kmemmove(void *dst, const void *src, size_t n);
void *kmemset(void *dst, int c, size_t n);
int   kmemcmp(const void *a, const void *b, size_t n);
int   ct_memcmp(const void *a, const void *b, size_t n);
size_t kstrlen(const char *s);
int   kstrcmp(const char *a, const char *b);
int   kstrncmp(const char *a, const char *b, size_t n);

/* UART (drivers/uart/pl011.c) */
void pl011_init(uintptr_t base, uint32_t clk_hz, uint32_t baud);
void pl011_putc(uintptr_t base, char c);
int  pl011_getc_nonblock(uintptr_t base);
char pl011_getc(uintptr_t base);

/* Console (kernel/console.c) */
void console_init(void);
void kputc(char c);
void kputs(const char *s);
void kprintf(const char *fmt, ...);
void khexdump(const void *data, size_t len);
NORETURN void kpanic(const char *msg);

/* MMU & Cache (arch/aarch64/mmu.c, cache.c) */
void mmu_init_identity(void);
void dcache_clean_range(uintptr_t addr, size_t len);
void dcache_inv_range(uintptr_t addr, size_t len);
void dcache_clean_inv_range(uintptr_t addr, size_t len);

/* GIC-400 (arch/aarch64/gic400.c) */
void gic_init(void);
void gic_enable_irq(uint32_t intid, uint8_t priority, uint8_t target_cpu_mask);
uint32_t gic_ack_irq(void);
void gic_eoi_irq(uint32_t intid);

/* Timer (drivers/timer/arch_timer.c) */
void timer_init(uint32_t tick_hz);
void timer_handle_irq(void);
uint64_t timer_get_ticks(void);
uint64_t timer_get_freq(void);
uint64_t timer_get_counter(void);
uint64_t timer_ticks_to_us(uint64_t delta_cnt);

/* Memory allocator (kernel/mm.c) — coalescing free-list heap + canaries + OOM reserve */
void mm_init(uintptr_t mem_start, size_t mem_size);
void *pmm_alloc_page(void);
void pmm_free_page(void *page);
void *dma_alloc_aligned(size_t size, size_t align);
void dma_free_aligned(void *ptr);
void *kmalloc(size_t size);
void kfree(void *ptr);
void *kmalloc_emergency(size_t size);
typedef struct {
    size_t   total_pages;
    size_t   used_pages;
    size_t   heap_total;
    size_t   heap_used;
    size_t   heap_peak;
    uint32_t active_allocs;
    uint32_t oom_count;
    uint32_t double_free_count;
    uint32_t canary_faults;
} mm_stats_t;
void mm_get_stats(size_t *total_pages, size_t *used_pages, size_t *heap_used);
void mm_get_full_stats(mm_stats_t *out);
bool mm_check_heap_integrity(void);

/* Exception frame (arch/aarch64/vectors.S + kernel/exceptions.c) */
typedef struct {
    uint64_t x[31];
    uint64_t sp;
    uint64_t elr;
    uint64_t spsr;
    uint64_t esr;
    uint64_t far;
} trap_frame_t;

void exc_handle_sync(trap_frame_t *tf, uint64_t slot);
void exc_handle_irq(trap_frame_t *tf);
void exc_handle_fiq(trap_frame_t *tf);
void exc_handle_serror(trap_frame_t *tf);

/* Scheduler & Priority-Inheritance Mutex (kernel/sched.c + arch/aarch64/context.S) */
typedef void (*task_entry_t)(void *arg);
typedef struct kmutex {
    int      owner_id;     /* -1 if unlocked */
    uint32_t lock_depth;
    uint8_t  waiter_mask;  /* bitmask of blocked task IDs (MAX_TASKS=8) */
} kmutex_t;

void     sched_init(void);
int      sched_create(const char *name, task_entry_t entry, void *arg, uint8_t priority);
void     sched_yield(void);
void     sched_tick(void);
bool     sched_needs_resched(void);
void     sched_list(void);
void     kmutex_init(kmutex_t *m);
status_t kmutex_lock(kmutex_t *m);
status_t kmutex_unlock(kmutex_t *m);

/* IRQ latency & jitter telemetry (drivers/timer/arch_timer.c + kernel/exceptions.c) */
typedef struct {
    uint64_t irq_count;
    uint64_t missed_deadlines;
    uint64_t storm_drops;
    uint64_t spurious_count;
    uint64_t min_lat_us;
    uint64_t max_lat_us;
    uint64_t max_jitter_us;
    uint64_t max_isr_dur_us;
} irq_stats_t;
void timer_get_irq_stats(irq_stats_t *out);
void irq_stats_record_sample(uint64_t lat_us, uint64_t dur_us, bool missed);
void irq_stats_record_spurious(void);
void irq_stats_record_storm_drop(void);

/* Shell (kernel/shell.c) */
NORETURN void shell_run(void);
