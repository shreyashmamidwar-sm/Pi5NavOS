#include "platform.h"
#include "kernel.h"

/*
 * ARMv8 Generic Physical Timer (EL1 non-secure) — drift-free absolute CVAL mode.
 *
 * Previously used relative CNTP_TVAL_EL0 reload, which accumulated IRQ entry
 * latency as cumulative clock drift on every tick. Now programs CNTP_CVAL_EL0
 * strictly as (g_next_deadline += g_reload) with catch-up guard and tracks
 * min/max latency, jitter, ISR duration, and missed deadlines.
 */
static uint64_t g_freq_hz = 0u;
static uint64_t g_reload = 0u;
static uint64_t g_next_deadline = 0u;
static volatile uint64_t g_ticks = 0u;
static irq_stats_t g_irq_stats;

static inline uint64_t read_cntfrq(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}

static inline uint64_t read_cntpct(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static inline void write_cval(uint64_t v) {
    __asm__ volatile("msr cntp_cval_el0, %0" : : "r"(v));
}

void timer_init(uint32_t tick_hz) {
    kmemset(&g_irq_stats, 0, sizeof(g_irq_stats));
    g_irq_stats.min_lat_us = 0xFFFFFFFFFFFFFFFFULL;
    g_freq_hz = read_cntfrq();
    if (g_freq_hz == 0u || tick_hz == 0u) return;

    g_reload = g_freq_hz / tick_hz;
    if (g_reload == 0u) g_reload = 1u;

    g_next_deadline = read_cntpct() + g_reload;
    write_cval(g_next_deadline);
    /* ENABLE = 1, IMASK = 0 */
    __asm__ volatile("msr cntp_ctl_el0, %0" : : "r"(1UL));
    isb();
    gic_enable_irq(TIMER_PHYS_IRQ, 0x40u, 0x01u);
}

void timer_handle_irq(void) {
    uint64_t entry_cnt = read_cntpct();
    uint64_t lat_cnt = (entry_cnt >= g_next_deadline) ? (entry_cnt - g_next_deadline) : 0u;
    uint64_t lat_us = timer_ticks_to_us(lat_cnt);
    bool missed = false;

    g_ticks++;
    g_next_deadline += g_reload;
    /* Catch-up guard: if we fell >1 period behind, jump deadline forward to prevent IRQ storm */
    if (g_next_deadline <= entry_cnt) {
        missed = true;
        uint64_t behind = (entry_cnt - g_next_deadline) / g_reload + 1u;
        g_next_deadline += behind * g_reload;
    }
    write_cval(g_next_deadline);
    isb();

    uint64_t exit_cnt = read_cntpct();
    uint64_t dur_us = timer_ticks_to_us(exit_cnt >= entry_cnt ? (exit_cnt - entry_cnt) : 0u);
    irq_stats_record_sample(lat_us, dur_us, missed);
}

void irq_stats_record_sample(uint64_t lat_us, uint64_t dur_us, bool missed) {
    g_irq_stats.irq_count++;
    if (missed) g_irq_stats.missed_deadlines++;
    if (lat_us < g_irq_stats.min_lat_us) g_irq_stats.min_lat_us = lat_us;
    if (lat_us > g_irq_stats.max_lat_us) g_irq_stats.max_lat_us = lat_us;
    if (g_irq_stats.max_lat_us >= g_irq_stats.min_lat_us) {
        g_irq_stats.max_jitter_us = g_irq_stats.max_lat_us - g_irq_stats.min_lat_us;
    }
    if (dur_us > g_irq_stats.max_isr_dur_us) g_irq_stats.max_isr_dur_us = dur_us;
}

void irq_stats_record_spurious(void) {
    g_irq_stats.spurious_count++;
}

void irq_stats_record_storm_drop(void) {
    g_irq_stats.storm_drops++;
}

void timer_get_irq_stats(irq_stats_t *out) {
    if (!out) return;
    *out = g_irq_stats;
    if (out->irq_count == 0u) out->min_lat_us = 0u;
}

uint64_t timer_get_ticks(void)   { return g_ticks; }
uint64_t timer_get_freq(void)    { return g_freq_hz; }
uint64_t timer_get_counter(void) { return read_cntpct(); }

uint64_t timer_ticks_to_us(uint64_t delta_cnt) {
    if (g_freq_hz == 0u) return 0u;
    return (delta_cnt * 1000000UL) / g_freq_hz;
}
