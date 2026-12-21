#include "kernel.h"

/*
 * Real-time priority scheduler with:
 *   - Preemptive round-robin time-slice flag (SLICE_TICKS) set in sched_tick()
 *   - Fixed round-robin tie-breaking (strict '<' from next slot)
 *   - Proper task-count cleanup on task exit (no slot/count leak)
 *   - Transitive Priority Inheritance Protocol (PIP) mutexes preventing
 *     unbounded priority inversion (Low holds lock -> High blocks -> Low inherits High)
 *   - Anti-starvation aging ONLY on non-RT tasks (priority >= 8), preserving RT ceiling
 */
#define MAX_TASKS      8
#define TASK_STACK_SZ  8192u
#define SLICE_TICKS    5u
#define MAX_LOCKS_HOLD 4

typedef enum {
    TASK_UNUSED = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED
} task_state_t;

typedef struct {
    char          name[24];
    task_state_t  state;
    uint8_t       base_priority;
    uint8_t       eff_priority;
    uint8_t       slice_rem;
    uint16_t      wait_ticks;
    uint64_t      sp;
    uint64_t      ticks;
    kmutex_t     *waiting_on;
    kmutex_t     *held[MAX_LOCKS_HOLD];
    task_entry_t  entry;
    void         *arg;
} task_t;

extern void cpu_context_switch(uint64_t *old_sp, uint64_t new_sp);

static task_t   g_tasks[MAX_TASKS];
static uint8_t  g_stacks[MAX_TASKS][TASK_STACK_SZ] ALIGNED(16);
static int      g_current = 0;
static int      g_count = 0;
static volatile bool g_need_resched = false;

static inline uint64_t irq_save(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif; msr daifset, #2" : "=r"(daif) : : "memory");
    return daif;
}

static inline void irq_restore(uint64_t daif) {
    __asm__ volatile("msr daif, %0" : : "r"(daif) : : "memory");
}

static void recompute_eff_priority(int tid) {
    task_t *t = &g_tasks[tid];
    uint8_t best = t->base_priority;
    for (int i = 0; i < MAX_LOCKS_HOLD; i++) {
        kmutex_t *m = t->held[i];
        if (!m) continue;
        for (int w = 0; w < MAX_TASKS; w++) {
            if ((m->waiter_mask & (uint8_t)(1u << w)) != 0u && g_tasks[w].state == TASK_BLOCKED) {
                if (g_tasks[w].eff_priority < best) {
                    best = g_tasks[w].eff_priority;
                }
            }
        }
    }
    t->eff_priority = best;
}

/* Transitive Priority Inheritance boost along wait chain (depth-bounded against deadlocks) */
static void boost_chain(int owner_id, uint8_t prio) {
    int cur = owner_id;
    for (int depth = 0; depth < MAX_TASKS && cur >= 0 && cur < MAX_TASKS; depth++) {
        if (g_tasks[cur].eff_priority <= prio) break;
        g_tasks[cur].eff_priority = prio;
        kmutex_t *next_lock = g_tasks[cur].waiting_on;
        if (!next_lock || next_lock->owner_id < 0) break;
        cur = next_lock->owner_id;
    }
}

static void task_trampoline(void) {
    task_t *t = &g_tasks[g_current];
    __asm__ volatile("msr daifclr, #2" : : : "memory");
    if (t->entry) {
        t->entry(t->arg);
    }
    uint64_t flags = irq_save();
    /* Release any abandoned locks defensively on exit */
    for (int i = 0; i < MAX_LOCKS_HOLD; i++) {
        if (t->held[i]) {
            (void)kmutex_unlock(t->held[i]);
        }
    }
    t->state = TASK_UNUSED;
    t->waiting_on = NULL;
    if (g_count > 0) g_count--;
    irq_restore(flags);
    for (;;) {
        sched_yield();
        wfe();
    }
}

void sched_init(void) {
    kmemset(g_tasks, 0, sizeof(g_tasks));
    kmemcpy(g_tasks[0].name, "init/shell", 11u);
    g_tasks[0].state = TASK_RUNNING;
    g_tasks[0].base_priority = 10u;
    g_tasks[0].eff_priority = 10u;
    g_tasks[0].slice_rem = SLICE_TICKS;
    g_current = 0;
    g_count = 1;
    g_need_resched = false;
}

