#include "map_engine.h"
#include "campus_map_data.h"
#include "crypto.h"
#include "kernel.h"

/*
 * Bounds-checked MAPK1 loader, offline Dijkstra router, and 2D vector renderer.
 * Zero dynamic allocation; verifies Castagnoli CRC32C before accepting geometry.
 */
static const uint8_t MAPK_MAGIC[8] = { 'M', 'A', 'P', 'K', '1', 0, 0, 0 };

static bool need(size_t pos, size_t bytes, size_t end) {
    return pos <= end && bytes <= (end - pos);
}

static void copy_zstr(char *dst, size_t cap, const uint8_t *src, size_t src_len) {
    size_t n = (src_len < cap - 1u) ? src_len : (cap - 1u);
    kmemcpy(dst, src, n);
    dst[n] = '\0';
}

status_t map_load_pack(map_state_t *st, const uint8_t *buf, size_t len) {
    if (!st || !buf) return STATUS_ERR_INVALID;
    kmemset(st, 0, sizeof(*st));

    /* Header: 28 bytes fields + 4 bytes CRC32C = 32 bytes */
    if (len < 32u) return STATUS_ERR_BOUNDS;
    if (kmemcmp(buf, MAPK_MAGIC, 8u) != 0) return STATUS_ERR_INVALID;

    uint32_t ver       = read_le32(buf + 8u);
    uint16_t world_w   = read_le16(buf + 12u);
    uint16_t world_h   = read_le16(buf + 14u);
    uint16_t n_roads   = read_le16(buf + 16u);
    uint16_t n_feats   = read_le16(buf + 18u);
    uint16_t n_nodes   = read_le16(buf + 20u);
    uint16_t n_edges   = read_le16(buf + 22u);
    uint32_t pay_len   = read_le32(buf + 24u);
    uint32_t stored_crc = read_le32(buf + 28u);

    if (ver != 1u) return STATUS_ERR_UNSUPP;
    if (pay_len != (uint32_t)(len - 32u)) return STATUS_ERR_BOUNDS;
    if (n_roads > MAPK_MAX_ROADS || n_feats > MAPK_MAX_FEATURES ||
        n_nodes > MAPK_MAX_NODES || n_edges > MAPK_MAX_EDGES) {
        return STATUS_ERR_BOUNDS;
    }

    /* Verify CRC32C over header[0..28] + payload */
    uint32_t crc = crc32c_update(0u, buf, 28u);
    crc = crc32c_update(crc, buf + 32u, pay_len);
    if (crc != stored_crc) return STATUS_ERR_CRC;

    size_t pos = 32u;
    for (uint16_t i = 0u; i < n_roads; i++) {
        if (!need(pos, 4u, len)) return STATUS_ERR_BOUNDS;
        uint16_t w = read_le16(buf + pos);
        uint16_t npts = read_le16(buf + pos + 2u);
        pos += 4u;
        if (npts > MAPK_MAX_ROAD_PTS || !need(pos, (size_t)npts * 4u, len)) {
            return STATUS_ERR_BOUNDS;
        }
        st->roads[i].width = w;
        st->roads[i].npts = npts;
        for (uint16_t p = 0u; p < npts; p++) {
            st->roads[i].x[p] = read_le16(buf + pos);
            st->roads[i].y[p] = read_le16(buf + pos + 2u);
            pos += 4u;
        }
    }

    for (uint16_t i = 0u; i < n_feats; i++) {
        if (!need(pos, 64u, len)) return STATUS_ERR_BOUNDS;
        map_feature_t *f = &st->features[i];
        f->kind           = buf[pos + 0u];
        f->shape          = buf[pos + 1u];
        f->label_verified = buf[pos + 2u];
        f->x = read_le16(buf + pos + 4u);
        f->y = read_le16(buf + pos + 6u);
        f->w = read_le16(buf + pos + 8u);
        f->h = read_le16(buf + pos + 10u);
        copy_zstr(f->id, sizeof(f->id), buf + pos + 12u, 24u);
        copy_zstr(f->label, sizeof(f->label), buf + pos + 36u, 28u);
        pos += 64u;
    }

    for (uint16_t i = 0u; i < n_nodes; i++) {
        if (!need(pos, 28u, len)) return STATUS_ERR_BOUNDS;
        copy_zstr(st->nodes[i].id, sizeof(st->nodes[i].id), buf + pos, 24u);
        st->nodes[i].x = read_le16(buf + pos + 24u);
        st->nodes[i].y = read_le16(buf + pos + 26u);
        pos += 28u;
    }

    for (uint16_t i = 0u; i < n_edges; i++) {
        if (!need(pos, 6u, len)) return STATUS_ERR_BOUNDS;
        uint16_t a = read_le16(buf + pos);
        uint16_t b = read_le16(buf + pos + 2u);
        uint16_t w = read_le16(buf + pos + 4u);
        if (a >= n_nodes || b >= n_nodes || a == b || w == 0u) return STATUS_ERR_BOUNDS;
        st->edges[i].a = a;
        st->edges[i].b = b;
        st->edges[i].weight = w;
        pos += 6u;
    }

    if (pos != len) return STATUS_ERR_BOUNDS;

    st->world_w = world_w;
    st->world_h = world_h;
    st->num_roads = n_roads;
    st->num_features = n_feats;
    st->num_nodes = n_nodes;
    st->num_edges = n_edges;
    st->crc32c = crc;
    st->loaded = true;
    return STATUS_OK;
}

