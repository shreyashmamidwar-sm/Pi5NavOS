#pragma once
#include "types.h"
#include "map_engine.h"

/*
 * Real-time fixed-point integer robot navigation stack (zero float/double,
 * zero dynamic allocation, -mgeneral-regs-only AArch64 EL1 compliant).
 *
 * Units (all signed/unsigned integer):
 *   - Position / distance : mm (millimeters) on local robot frame;
 *                           map coordinates scale cleanly via NAV_MAP_UNIT_MM.
 *   - Angle / heading     : mrad (milliradians), [-3142, +3142], PI = 3142.
 *   - Linear velocity     : mm/s
 *   - Angular velocity    : mrad/s
 *   - Time                : ms (milliseconds)
 */
#define NAV_PI_MRAD              3142
#define NAV_TWO_PI_MRAD          6283
#define NAV_HALF_PI_MRAD         1571
#define NAV_CTRL_DT_MS           10u      /* 100 Hz control loop */
#define NAV_MAX_OBSTACLES        16u
#define NAV_MAX_BLOCKED_EDGES    32u

/* Safety & robot geometry defaults (tune to exact chassis in Phase 1) */
#define NAV_ROBOT_RADIUS_MM      300
#define NAV_PREF_CLEARANCE_MM    200
#define NAV_MIN_CLEARANCE_MM     80
#define NAV_MAX_LIN_VEL_MMS      1000     /* 1.0 m/s */
#define NAV_NARROW_LIN_VEL_MMS   250      /* 0.25 m/s crawl in tight corridors */
#define NAV_MAX_LIN_ACCEL_MMS2   800      /* 0.8 m/s^2 */
#define NAV_MAX_LIN_DECEL_MMS2   1500     /* 1.5 m/s^2 emergency braking */
#define NAV_MAX_ANG_VEL_MRADS    1500     /* ~86 deg/s */
#define NAV_MAX_ANG_ACCEL_MRADS2 2000     /* smooth accel */
#define NAV_MAX_ANG_DECEL_MRADS2 2000     /* smooth decel */
#define NAV_TURN_TOL_MRAD        17       /* ~1.0 deg settle tolerance */

/* Watchdog timeout thresholds (ms) — triggers immediate cmd_vel = 0 */
#define NAV_WD_IMU_MS            50u
#define NAV_WD_ENC_MS            50u
#define NAV_WD_LIDAR_MS          150u
#define NAV_WD_DEPTH_MS          150u
#define NAV_SENSOR_RECOVER_N     3u

/* Kidnapped-robot & wheel-slip detection thresholds */
#define NAV_KIDNAP_DIST_MM       1000     /* >1.0 m jump vs prediction -> kidnapped */
#define NAV_KIDNAP_ANG_MRAD      700      /* >40 deg jump vs prediction -> kidnapped */
#define NAV_MIN_SCAN_QUALITY     60u      /* 0..100 */
#define NAV_RELOC_VERIFY_N       3u       /* consecutive verified matches before resume */
#define NAV_SLIP_ANG_THRESH_MRAD 30       /* encoder-vs-IMU yaw diff per step */
#define NAV_SLIP_DIST_THRESH_MM  40       /* encoder-vs-LiDAR step diff */

typedef enum {
    NAV_STATE_IDLE = 0,
    NAV_STATE_TRACKING,
    NAV_STATE_TURNING_IN_PLACE,
    NAV_STATE_NARROW_CORRIDOR,
    NAV_STATE_ESTOP_OBSTACLE,
    NAV_STATE_RELOCALIZING,
    NAV_STATE_GOAL_UNREACHABLE,
    NAV_STATE_ESTOP_SENSOR
} nav_state_t;

typedef enum {
    NAV_SENS_IMU   = 0,
    NAV_SENS_ENC   = 1,
    NAV_SENS_LIDAR = 2,
    NAV_SENS_DEPTH = 3,
    NAV_SENS_COUNT = 4
} nav_sensor_id_t;

typedef struct {
    int32_t lin_vel_mms;  /* cmd_vel linear (mm/s) */
    int32_t ang_vel_mrads;/* cmd_vel angular (mrad/s) */
    bool    estop;
} nav_cmd_vel_t;

typedef struct {
    int32_t  x_mm;
    int32_t  y_mm;
    int32_t  theta_mrad;
    uint32_t confidence;    /* 0..100 */
    bool     slip_detected;
    bool     kidnapped;
    uint8_t  reloc_streak;
} nav_pose_t;

typedef struct {
    int32_t  enc_delta_s_mm;     /* wheel encoder linear displacement this tick */
    int32_t  enc_delta_th_mrad;  /* wheel encoder yaw delta this tick */
    int32_t  imu_delta_th_mrad;  /* IMU gyro yaw delta this tick */
    int32_t  imu_pitch_mrad;     /* IMU pitch angle (for ramp projection) */
    int32_t  lidar_obs_x_mm;     /* LiDAR scan-match pose X */
    int32_t  lidar_obs_y_mm;     /* LiDAR scan-match pose Y */
    int32_t  lidar_obs_th_mrad;  /* LiDAR scan-match heading */
    int32_t  lidar_delta_s_mm;   /* LiDAR frame-to-frame linear displacement */
    uint32_t scan_match_quality; /* 0..100 */
    bool     has_lidar_pose;
    bool     has_imu;
    bool     has_enc;
} nav_fusion_input_t;