int sched_create(const char *name, task_entry_t entry, void *arg, uint8_t priority) {
    if (!name || !entry) return STATUS_ERR_INVALID;
    uint64_t flags = irq_save();
    for (int i = 1; i < MAX_TASKS; i++) {
        if (g_tasks[i].state == TASK_UNUSED) {
            task_t *t = &g_tasks[i];
            kmemset(t, 0, sizeof(*t));
            size_t nlen = kstrlen(name);
            if (nlen >= sizeof(t->name)) nlen = sizeof(t->name) - 1u;
            kmemcpy(t->name, name, nlen);
            t->base_priority = priority;
            t->eff_priority = priority;
            t->slice_rem = SLICE_TICKS;
            t->entry = entry;
            t->arg = arg;
            t->state = TASK_READY;

            uintptr_t top = (uintptr_t)&g_stacks[i][TASK_STACK_SZ];
            uint64_t *frame = (uint64_t *)(top - 12u * sizeof(uint64_t));
            kmemset(frame, 0, 12u * sizeof(uint64_t));
            frame[11] = (uint64_t)(uintptr_t)task_trampoline;
            t->sp = (uint64_t)(uintptr_t)frame;
            g_count++;
            if (priority < g_tasks[g_current].eff_priority) {
                g_need_resched = true;
            }
            irq_restore(flags);
            return i;
        }
    }
    irq_restore(flags);
    return STATUS_ERR_FULL;
}

static int pick_next(void) {
    int best = -1;
    uint8_t best_prio = 255u;
    /* Strict '<' starting at next slot yields fair round-robin within equal priority */
    for (int step = 1; step <= MAX_TASKS; step++) {
        int idx = (g_current + step) % MAX_TASKS;
        if (g_tasks[idx].state == TASK_READY || g_tasks[idx].state == TASK_RUNNING) {
            if (g_tasks[idx].eff_priority < best_prio) {
                best = idx;
                best_prio = g_tasks[idx].eff_priority;
            }
        }
    }
    return (best >= 0) ? best : g_current;
}

void sched_yield(void) {
    uint64_t flags = irq_save();
    g_need_resched = false;
    int next = pick_next();
    if (next == g_current) {
        g_tasks[g_current].slice_rem = SLICE_TICKS;
        irq_restore(flags);
        return;
    }
    int prev = g_current;
    if (g_tasks[prev].state == TASK_RUNNING) {
        g_tasks[prev].state = TASK_READY;
    }
    g_tasks[next].state = TASK_RUNNING;
    g_tasks[next].wait_ticks = 0u;
    g_tasks[next].slice_rem = SLICE_TICKS;
    g_current = next;
    cpu_context_switch(&g_tasks[prev].sp, g_tasks[next].sp);
    irq_restore(flags);
}

void sched_tick(void) {
    task_t *cur = &g_tasks[g_current];
    cur->ticks++;
    if (cur->slice_rem > 0u) cur->slice_rem--;

    /* Anti-starvation aging ONLY for non-RT tasks (base_priority >= 8) */
    for (int i = 0; i < MAX_TASKS; i++) {
        if (g_tasks[i].state == TASK_READY && g_tasks[i].base_priority >= 8u) {
            if (g_tasks[i].wait_ticks < 1000u) g_tasks[i].wait_ticks++;
            if (g_tasks[i].wait_ticks >= 50u && g_tasks[i].eff_priority > 8u) {
                g_tasks[i].eff_priority--;
                g_tasks[i].wait_ticks = 0u;
            }
        }
        if (g_tasks[i].state == TASK_READY && g_tasks[i].eff_priority < cur->eff_priority) {
            g_need_resched = true;
        }
    }
    if (cur->slice_rem == 0u) {
        g_need_resched = true;
    }
}

bool sched_needs_resched(void) {
    return g_need_resched;
}

void kmutex_init(kmutex_t *m) {
    if (!m) return;
    m->owner_id = -1;
    m->lock_depth = 0u;
    m->waiter_mask = 0u;
}

