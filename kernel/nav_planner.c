#include "robot_nav.h"
#include "kernel.h"

/*
 * Dynamic Obstacle Braking, Detour Re-Routing (MIT-WPU MAPK1 graph),
 * and Narrow Corridor / Dead-End Checker (Cases 3 & 4).
 */
void nav_planner_init(nav_planner_t *pl) {
    if (!pl) return;
    kmemset(pl, 0, sizeof(*pl));
    pl->status_msg = "OK";
}

void nav_planner_block_edge(nav_planner_t *pl, uint16_t edge_idx, bool blocked) {
    if (!pl || edge_idx >= MAPK_MAX_EDGES) return;
    pl->blocked_edges[edge_idx] = blocked;
}

static int find_node_id(const map_state_t *map, const char *id) {
    for (uint16_t i = 0u; i < map->num_nodes; i++) {
        if (kstrcmp(map->nodes[i].id, id) == 0) return (int)i;
    }
    return -1;
}

/* Dijkstra respecting dynamically blocked edges; reports "Goal Unreachable" if disconnected */
status_t nav_route_dynamic(const map_state_t *map, nav_planner_t *pl,
                           const char *from_id, const char *to_id, map_route_t *out) {
    if (!map || !map->loaded || !pl || !from_id || !to_id || !out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));
    int src = find_node_id(map, from_id);
    int dst = find_node_id(map, to_id);
    if (src < 0 || dst < 0) {
        pl->goal_unreachable = true;
        pl->status_msg = "Goal Unreachable";
        return STATUS_ERR_INVALID;
    }

    uint32_t dist[MAPK_MAX_NODES];
    int16_t  prev[MAPK_MAX_NODES];
    bool     vis[MAPK_MAX_NODES];
    for (uint16_t i = 0u; i < map->num_nodes; i++) {
        dist[i] = 0xFFFFFFFFu;
        prev[i] = -1;
        vis[i] = false;
    }
    dist[src] = 0u;

    for (uint16_t iter = 0u; iter < map->num_nodes; iter++) {
        int u = -1;
        uint32_t best = 0xFFFFFFFFu;
        for (uint16_t i = 0u; i < map->num_nodes; i++) {
            if (!vis[i] && dist[i] < best) {
                best = dist[i];
                u = (int)i;
            }
        }
        if (u < 0 || u == dst) break;
        vis[u] = true;

        for (uint16_t e = 0u; e < map->num_edges; e++) {
            if (pl->blocked_edges[e]) continue;
            uint16_t a = map->edges[e].a;
            uint16_t b = map->edges[e].b;
            int v = -1;
            if ((int)a == u) v = (int)b;
            else if ((int)b == u) v = (int)a;
            if (v < 0 || vis[v]) continue;
            if ((uint32_t)map->edges[e].weight >= (0xFFFFFFFFu - dist[u])) continue;
            uint32_t nd = dist[u] + (uint32_t)map->edges[e].weight;
            if (nd < dist[v]) {
                dist[v] = nd;
                prev[v] = (int16_t)u;
            }
        }
    }

    if (dist[dst] == 0xFFFFFFFFu) {
        pl->goal_unreachable = true;
        pl->status_msg = "Goal Unreachable";
        return STATUS_ERR_UNSUPP;
    }

    uint16_t rev[MAPK_MAX_NODES];
    uint16_t cnt = 0u;
    int cur = dst;
    while (cur >= 0 && cnt < MAPK_MAX_NODES) {
        rev[cnt++] = (uint16_t)cur;
        if (cur == src) break;
        cur = prev[cur];
    }
    for (uint16_t i = 0u; i < cnt; i++) {
        out->node_indices[i] = rev[cnt - 1u - i];
    }
    out->count = cnt;
    out->total_cost = dist[dst];
    pl->goal_unreachable = false;
    pl->status_msg = "OK";
    pl->replan_count++;
    return STATUS_OK;
}

/*
 * Checks forward swept corridor for dynamic obstacles.
 * Returns true if EMERGENCY STOP is required (obstacle <= safe braking distance).
 */