typedef struct {
    int32_t fwd_mm;   /* forward distance in robot frame (+ahead) */
    int32_t lat_mm;   /* lateral offset in robot frame (+left, -right) */
    int32_t radius_mm;
} nav_obstacle_t;

typedef struct {
    int32_t  left_clearance_mm;  /* distance from robot center to left wall */
    int32_t  right_clearance_mm; /* distance from robot center to right wall */
    int32_t  front_wall_mm;      /* distance to front dead-end wall */
    bool     valid;
} nav_corridor_t;

typedef struct {
    uint64_t last_seen_ms[NAV_SENS_COUNT];
    uint8_t  healthy_streak[NAV_SENS_COUNT];
    bool     fault_latched[NAV_SENS_COUNT];
    bool     any_fault;
    uint32_t dropout_events;
} nav_watchdog_t;

typedef struct {
    int32_t  target_theta_mrad;
    int32_t  cur_lin_vel_mms;
    int32_t  cur_ang_vel_mrads;
    bool     turn_active;
    bool     turn_complete;
    int32_t  peak_overshoot_mrad;
} nav_motion_t;

typedef struct {
    bool     blocked_edges[MAPK_MAX_EDGES];
    uint32_t replan_count;
    bool     goal_unreachable;
    const char *status_msg;
} nav_planner_t;

typedef struct {
    nav_state_t    state;
    nav_pose_t     pose;
    nav_watchdog_t wd;
    nav_motion_t   motion;
    nav_planner_t  planner;
    nav_cmd_vel_t  last_cmd;
    uint64_t       now_ms;
    bool           paused;
    bool           has_goal;
    int32_t        goal_dist_mm;
    int32_t        goal_heading_mrad;
} robot_nav_t;

/* Fixed-point math helpers (kernel/nav_control.c) */
int32_t  nav_wrap_mrad(int32_t a);
int32_t  nav_abs_i32(int32_t v);
uint32_t nav_isqrt_u64(uint64_t x);
int32_t  nav_cos_q10(int32_t mrad); /* Q10 fixed-point (~1024 = 1.0) */
int32_t  nav_sin_q10(int32_t mrad);
int64_t  nav_safe_braking_dist_mm(int32_t speed_mms, int32_t latency_ms);

/* Localization & Fusion (kernel/nav_fusion.c) */
void     nav_wd_init(nav_watchdog_t *wd, uint64_t now_ms);
void     nav_wd_feed(nav_watchdog_t *wd, nav_sensor_id_t id, uint64_t now_ms, bool frame_valid);
bool     nav_wd_check(nav_watchdog_t *wd, uint64_t now_ms);
void     nav_fusion_step(nav_pose_t *pose, const nav_fusion_input_t *in, bool is_paused);
status_t nav_global_relocalize(nav_pose_t *pose, int32_t obs_x_mm, int32_t obs_y_mm,
                               int32_t obs_th_mrad, uint32_t match_quality);

/* Path Planning & Local Corridor (kernel/nav_planner.c) */
void     nav_planner_init(nav_planner_t *pl);
void     nav_planner_block_edge(nav_planner_t *pl, uint16_t edge_idx, bool blocked);
status_t nav_route_dynamic(const map_state_t *map, nav_planner_t *pl,
                           const char *from_id, const char *to_id, map_route_t *out);
bool     nav_check_dynamic_obstacle(const nav_obstacle_t *obs, size_t n_obs,
                                    int32_t cur_speed_mms, int32_t *out_speed_cap_mms,
                                    int32_t *out_min_fwd_mm);
status_t nav_eval_corridor(const nav_corridor_t *cor, bool *out_narrow_mode,
                           int32_t *out_speed_cap_mms, int32_t *out_center_wz_mrads);

/* Motion Control (kernel/nav_control.c) */
void     nav_motion_init(nav_motion_t *m);
void     nav_motion_command_turn(nav_motion_t *m, int32_t target_theta_mrad);
void     nav_motion_step_turn(nav_motion_t *m, int32_t cur_theta_mrad, uint32_t dt_ms,
                              nav_cmd_vel_t *out);
void     nav_motion_step_drive(nav_motion_t *m, int32_t target_lin_mms, int32_t target_ang_mrads,
                               uint32_t dt_ms, nav_cmd_vel_t *out);
void     nav_motion_force_stop(nav_motion_t *m, nav_cmd_vel_t *out);

/* Integrated Top-Level Safety-Priority Controller (kernel/robot_nav.c) */
void     robot_nav_init(robot_nav_t *rn, uint64_t now_ms);
void     robot_nav_step(robot_nav_t *rn,
                        uint64_t now_ms,
                        const nav_fusion_input_t *fus,
                        const nav_obstacle_t *obs, size_t n_obs,
                        const nav_corridor_t *cor,
                        int32_t desired_lin_mms, int32_t desired_ang_mrads,
                        nav_cmd_vel_t *cmd_out);
const char *robot_nav_state_name(nav_state_t st);
status_t robot_nav_self_test(void);