status_t map_load_embedded(map_state_t *st) {
    return map_load_pack(st, CAMPUS_MAPPACK_DATA, CAMPUS_MAPPACK_SIZE);
}

static int find_node(const map_state_t *st, const char *id) {
    for (uint16_t i = 0u; i < st->num_nodes; i++) {
        if (kstrcmp(st->nodes[i].id, id) == 0) return (int)i;
    }
    return -1;
}

status_t map_route_shortest(const map_state_t *st, const char *from_id, const char *to_id, map_route_t *out) {
    if (!st || !st->loaded || !from_id || !to_id || !out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));
    int src = find_node(st, from_id);
    int dst = find_node(st, to_id);
    if (src < 0 || dst < 0) return STATUS_ERR_INVALID;

    uint32_t dist[MAPK_MAX_NODES];
    int16_t  prev[MAPK_MAX_NODES];
    bool     vis[MAPK_MAX_NODES];
    for (uint16_t i = 0u; i < st->num_nodes; i++) {
        dist[i] = 0xFFFFFFFFu;
        prev[i] = -1;
        vis[i] = false;
    }
    dist[src] = 0u;

    for (uint16_t iter = 0u; iter < st->num_nodes; iter++) {
        int u = -1;
        uint32_t best = 0xFFFFFFFFu;
        for (uint16_t i = 0u; i < st->num_nodes; i++) {
            if (!vis[i] && dist[i] < best) {
                best = dist[i];
                u = (int)i;
            }
        }
        if (u < 0 || u == dst) break;
        vis[u] = true;

        for (uint16_t e = 0u; e < st->num_edges; e++) {
            uint16_t a = st->edges[e].a;
            uint16_t b = st->edges[e].b;
            int v = -1;
            if ((int)a == u) v = (int)b;
            else if ((int)b == u) v = (int)a;
            if (v < 0 || vis[v]) continue;
            if ((uint32_t)st->edges[e].weight >= (0xFFFFFFFFu - dist[u])) continue;
            uint32_t nd = dist[u] + (uint32_t)st->edges[e].weight;
            if (nd < dist[v]) {
                dist[v] = nd;
                prev[v] = (int16_t)u;
            }
        }
    }

    if (dist[dst] == 0xFFFFFFFFu) return STATUS_ERR_INVALID;

    /* Reconstruct reverse path into temporary array */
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
    return STATUS_OK;
}

static int32_t proj_x(int32_t wx, int32_t cam_x, uint32_t zoom_q8, uint32_t fb_w) {
    return (int32_t)fb_w / 2 + (((wx - cam_x) * (int32_t)zoom_q8) >> 8);
}

