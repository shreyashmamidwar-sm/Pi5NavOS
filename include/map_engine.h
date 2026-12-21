#pragma once
#include "types.h"
#include "gfx.h"

/*
 * Offline vector campus map engine (MAPK1 format, CRC32C-verified).
 * Uses ONLY the geometric layout for mapping & offline Dijkstra routing —
 * no branding or logos. Local image-pixel coordinate frame (North = -Y);
 * WGS84 GPS affine georeference remains UNVERIFIED pending site GCP survey.
 */
#define MAPK_MAX_ROADS     32u
#define MAPK_MAX_ROAD_PTS  16u
#define MAPK_MAX_FEATURES  96u
#define MAPK_MAX_NODES     64u
#define MAPK_MAX_EDGES     128u

#define MAPK_KIND_BUILDING 1u
#define MAPK_KIND_LAWN     2u
#define MAPK_KIND_SPORTS   3u
#define MAPK_KIND_PARKING  4u
#define MAPK_KIND_WATER    5u
#define MAPK_KIND_GATE     6u

#define MAPK_SHAPE_RECT    1u
#define MAPK_SHAPE_CIRCLE  2u
#define MAPK_SHAPE_POLY    3u

typedef struct {
    uint16_t width;
    uint16_t npts;
    uint16_t x[MAPK_MAX_ROAD_PTS];
    uint16_t y[MAPK_MAX_ROAD_PTS];
} map_road_t;

typedef struct {
    uint8_t  kind;
    uint8_t  shape;
    uint8_t  label_verified;
    uint16_t x, y, w, h;
    char     id[24];
    char     label[28];
} map_feature_t;

typedef struct {
    char     id[24];
    uint16_t x, y;
} map_node_t;

typedef struct {
    uint16_t a;
    uint16_t b;
    uint16_t weight;
} map_edge_t;

typedef struct {
    bool     loaded;
    uint16_t world_w;
    uint16_t world_h;
    uint16_t num_roads;
    uint16_t num_features;
    uint16_t num_nodes;
    uint16_t num_edges;
    uint32_t crc32c;
    map_road_t    roads[MAPK_MAX_ROADS];
    map_feature_t features[MAPK_MAX_FEATURES];
    map_node_t    nodes[MAPK_MAX_NODES];
    map_edge_t    edges[MAPK_MAX_EDGES];
} map_state_t;

typedef struct {
    uint16_t node_indices[MAPK_MAX_NODES];
    uint16_t count;
    uint32_t total_cost;
} map_route_t;

typedef enum {
    MAP_DIR_N = 0,
    MAP_DIR_NE,
    MAP_DIR_E,
    MAP_DIR_SE,
    MAP_DIR_S,
    MAP_DIR_SW,
    MAP_DIR_W,
    MAP_DIR_NW
} map_dir_t;

typedef enum {
    MAP_TURN_START = 0,
    MAP_TURN_STRAIGHT,
    MAP_TURN_SLIGHT_RIGHT,
    MAP_TURN_RIGHT,
    MAP_TURN_SHARP_RIGHT,
    MAP_TURN_UTURN,
    MAP_TURN_SHARP_LEFT,
    MAP_TURN_LEFT,
    MAP_TURN_SLIGHT_LEFT,
    MAP_TURN_ARRIVE
} map_turn_t;

typedef struct {
    uint16_t   from_node;
    uint16_t   to_node;
    uint16_t   dist_px;
    map_dir_t  heading;
    map_turn_t turn;
} map_step_t;

const char *map_dir_name(map_dir_t dir);
const char *map_turn_name(map_turn_t turn);
map_dir_t   map_bearing_dir(int32_t dx, int32_t dy);
map_turn_t  map_classify_turn(int32_t dx1, int32_t dy1, int32_t dx2, int32_t dy2);
uint16_t    map_compute_directions(const map_state_t *st, const map_route_t *route,
                                   map_step_t *steps_out, uint16_t max_steps);

status_t map_load_pack(map_state_t *st, const uint8_t *buf, size_t len);
status_t map_load_embedded(map_state_t *st);
status_t map_route_shortest(const map_state_t *st, const char *from_id, const char *to_id, map_route_t *out);
void     map_render(const map_state_t *st, fb_surface_t *fb,
                    int32_t cam_x, int32_t cam_y, uint32_t zoom_q8,
                    const map_route_t *route, int32_t user_x, int32_t user_y);
void     map_list_pois(const map_state_t *st);
status_t map_self_test(void);