status_t kmutex_lock(kmutex_t *m) {
    if (!m) return STATUS_ERR_INVALID;
    uint64_t flags = irq_save();
    for (;;) {
        if (m->owner_id < 0) {
            m->owner_id = g_current;
            m->lock_depth = 1u;
            m->waiter_mask &= (uint8_t)~(1u << g_current);
            g_tasks[g_current].waiting_on = NULL;
            for (int i = 0; i < MAX_LOCKS_HOLD; i++) {
                if (!g_tasks[g_current].held[i]) {
                    g_tasks[g_current].held[i] = m;
                    break;
                }
            }
            irq_restore(flags);
            return STATUS_OK;
        }
        if (m->owner_id == g_current) {
            if (m->lock_depth == 0xFFFFFFFFu) {
                irq_restore(flags);
                return STATUS_ERR_INVALID;
            }
            m->lock_depth++;
            irq_restore(flags);
            return STATUS_OK;
        }
        /* Detect direct deadlock cycle before blocking */
        int walker = m->owner_id;
        for (int d = 0; d < MAX_TASKS && walker >= 0; d++) {
            if (walker == g_current) {
                irq_restore(flags);
                return STATUS_ERR_INVALID; /* Deadlock prevented! */
            }
            kmutex_t *wl = g_tasks[walker].waiting_on;
            walker = wl ? wl->owner_id : -1;
        }
        /* Priority Inheritance: boost lock owner chain immediately */
        m->waiter_mask |= (uint8_t)(1u << g_current);
        g_tasks[g_current].waiting_on = m;
        g_tasks[g_current].state = TASK_BLOCKED;
        boost_chain(m->owner_id, g_tasks[g_current].eff_priority);
        irq_restore(flags);
        sched_yield();
        flags = irq_save();
    }
}

status_t kmutex_unlock(kmutex_t *m) {
    if (!m) return STATUS_ERR_INVALID;
    uint64_t flags = irq_save();
    if (m->owner_id != g_current) {
        irq_restore(flags);
        return STATUS_ERR_DENIED;
    }
    if (m->lock_depth > 1u) {
        m->lock_depth--;
        irq_restore(flags);
        return STATUS_OK;
    }
    for (int i = 0; i < MAX_LOCKS_HOLD; i++) {
        if (g_tasks[g_current].held[i] == m) {
            g_tasks[g_current].held[i] = NULL;
        }
    }
    m->owner_id = -1;
    m->lock_depth = 0u;
    /* Wake highest-priority blocked waiter */
    int best_w = -1;
    uint8_t best_p = 255u;
    for (int w = 0; w < MAX_TASKS; w++) {
        if ((m->waiter_mask & (uint8_t)(1u << w)) != 0u && g_tasks[w].state == TASK_BLOCKED) {
            if (g_tasks[w].eff_priority < best_p) {
                best_p = g_tasks[w].eff_priority;
                best_w = w;
            }
        }
    }
    if (best_w >= 0) {
        g_tasks[best_w].state = TASK_READY;
        g_tasks[best_w].waiting_on = NULL;
        m->waiter_mask &= (uint8_t)~(1u << best_w);
    }
    recompute_eff_priority(g_current);
    if (best_w >= 0 && g_tasks[best_w].eff_priority < g_tasks[g_current].eff_priority) {
        g_need_resched = true;
    }
    irq_restore(flags);
    if (g_need_resched) sched_yield();
    return STATUS_OK;
}

void sched_list(void) {
    kprintf("ID  NAME                BASE  EFF   STATE    TICKS\n");
    for (int i = 0; i < MAX_TASKS; i++) {
        if (g_tasks[i].state == TASK_UNUSED) continue;
        const char *st = (g_tasks[i].state == TASK_RUNNING) ? "RUN" :
                         (g_tasks[i].state == TASK_BLOCKED) ? "BLK" : "RDY";
        kprintf("%-3d %-19s %-5u %-5u %-8s %lu\n",
                i, g_tasks[i].name,
                (uint32_t)g_tasks[i].base_priority,
                (uint32_t)g_tasks[i].eff_priority,
                st, g_tasks[i].ticks);
    }
    kprintf("Active slots: %d/%d\n", g_count, MAX_TASKS);
}