static int32_t proj_y(int32_t wy, int32_t cam_y, uint32_t zoom_q8, uint32_t fb_h) {
    return (int32_t)fb_h / 2 + (((wy - cam_y) * (int32_t)zoom_q8) >> 8);
}

static uint32_t feature_color(uint8_t kind) {
    switch (kind) {
    case MAPK_KIND_BUILDING: return 0xFFC6CCD4u;
    case MAPK_KIND_LAWN:     return 0xFF6CB234u;
    case MAPK_KIND_SPORTS:   return 0xFFECC480u;
    case MAPK_KIND_PARKING:  return 0xFFE4D094u;
    case MAPK_KIND_WATER:    return 0xFF3EA8E2u;
    case MAPK_KIND_GATE:     return 0xFFE65C42u;
    default:                 return 0xFFAAAAAAu;
    }
}

void map_render(const map_state_t *st, fb_surface_t *fb,
                int32_t cam_x, int32_t cam_y, uint32_t zoom_q8,
                const map_route_t *route, int32_t user_x, int32_t user_y) {
    if (!st || !st->loaded || !fb || !fb->active) return;
    gfx_clear(fb, 0xFF161C24u);

    /* Layer 1: Roads */
    for (uint16_t i = 0u; i < st->num_roads; i++) {
        const map_road_t *r = &st->roads[i];
        for (uint16_t p = 1u; p < r->npts; p++) {
            int32_t x0 = proj_x(r->x[p - 1u], cam_x, zoom_q8, fb->width);
            int32_t y0 = proj_y(r->y[p - 1u], cam_y, zoom_q8, fb->height);
            int32_t x1 = proj_x(r->x[p], cam_x, zoom_q8, fb->width);
            int32_t y1 = proj_y(r->y[p], cam_y, zoom_q8, fb->height);
            gfx_draw_line(fb, x0, y0, x1, y1, 0xFF6E7680u);
        }
    }

    /* Layer 2: Areas & buildings (sports/parking/lawn first, then buildings/water/gates) */
    for (uint32_t pass = 0u; pass < 2u; pass++) {
        for (uint16_t i = 0u; i < st->num_features; i++) {
            const map_feature_t *f = &st->features[i];
            bool is_top = (f->kind == MAPK_KIND_BUILDING || f->kind == MAPK_KIND_WATER || f->kind == MAPK_KIND_GATE);
            if ((pass == 0u && is_top) || (pass == 1u && !is_top)) continue;
            int32_t sx = proj_x(f->x, cam_x, zoom_q8, fb->width);
            int32_t sy = proj_y(f->y, cam_y, zoom_q8, fb->height);
            int32_t sw = ((int32_t)f->w * (int32_t)zoom_q8) >> 8;
            int32_t sh = ((int32_t)f->h * (int32_t)zoom_q8) >> 8;
            if (sw < 1) sw = 1;
            if (sh < 1) sh = 1;
            gfx_fill_rect(fb, sx, sy, sw, sh, feature_color(f->kind));
        }
    }

    /* Layer 3: Active shortest-path route */
    if (route && route->count >= 2u) {
        for (uint16_t i = 1u; i < route->count; i++) {
            const map_node_t *a = &st->nodes[route->node_indices[i - 1u]];
            const map_node_t *b = &st->nodes[route->node_indices[i]];
            gfx_draw_line(fb,
                          proj_x(a->x, cam_x, zoom_q8, fb->width),
                          proj_y(a->y, cam_y, zoom_q8, fb->height),
                          proj_x(b->x, cam_x, zoom_q8, fb->width),
                          proj_y(b->y, cam_y, zoom_q8, fb->height),
                          0xFF00E5FFu);
        }
    }

    /* Layer 4: Current GNSS/local position marker */
    if (user_x >= 0 && user_y >= 0) {
        int32_t ux = proj_x(user_x, cam_x, zoom_q8, fb->width);
        int32_t uy = proj_y(user_y, cam_y, zoom_q8, fb->height);
        gfx_fill_rect(fb, ux - 2, uy - 2, 5, 5, 0xFFFFD600u);
    }
}

