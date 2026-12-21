#include "robot_nav.h"
#include "kernel.h"

/*
 * Localization, Odometry Fusion & Sensor Watchdog (Cases 1, 2 & 6).
 * Zero floating-point; all kinematics & innovation gating use integer fixed-point.
 */
static uint32_t sensor_timeout_ms(nav_sensor_id_t id) {
    switch (id) {
    case NAV_SENS_IMU:   return NAV_WD_IMU_MS;
    case NAV_SENS_ENC:   return NAV_WD_ENC_MS;
    case NAV_SENS_LIDAR: return NAV_WD_LIDAR_MS;
    case NAV_SENS_DEPTH: return NAV_WD_DEPTH_MS;
    default:             return 50u;
    }
}

void nav_wd_init(nav_watchdog_t *wd, uint64_t now_ms) {
    if (!wd) return;
    kmemset(wd, 0, sizeof(*wd));
    for (int i = 0; i < NAV_SENS_COUNT; i++) {
        wd->last_seen_ms[i] = now_ms;
        wd->healthy_streak[i] = NAV_SENSOR_RECOVER_N;
    }
}

void nav_wd_feed(nav_watchdog_t *wd, nav_sensor_id_t id, uint64_t now_ms, bool frame_valid) {
    if (!wd || (int)id < 0 || id >= NAV_SENS_COUNT) return;
    if (!frame_valid) {
        wd->healthy_streak[id] = 0u;
        if (!wd->fault_latched[id]) {
            wd->fault_latched[id] = true;
            wd->dropout_events++;
        }
        return;
    }
    wd->last_seen_ms[id] = now_ms;
    if (wd->healthy_streak[id] < 255u) wd->healthy_streak[id]++;
    if (wd->healthy_streak[id] >= NAV_SENSOR_RECOVER_N) {
        wd->fault_latched[id] = false;
    }
}

bool nav_wd_check(nav_watchdog_t *wd, uint64_t now_ms) {
    if (!wd) return true;
    bool fault = false;
    for (int i = 0; i < NAV_SENS_COUNT; i++) {
        uint64_t age = (now_ms >= wd->last_seen_ms[i]) ? (now_ms - wd->last_seen_ms[i]) : 0u;
        if (age > (uint64_t)sensor_timeout_ms((nav_sensor_id_t)i)) {
            wd->healthy_streak[i] = 0u;
            if (!wd->fault_latched[i]) {
                wd->fault_latched[i] = true;
                wd->dropout_events++;
            }
        }
        if (wd->fault_latched[i]) fault = true;
    }
    wd->any_fault = fault;
    return fault;
}

static uint32_t dist_mm(int32_t dx, int32_t dy) {
    int64_t d2 = (int64_t)dx * (int64_t)dx + (int64_t)dy * (int64_t)dy;
    return nav_isqrt_u64((uint64_t)d2);
}

/*
 * Fuses IMU gyro + wheel encoders + LiDAR scan-match pose:
 *   - Detects wheel slip / surface change (tile, carpet, ramp) and shifts
 *     yaw/displacement trust toward IMU + LiDAR so heading does not drift.
 *   - Projects displacement across ramp pitch using Q10 cosine.
 *   - Detects Kidnapped Robot jumps (while moving OR paused!) and locks
 *     pose.kidnapped = true until nav_global_relocalize() verifies position.
 */
