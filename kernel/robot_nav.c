#include "robot_nav.h"
#include "kernel.h"

/*
 * Integrated Safety-Priority Real-Time Navigation Controller.
 * Strict arbitration order (higher priority ALWAYS overrides lower):
 *   1. Sensor Watchdog Dropout      -> immediate cmd_vel = 0
 *   2. Kidnapped Robot / Reloc Gate -> immediate cmd_vel = 0 until verified
 *   3. Dynamic Obstacle <= d_brake  -> immediate E-stop + detour trigger
 *   4. Dead-End / Narrow Unfit Hall -> cmd_vel = 0 + "Goal Unreachable"
 *   5. Zero-Radius In-Place Turn    -> lin=0, smooth non-overshooting profile
 *   6. Tracking / Corridor Center   -> slip-compensated fusion & speed cap
 */
void robot_nav_init(robot_nav_t *rn, uint64_t now_ms) {
    if (!rn) return;
    kmemset(rn, 0, sizeof(*rn));
    rn->state = NAV_STATE_IDLE;
    rn->pose.confidence = 100u;
    rn->now_ms = now_ms;
    nav_wd_init(&rn->wd, now_ms);
    nav_motion_init(&rn->motion);
    nav_planner_init(&rn->planner);
}

const char *robot_nav_state_name(nav_state_t st) {
    switch (st) {
    case NAV_STATE_IDLE:             return "IDLE";
    case NAV_STATE_TRACKING:         return "TRACKING";
    case NAV_STATE_TURNING_IN_PLACE: return "TURNING";
    case NAV_STATE_NARROW_CORRIDOR:  return "NARROW_CORRIDOR";
    case NAV_STATE_ESTOP_OBSTACLE:   return "ESTOP_OBSTACLE";
    case NAV_STATE_RELOCALIZING:     return "RELOCALIZING";
    case NAV_STATE_GOAL_UNREACHABLE: return "Goal Unreachable";
    case NAV_STATE_ESTOP_SENSOR:     return "ESTOP_SENSOR";
    default:                         return "UNKNOWN";
    }
}

void robot_nav_step(robot_nav_t *rn,
                    uint64_t now_ms,
                    const nav_fusion_input_t *fus,
                    const nav_obstacle_t *obs, size_t n_obs,
                    const nav_corridor_t *cor,
                    int32_t desired_lin_mms, int32_t desired_ang_mrads,
                    nav_cmd_vel_t *cmd_out) {
    if (!rn || !cmd_out) return;
    uint32_t dt_ms = (now_ms > rn->now_ms) ? (uint32_t)(now_ms - rn->now_ms) : NAV_CTRL_DT_MS;
    if (dt_ms > 200u) dt_ms = 200u;
    rn->now_ms = now_ms;

    /* Priority 1: Sensor dropout watchdog -> IMMEDIATE velocity zero */
    if (nav_wd_check(&rn->wd, now_ms)) {
        rn->state = NAV_STATE_ESTOP_SENSOR;
        nav_motion_force_stop(&rn->motion, cmd_out);
        rn->last_cmd = *cmd_out;
        return;
    }

    /* Run odometry + IMU + LiDAR fusion & kidnapped-robot check */
    if (fus) {
        nav_fusion_step(&rn->pose, fus, rn->paused);
    }

    /* Priority 2: Kidnapped robot -> halt until global relocalization verifies pose */
    if (rn->pose.kidnapped) {
        rn->state = NAV_STATE_RELOCALIZING;
        nav_motion_force_stop(&rn->motion, cmd_out);
        rn->last_cmd = *cmd_out;
        return;
    }

    /* Priority 3: Dynamic obstacle intrusion inside safe braking distance */
    int32_t obs_cap = NAV_MAX_LIN_VEL_MMS;
    int32_t min_fwd = 0;
    if (nav_check_dynamic_obstacle(obs, n_obs, rn->motion.cur_lin_vel_mms, &obs_cap, &min_fwd)) {
        rn->state = NAV_STATE_ESTOP_OBSTACLE;
        nav_motion_force_stop(&rn->motion, cmd_out);
        rn->last_cmd = *cmd_out;
        return;
    }

    /* Priority 4: Narrow corridor / dead end */
    bool narrow_mode = false;
    int32_t cor_cap = NAV_MAX_LIN_VEL_MMS;
    int32_t center_wz = 0;
    if (nav_eval_corridor(cor, &narrow_mode, &cor_cap, &center_wz) != STATUS_OK) {
        rn->state = NAV_STATE_GOAL_UNREACHABLE;
        rn->planner.goal_unreachable = true;
        rn->planner.status_msg = "Goal Unreachable";
        nav_motion_force_stop(&rn->motion, cmd_out);
        rn->last_cmd = *cmd_out;
        return;
    }

    /* Priority 5: Zero-radius / sharp turn in place */
    if (rn->motion.turn_active) {
        rn->state = NAV_STATE_TURNING_IN_PLACE;
        nav_motion_step_turn(&rn->motion, rn->pose.theta_mrad, dt_ms, cmd_out);
        rn->last_cmd = *cmd_out;
        return;
    }

    /* Priority 6: Normal tracking or precision narrow-corridor centering */
    int32_t target_lin = desired_lin_mms;
    if (target_lin > obs_cap) target_lin = obs_cap;
    if (target_lin > cor_cap) target_lin = cor_cap;
    int32_t target_ang = narrow_mode ? center_wz : desired_ang_mrads;

    rn->state = narrow_mode ? NAV_STATE_NARROW_CORRIDOR :
                (target_lin == 0 && target_ang == 0 ? NAV_STATE_IDLE : NAV_STATE_TRACKING);
    nav_motion_step_drive(&rn->motion, target_lin, target_ang, dt_ms, cmd_out);
    rn->last_cmd = *cmd_out;
}

status_t robot_nav_self_test(void) {
    robot_nav_t rn;
    robot_nav_init(&rn, 0u);
    nav_cmd_vel_t cmd;

    /* 1. Kidnapped robot must force cmd_vel = 0 */
    nav_fusion_input_t kid;
    kmemset(&kid, 0, sizeof(kid));
    kid.has_lidar_pose = true;
    kid.scan_match_quality = 90u;
    kid.lidar_obs_x_mm = 5000;
    robot_nav_step(&rn, 10u, &kid, NULL, 0u, NULL, 500, 0, &cmd);
    if (rn.state != NAV_STATE_RELOCALIZING || cmd.lin_vel_mms != 0 || cmd.ang_vel_mrads != 0) {
        return STATUS_ERR_INVALID;
    }

    /* 2. Sensor dropout must trigger immediate ESTOP cmd_vel = 0 */
    robot_nav_init(&rn, 0u);
    robot_nav_step(&rn, 200u, NULL, NULL, 0u, NULL, 800, 0, &cmd);
    if (rn.state != NAV_STATE_ESTOP_SENSOR || cmd.lin_vel_mms != 0 || !cmd.estop) {
        return STATUS_ERR_INVALID;
    }
    return STATUS_OK;
}