void map_list_pois(const map_state_t *st) {
    if (!st || !st->loaded) {
        kputs("[map] no map loaded\n");
        return;
    }
    kprintf("ID                       LABEL                        XY          VERIFIED\n");
    for (uint16_t i = 0u; i < st->num_features; i++) {
        const map_feature_t *f = &st->features[i];
        kprintf("%-24s %-28s (%3u,%3u)  %s\n",
                f->id, f->label, f->x, f->y, f->label_verified ? "YES" : "UNVERIFIED");
    }
}

const char *map_dir_name(map_dir_t dir) {
    static const char *const names[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    return ((uint32_t)dir < 8u) ? names[(uint32_t)dir] : "?";
}

const char *map_turn_name(map_turn_t turn) {
    static const char *const names[10] = {
        "START", "STRAIGHT", "SLIGHT RIGHT", "RIGHT", "SHARP RIGHT",
        "U-TURN", "SHARP LEFT", "LEFT", "SLIGHT LEFT", "ARRIVE"
    };
    return ((uint32_t)turn < 10u) ? names[(uint32_t)turn] : "?";
}

/* Integer-only 8-point compass bearing (North = -Y, East = +X). Zero FPU usage. */
map_dir_t map_bearing_dir(int32_t dx, int32_t dy) {
    int64_t ax = (dx < 0) ? -(int64_t)dx : (int64_t)dx;
    int64_t ay = (dy < 0) ? -(int64_t)dy : (int64_t)dy;
    if (ax == 0 && ay == 0) return MAP_DIR_N;
    /* tan(22.5 deg) ~= 414 / 1000 */
    if (ay * 1000 <= ax * 414) {
        return (dx > 0) ? MAP_DIR_E : MAP_DIR_W;
    }
    if (ax * 1000 <= ay * 414) {
        return (dy < 0) ? MAP_DIR_N : MAP_DIR_S;
    }
    if (dx > 0 && dy < 0) return MAP_DIR_NE;
    if (dx > 0 && dy > 0) return MAP_DIR_SE;
    if (dx < 0 && dy > 0) return MAP_DIR_SW;
    return MAP_DIR_NW;
}

/* Integer-only turn classifier using dot & 2D cross product (screen North = -Y: cross > 0 is RIGHT). */
map_turn_t map_classify_turn(int32_t dx1, int32_t dy1, int32_t dx2, int32_t dy2) {
    int64_t dot = (int64_t)dx1 * (int64_t)dx2 + (int64_t)dy1 * (int64_t)dy2;
    int64_t cross = (int64_t)dx1 * (int64_t)dy2 - (int64_t)dy1 * (int64_t)dx2;
    int64_t l1 = (int64_t)dx1 * (int64_t)dx1 + (int64_t)dy1 * (int64_t)dy1;
    int64_t l2 = (int64_t)dx2 * (int64_t)dx2 + (int64_t)dy2 * (int64_t)dy2;
    int64_t prod = l1 * l2;
    if (prod == 0) return MAP_TURN_STRAIGHT;

    int64_t dot_sq = dot * dot;
    /* cos(22.5 deg)^2 ~= 8536/10000, cos(67.5 deg)^2 ~= 1464/10000 */
    if (dot >= 0 && dot_sq * 10000 >= 8536 * prod) return MAP_TURN_STRAIGHT;
    if (dot <  0 && dot_sq * 10000 >= 8536 * prod) return MAP_TURN_UTURN;
    if (dot_sq * 10000 <= 1464 * prod) {
        return (cross >= 0) ? MAP_TURN_RIGHT : MAP_TURN_LEFT;
    }
    if (dot >= 0) {
        return (cross >= 0) ? MAP_TURN_SLIGHT_RIGHT : MAP_TURN_SLIGHT_LEFT;
    }
    return (cross >= 0) ? MAP_TURN_SHARP_RIGHT : MAP_TURN_SHARP_LEFT;
}

static uint16_t edge_weight_between(const map_state_t *st, uint16_t a, uint16_t b) {
    for (uint16_t e = 0u; e < st->num_edges; e++) {
        if ((st->edges[e].a == a && st->edges[e].b == b) ||
            (st->edges[e].a == b && st->edges[e].b == a)) {
            return st->edges[e].weight;
        }
    }
    return 0u;
}

uint16_t map_compute_directions(const map_state_t *st, const map_route_t *route,
                                map_step_t *steps_out, uint16_t max_steps) {
    if (!st || !st->loaded || !route || !steps_out || max_steps == 0u || route->count == 0u) {
        return 0u;
    }
    if (route->count == 1u) {
        steps_out[0].from_node = route->node_indices[0];
        steps_out[0].to_node = route->node_indices[0];
        steps_out[0].dist_px = 0u;
        steps_out[0].heading = MAP_DIR_N;
        steps_out[0].turn = MAP_TURN_ARRIVE;
        return 1u;
    }
    uint16_t written = 0u;
    int32_t prev_dx = 0, prev_dy = 0;
    for (uint16_t i = 1u; i < route->count && written < max_steps; i++) {
        uint16_t a = route->node_indices[i - 1u];
        uint16_t b = route->node_indices[i];
        int32_t dx = (int32_t)st->nodes[b].x - (int32_t)st->nodes[a].x;
        int32_t dy = (int32_t)st->nodes[b].y - (int32_t)st->nodes[a].y;
        steps_out[written].from_node = a;
        steps_out[written].to_node = b;
        steps_out[written].dist_px = edge_weight_between(st, a, b);
        steps_out[written].heading = map_bearing_dir(dx, dy);
        steps_out[written].turn = (i == 1u) ? MAP_TURN_START : map_classify_turn(prev_dx, prev_dy, dx, dy);
        prev_dx = dx;
        prev_dy = dy;
        written++;
    }
    if (written < max_steps) {
        steps_out[written].from_node = route->node_indices[route->count - 1u];
        steps_out[written].to_node = route->node_indices[route->count - 1u];
        steps_out[written].dist_px = 0u;
        steps_out[written].heading = steps_out[written - 1u].heading;
        steps_out[written].turn = MAP_TURN_ARRIVE;
        written++;
    }
    return written;
}

status_t map_self_test(void) {
    static map_state_t tmp;
    status_t st = map_load_embedded(&tmp);
    if (st != STATUS_OK) return st;
    map_route_t route;
    st = map_route_shortest(&tmp, "MAIN_GATE", "VYAS", &route);
    if (st != STATUS_OK || route.count < 3u) return STATUS_ERR_INVALID;
    map_step_t steps[MAPK_MAX_NODES];
    uint16_t nsteps = map_compute_directions(&tmp, &route, steps, MAPK_MAX_NODES);
    if (nsteps < 3u || steps[0].turn != MAP_TURN_START || steps[nsteps - 1u].turn != MAP_TURN_ARRIVE) {
        return STATUS_ERR_INVALID;
    }
    if (map_bearing_dir(0, -10) != MAP_DIR_N || map_bearing_dir(10, 0) != MAP_DIR_E ||
        map_classify_turn(0, -10, 10, 0) != MAP_TURN_RIGHT ||
        map_classify_turn(0, -10, -10, 0) != MAP_TURN_LEFT) {
        return STATUS_ERR_INVALID;
    }
    /* Tampered byte must fail CRC32C */
    static uint8_t bad[CAMPUS_MAPPACK_SIZE];
    kmemcpy(bad, CAMPUS_MAPPACK_DATA, CAMPUS_MAPPACK_SIZE);
    bad[40] ^= 0x01u;
    if (map_load_pack(&tmp, bad, sizeof(bad)) != STATUS_ERR_CRC) return STATUS_ERR_CRC;
    return STATUS_OK;
}