void nav_fusion_step(nav_pose_t *pose, const nav_fusion_input_t *in, bool is_paused) {
    if (!pose || !in) return;

    int32_t dth_enc = in->has_enc ? in->enc_delta_th_mrad : 0;
    int32_t dth_imu = in->has_imu ? in->imu_delta_th_mrad : dth_enc;
    int32_t ds_enc  = in->has_enc ? in->enc_delta_s_mm : 0;

    /* 1. Detect wheel slip: encoder yaw vs IMU yaw, or encoder vs LiDAR linear step */
    bool ang_slip = in->has_enc && in->has_imu &&
                    (nav_abs_i32(nav_wrap_mrad(dth_enc - dth_imu)) > NAV_SLIP_ANG_THRESH_MRAD);
    bool lin_slip = in->has_enc && in->has_lidar_pose &&
                    (nav_abs_i32(ds_enc - in->lidar_delta_s_mm) > NAV_SLIP_DIST_THRESH_MM);
    pose->slip_detected = ang_slip || lin_slip;

    /* 2. Adaptive complementary fusion weights (sum = 100%) */
    int32_t w_imu = ang_slip ? 95 : 70;
    int32_t dth_fused = in->has_imu
                        ? ((dth_imu * w_imu + dth_enc * (100 - w_imu)) / 100)
                        : dth_enc;

    int32_t ds_raw = ds_enc;
    if (lin_slip && in->has_lidar_pose) {
        /* Reject spinning-wheel encoder overrun; trust LiDAR displacement (90%) */
        ds_raw = (in->lidar_delta_s_mm * 90 + ds_enc * 10) / 100;
    }
    /* Ramp pitch projection (horizontal ground distance = ds * cos(pitch)) */
    int32_t cos_pitch = nav_cos_q10(in->imu_pitch_mrad);
    if (cos_pitch < 0) cos_pitch = 0;
    int32_t ds_horiz = (int32_t)(((int64_t)ds_raw * (int64_t)cos_pitch) >> 10);

    /* If paused, robot should NOT predict motion (any jump from LiDAR is kidnap!) */
    int32_t pred_th = pose->theta_mrad;
    int32_t pred_x  = pose->x_mm;
    int32_t pred_y  = pose->y_mm;
    if (!is_paused && !pose->kidnapped) {
        int32_t mid_th = nav_wrap_mrad(pose->theta_mrad + dth_fused / 2);
        pred_x  += (int32_t)(((int64_t)ds_horiz * (int64_t)nav_cos_q10(mid_th)) >> 10);
        pred_y  += (int32_t)(((int64_t)ds_horiz * (int64_t)nav_sin_q10(mid_th)) >> 10);
        pred_th  = nav_wrap_mrad(pose->theta_mrad + dth_fused);
    }

    /* 3. Kidnapped-robot innovation check against verified LiDAR map match */
    if (in->has_lidar_pose && in->scan_match_quality >= NAV_MIN_SCAN_QUALITY) {
        uint32_t pos_err = dist_mm(in->lidar_obs_x_mm - pred_x, in->lidar_obs_y_mm - pred_y);
        int32_t  ang_err = nav_abs_i32(nav_wrap_mrad(in->lidar_obs_th_mrad - pred_th));

        if (!pose->kidnapped && (pos_err > (uint32_t)NAV_KIDNAP_DIST_MM || ang_err > NAV_KIDNAP_ANG_MRAD)) {
            /* Sudden inexplicable jump -> KIDNAPPED! Halt until global relocalization succeeds */
            pose->kidnapped = true;
            pose->confidence = 0u;
            pose->reloc_streak = 0u;
            return;
        }
        if (pose->kidnapped) {
            /* Stay halted; caller must drive nav_global_relocalize() */
            return;
        }

        /* Normal update: stronger LiDAR correction when wheel slip detected */
        int32_t alpha_pos = lin_slip ? 80 : 35;
        int32_t alpha_ang = ang_slip ? 60 : 25;
        pose->x_mm = pred_x + ((in->lidar_obs_x_mm - pred_x) * alpha_pos) / 100;
        pose->y_mm = pred_y + ((in->lidar_obs_y_mm - pred_y) * alpha_pos) / 100;
        pose->theta_mrad = nav_wrap_mrad(pred_th + (nav_wrap_mrad(in->lidar_obs_th_mrad - pred_th) * alpha_ang) / 100);
        pose->confidence = in->scan_match_quality;
    } else if (!pose->kidnapped) {
        pose->x_mm = pred_x;
        pose->y_mm = pred_y;
        pose->theta_mrad = pred_th;
        if (pose->confidence > 2u) pose->confidence -= 2u;
    }
}

/* Global relocalization verifier: requires NAV_RELOC_VERIFY_N consecutive consistent high-quality fixes */
status_t nav_global_relocalize(nav_pose_t *pose, int32_t obs_x_mm, int32_t obs_y_mm,
                               int32_t obs_th_mrad, uint32_t match_quality) {
    if (!pose) return STATUS_ERR_INVALID;
    if (match_quality < NAV_MIN_SCAN_QUALITY) {
        pose->reloc_streak = 0u;
        pose->confidence = 0u;
        return STATUS_ERR_AUTH;
    }
    if (pose->reloc_streak == 0u) {
        pose->x_mm = obs_x_mm;
        pose->y_mm = obs_y_mm;
        pose->theta_mrad = nav_wrap_mrad(obs_th_mrad);
        pose->reloc_streak = 1u;
        return STATUS_ERR_IO; /* Still verifying */
    }
    uint32_t p_err = dist_mm(obs_x_mm - pose->x_mm, obs_y_mm - pose->y_mm);
    int32_t  a_err = nav_abs_i32(nav_wrap_mrad(obs_th_mrad - pose->theta_mrad));
    if (p_err > 250u || a_err > 150) {
        /* Hypothesis jumped again — restart verification */
        pose->x_mm = obs_x_mm;
        pose->y_mm = obs_y_mm;
        pose->theta_mrad = nav_wrap_mrad(obs_th_mrad);
        pose->reloc_streak = 1u;
        return STATUS_ERR_IO;
    }
    pose->x_mm = (pose->x_mm + obs_x_mm) / 2;
    pose->y_mm = (pose->y_mm + obs_y_mm) / 2;
    pose->theta_mrad = nav_wrap_mrad(pose->theta_mrad + nav_wrap_mrad(obs_th_mrad - pose->theta_mrad) / 2);
    pose->reloc_streak++;
    if (pose->reloc_streak >= NAV_RELOC_VERIFY_N) {
        pose->kidnapped = false;
        pose->confidence = match_quality;
        return STATUS_OK;
    }
    return STATUS_ERR_IO;
}