bool nav_check_dynamic_obstacle(const nav_obstacle_t *obs, size_t n_obs,
                                int32_t cur_speed_mms, int32_t *out_speed_cap_mms,
                                int32_t *out_min_fwd_mm) {
    if (out_speed_cap_mms) *out_speed_cap_mms = NAV_MAX_LIN_VEL_MMS;
    if (out_min_fwd_mm)    *out_min_fwd_mm = 0x7FFFFFFF;
    if (!obs || n_obs == 0u) return false;

    int64_t d_brake = nav_safe_braking_dist_mm(cur_speed_mms, (int32_t)NAV_CTRL_DT_MS * 2);
    int32_t half_corridor = NAV_ROBOT_RADIUS_MM + NAV_PREF_CLEARANCE_MM;
    int32_t min_clear_fwd = 0x7FFFFFFF;
    bool estop = false;

    for (size_t i = 0u; i < n_obs && i < NAV_MAX_OBSTACLES; i++) {
        if (obs[i].fwd_mm < 0) continue; /* Behind robot */
        int32_t eff_lat = nav_abs_i32(obs[i].lat_mm) - obs[i].radius_mm;
        if (eff_lat > half_corridor) continue; /* Safely outside swept path */

        int32_t gap_fwd = obs[i].fwd_mm - obs[i].radius_mm - NAV_ROBOT_RADIUS_MM;
        if (gap_fwd < min_clear_fwd) min_clear_fwd = gap_fwd;

        if ((int64_t)gap_fwd <= d_brake) {
            estop = true;
            if (out_speed_cap_mms) *out_speed_cap_mms = 0;
        } else if ((int64_t)gap_fwd <= d_brake * 2) {
            /* Caution zone: cap speed smoothly so stopping distance stays safe */
            int32_t cap = (int32_t)nav_isqrt_u64((uint64_t)gap_fwd * (uint64_t)NAV_MAX_LIN_DECEL_MMS2);
            if (cap < NAV_NARROW_LIN_VEL_MMS) cap = NAV_NARROW_LIN_VEL_MMS;
            if (out_speed_cap_mms && cap < *out_speed_cap_mms) *out_speed_cap_mms = cap;
        }
    }
    if (out_min_fwd_mm) *out_min_fwd_mm = min_clear_fwd;
    return estop;
}

/*
 * Evaluates narrow corridor clearance & dead ends.
 * Refuses entry (STATUS_ERR_UNSUPP / "Goal Unreachable") when width cannot fit
 * robot safely or dead-end wall blocks progress with no lateral escape.
 */
status_t nav_eval_corridor(const nav_corridor_t *cor, bool *out_narrow_mode,
                           int32_t *out_speed_cap_mms, int32_t *out_center_wz_mrads) {
    if (out_narrow_mode)      *out_narrow_mode = false;
    if (out_speed_cap_mms)    *out_speed_cap_mms = NAV_MAX_LIN_VEL_MMS;
    if (out_center_wz_mrads)  *out_center_wz_mrads = 0;
    if (!cor || !cor->valid) return STATUS_OK;

    int32_t total_width = cor->left_clearance_mm + cor->right_clearance_mm;
    int32_t hard_min_width = 2 * (NAV_ROBOT_RADIUS_MM + NAV_MIN_CLEARANCE_MM);
    int32_t pref_width     = 2 * (NAV_ROBOT_RADIUS_MM + NAV_PREF_CLEARANCE_MM);

    /* Dead-end wall blocking forward progress */
    if (cor->front_wall_mm <= NAV_ROBOT_RADIUS_MM + NAV_MIN_CLEARANCE_MM) {
        if (out_speed_cap_mms) *out_speed_cap_mms = 0;
        return STATUS_ERR_UNSUPP;
    }
    /* Hallway narrower than physical chassis + minimum safety clearance -> do not clip! */
    if (total_width < hard_min_width) {
        if (out_speed_cap_mms) *out_speed_cap_mms = 0;
        return STATUS_ERR_UNSUPP;
    }
    /* Tight navigable corridor: crawl + proportional centering (positive wz steers left) */
    if (total_width < pref_width) {
        if (out_narrow_mode)   *out_narrow_mode = true;
        if (out_speed_cap_mms) *out_speed_cap_mms = NAV_NARROW_LIN_VEL_MMS;
        int32_t err = cor->left_clearance_mm - cor->right_clearance_mm;
        int32_t wz = (err * 3) / 2; /* 1.5 mrad/s per mm asymmetry */
        if (wz > 600)  wz = 600;
        if (wz < -600) wz = -600;
        if (out_center_wz_mrads) *out_center_wz_mrads = wz;
    }
    return STATUS_OK;
}
