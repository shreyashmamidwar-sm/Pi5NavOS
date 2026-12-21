#include "platform.h"
#include "kernel.h"
#include "fdt.h"
#include "rp1_io.h"
#include "nmea.h"
#include "usb_guard.h"
#include "radio_policy.h"
#include "gfx.h"
#include "boot_verify.h"
#include "auth.h"
#include "lockdown.h"
#include "storage.h"
#include "map_engine.h"
#include "robot_nav.h"

static uint32_t g_test_fb[320u * 240u] ALIGNED(64);
static fb_surface_t g_fb;
static uint8_t g_kv_backing[64u * BLK_SIZE];
static pfkv_t g_kv;
static map_state_t g_map;
static map_route_t g_route;
static auth_state_t g_auth;

static bool is_safe_node_id(const char *s) {
    size_t n = kstrlen(s);
    if (n == 0u || n > 23u) return false;
    for (size_t i = 0u; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

static bool require_admin(void) {
    if (!auth_is_admin(&g_auth)) {
        kputs("[auth] DENIED: admin privileges required (unprovisioned or locked in fail-closed mode).\n");
        return false;
    }
    return true;
}

static void read_line(char *buf, size_t cap) {
    size_t n = 0u;
    for (;;) {
        char c = pl011_getc(UART_CONSOLE_BASE);
        if (c == '\r' || c == '\n') {
            kputs("\n");
            buf[n] = '\0';
            return;
        }
        if ((c == '\b' || c == 0x7F) && n > 0u) {
            n--;
            kputs("\b \b");
            continue;
        }
        if (c >= 32 && c < 127 && n + 1u < cap) {
            buf[n++] = c;
            if (n > 5u && kstrncmp(buf, "auth ", 5u) == 0) kputc('*');
            else kputc(c);
        }
    }
}

static void cmd_help(void) {
    kputs(
        "Pi5NavOS commands:\n"
        "  help            - list commands\n"
        "  status          - platform & subsystem summary\n"
        "  mem             - PMM, coalescing heap, OOM & canary stats\n"
        "  tasks           - scheduler task table (base/effective PIP prio)\n"
        "  irq-stats       - real-time timer IRQ latency/jitter/storm telemetry\n"
        "  usb-audit       - run USB descriptor guard self-test\n"
        "  gnss-test       - run hardened NMEA-0183 parser test\n"
        "  radio           - show radio kill policy status\n"
        "  gfx-bench       - benchmark software 2D rasterizer (NEON/C)\n"
        "  verify-test     - run SHA-256 / NAVIMG1 fail-closed test\n"
        "  lockdown        - run production lockdown audit\n"
        "  storage-health  - show A/B CRC32C KV store health\n"
        "  storage-test    - run torn-superblock recovery self-test\n"
        "  map-info        - show loaded campus MAPK1 geometry stats\n"
        "  map-pois        - list campus buildings/gates/lawns & verification status\n"
        "  map-route A B   - offline shortest path + compass turn-by-turn directions\n"
        "  map-render      - render campus vector map + route into framebuffer & time it\n"
        "  robot-nav-test  - run kidnapped-robot & sensor-dropout failsafe self-test\n"
        "  auth PASS       - unlock admin commands (rate-limited, salted SHA-256)\n"
        "  logout          - drop admin privileges\n"
        "  halt            - park CPU safely (admin)\n"
    );
}

NORETURN void shell_run(void) {
#if CONFIG_LOCKDOWN
    kputs("[lockdown] Interactive UART shell disabled in production build.\n");
    for (;;) { wfi(); }
#else
    fb_init_buffer(&g_fb, g_test_fb, 320u, 240u, 320u);
    blkdev_t *ram = ramdisk_create(g_kv_backing, 64u);
    (void)pfkv_format(&g_kv, ram, 1000u);
    (void)map_load_embedded(&g_map);
    auth_init(&g_auth);

    char line[96];
    kputs("\nType 'help' for commands.\n");
    for (;;) {
        kputs("pi5nav> ");
        read_line(line, sizeof(line));
        if (line[0] == '\0') continue;

        if (kstrcmp(line, "help") == 0) {
            cmd_help();
        } else if (kstrcmp(line, "status") == 0) {
            kprintf("Platform : %s\n", PLATFORM_NAME);
            kprintf("Uptime   : %lu ticks (%lu Hz timer)\n", timer_get_ticks(), timer_get_freq());
            kprintf("USB      : %s\n", CONFIG_ENABLE_USB ? "ENABLED" : "DISABLED (UART/SPI/I2C sensors)");
            kprintf("Radios   : %s\n", radio_policy_enabled() ? "ENABLED" : "DISABLED (offline-only)");
            kprintf("NEON     : %s\n", gfx_neon_available() ? "AVAILABLE" : "PORTABLE-C");
        } else if (kstrcmp(line, "mem") == 0) {
            mm_stats_t ms;
            mm_get_full_stats(&ms);
            kprintf("PMM: %lu/%lu pages, heap: %lu/%lu B (peak=%lu), active=%u, oom=%u, dblfree=%u, canary=%u, ok=%u\n",
                    (unsigned long)ms.used_pages, (unsigned long)ms.total_pages,
                    (unsigned long)ms.heap_used, (unsigned long)ms.heap_total,
                    (unsigned long)ms.heap_peak, ms.active_allocs,
                    ms.oom_count, ms.double_free_count, ms.canary_faults,
                    mm_check_heap_integrity() ? 1u : 0u);
        } else if (kstrcmp(line, "tasks") == 0) {
            sched_list();
        } else if (kstrcmp(line, "irq-stats") == 0) {
            irq_stats_t qs;
            timer_get_irq_stats(&qs);
            kprintf("IRQ: count=%lu min_lat=%luus max_lat=%luus jitter=%luus isr_max=%luus missed=%lu spurious=%lu storm=%lu\n",
                    qs.irq_count, qs.min_lat_us, qs.max_lat_us, qs.max_jitter_us,
                    qs.max_isr_dur_us, qs.missed_deadlines, qs.spurious_count, qs.storm_drops);
        } else if (kstrcmp(line, "usb-audit") == 0) {
            if (require_admin()) {
                kprintf("usb_guard_self_test: %s\n", usb_guard_self_test() == STATUS_OK ? "PASS" : "FAIL");
            }
        } else if (kstrcmp(line, "gnss-test") == 0) {
            kprintf("nmea_self_test: %s\n", nmea_self_test() == STATUS_OK ? "PASS" : "FAIL");
        } else if (kstrcmp(line, "radio") == 0) {
            radio_policy_init();
        } else if (kstrcmp(line, "gfx-bench") == 0) {
            gfx_bench_result_t r;
            gfx_run_benchmark(&g_fb, &r);
            kprintf("gfx-bench %ux%u neon=%u: fill=%luus blend=%luus line=%luus total=%luus\n",
                    r.width, r.height, r.used_neon ? 1u : 0u,
                    r.fill_us, r.blend_us, r.line_us, r.total_us);
        } else if (kstrcmp(line, "verify-test") == 0) {
            if (require_admin()) {
                kprintf("boot_verify_self_test: %s\n", boot_verify_self_test() == STATUS_OK ? "PASS" : "FAIL");
            }
        } else if (kstrcmp(line, "lockdown") == 0) {
            if (require_admin()) {
                lockdown_report_t rep;
                lockdown_audit(&rep);
                lockdown_print(&rep);
            }
        } else if (kstrcmp(line, "storage-health") == 0) {
            pfkv_health_t h;
            pfkv_health(&g_kv, &h);
            kprintf("pfkv mounted=%u gen=%lu writes=%lu wear=%u%% crc_err=%lu io_err=%lu free=%u ro=%u\n",
                    h.mounted ? 1u : 0u, h.generation, h.total_writes, h.wear_pct,
                    h.crc_errors, h.io_errors, h.free_blocks, h.degraded_ro ? 1u : 0u);
        } else if (kstrcmp(line, "storage-test") == 0) {
            if (require_admin()) {
                kprintf("pfkv_self_test: %s\n", pfkv_self_test() == STATUS_OK ? "PASS" : "FAIL");
            }
        } else if (kstrncmp(line, "auth ", 5u) == 0) {
            status_t st = auth_try_login(&g_auth, line + 5u, kstrlen(line + 5u), timer_get_ticks());
            kmemset(line, 0, sizeof(line));
            if (st == STATUS_OK) kputs("[auth] Admin session unlocked.\n");
            else if (st == STATUS_ERR_TIMEOUT) kputs("[auth] Rate-limited; retry after lockout.\n");
            else if (st == STATUS_ERR_DENIED) kputs("[auth] Admin hash not provisioned (fail-closed).\n");
            else kputs("[auth] Invalid credentials.\n");
        } else if (kstrcmp(line, "logout") == 0) {
            auth_logout(&g_auth);
            kputs("[auth] Logged out.\n");
        } else if (kstrcmp(line, "map-info") == 0) {
            kprintf("map loaded=%u frame=%ux%u roads=%u features=%u nodes=%u edges=%u crc32c=0x%08x (georef=UNVERIFIED)\n",
                    g_map.loaded ? 1u : 0u, g_map.world_w, g_map.world_h,
                    g_map.num_roads, g_map.num_features, g_map.num_nodes, g_map.num_edges, g_map.crc32c);
        } else if (kstrcmp(line, "map-pois") == 0) {
            map_list_pois(&g_map);
        } else if (kstrncmp(line, "map-route ", 10u) == 0) {
            char a[24], b[24];
            size_t ai = 0u, bi = 0u, p = 10u;
            while (line[p] == ' ') p++;
            while (line[p] && line[p] != ' ' && ai < 23u) a[ai++] = line[p++];
            a[ai] = '\0';
            while (line[p] == ' ') p++;
            while (line[p] && line[p] != ' ' && bi < 23u) b[bi++] = line[p++];
            b[bi] = '\0';
            if (!is_safe_node_id(a) || !is_safe_node_id(b)) {
                kputs("[map] Invalid node ID characters (allowed: A-Z, a-z, 0-9, '_').\n");
            } else if (map_route_shortest(&g_map, a, b, &g_route) == STATUS_OK) {
                map_step_t steps[MAPK_MAX_NODES];
                uint16_t nsteps = map_compute_directions(&g_map, &g_route, steps, MAPK_MAX_NODES);
                kprintf("Route %s -> %s (cost=%u px, %u steps):\n", a, b, g_route.total_cost, nsteps);
                for (uint16_t i = 0u; i < nsteps; i++) {
                    kprintf("  %2u. %-12s head=%-2s dist=%3upx -> %s\n",
                            i + 1u,
                            map_turn_name(steps[i].turn),
                            map_dir_name(steps[i].heading),
                            steps[i].dist_px,
                            g_map.nodes[steps[i].to_node].id);
                }
            } else {
                kprintf("No route found for '%s' -> '%s'\n", a, b);
            }
        } else if (kstrcmp(line, "map-render") == 0) {
            uint64_t t0 = timer_get_counter();
            map_render(&g_map, &g_fb, 220, 540, 64u, &g_route, 170, 946);
            uint64_t t1 = timer_get_counter();
            kprintf("map-render %ux%u done in %lu us (neon=%u)\n",
                    g_fb.width, g_fb.height, timer_ticks_to_us(t1 - t0),
                    gfx_neon_available() ? 1u : 0u);
        } else if (kstrcmp(line, "robot-nav-test") == 0) {
            kprintf("robot_nav_self_test: %s\n", robot_nav_self_test() == STATUS_OK ? "PASS" : "FAIL");
        } else if (kstrcmp(line, "halt") == 0) {
            if (require_admin()) {
                kputs("Halting CPU.\n");
                for (;;) { wfe(); }
            }
        } else {
            kprintf("Unknown command: %s\n", line);
        }
    }
#endif
}
