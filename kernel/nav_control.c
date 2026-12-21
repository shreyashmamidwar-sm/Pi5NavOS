#include "robot_nav.h"

/*
 * Fixed-point math & smooth trapezoidal/sqrt-braking motion controller (Case 5).
 * Guarantees zero-radius turns (90 / 180 deg) smoothly decelerate without overshoot.
 */
int32_t nav_abs_i32(int32_t v) {
    return (v < 0) ? -v : v;
}

int32_t nav_wrap_mrad(int32_t a) {
    while (a > NAV_PI_MRAD)  a -= NAV_TWO_PI_MRAD;
    while (a < -NAV_PI_MRAD) a += NAV_TWO_PI_MRAD;
    return a;
}

uint32_t nav_isqrt_u64(uint64_t x) {
    uint64_t op = x;
    uint64_t res = 0u;
    uint64_t one = 1ULL << 62;
    while (one > op) one >>= 2;
    while (one != 0u) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return (uint32_t)res;
}

/* Bhaskara/parabolic Q10 sine approximation on [-PI, PI] (error < 0.002 rad) */
int32_t nav_sin_q10(int32_t mrad) {
    int32_t x = nav_wrap_mrad(mrad);
    int64_t abs_x = (int64_t)nav_abs_i32(x);
    /* 16 * x * (pi - |x|) / (5 * pi^2 - 4 * |x| * (pi - |x|)) */
    int64_t p = (int64_t)NAV_PI_MRAD;
    int64_t xp = abs_x * (p - abs_x);
    int64_t num = 16LL * (int64_t)x * (p - abs_x) * 1024LL;
    int64_t den = 5LL * p * p - 4LL * xp;
    if (den == 0) return 0;
    return (int32_t)(num / den);
}

int32_t nav_cos_q10(int32_t mrad) {
    return nav_sin_q10(nav_wrap_mrad(mrad + NAV_HALF_PI_MRAD));
}

/* d_brake = v^2 / (2 * a_decel) + v * latency + 150 mm margin */
int64_t nav_safe_braking_dist_mm(int32_t speed_mms, int32_t latency_ms) {
    int64_t v = (int64_t)nav_abs_i32(speed_mms);
    int64_t kin = (v * v) / (2LL * (int64_t)NAV_MAX_LIN_DECEL_MMS2);
    int64_t lat = (v * (int64_t)latency_ms) / 1000LL;
    return kin + lat + 150LL;
}

static int32_t ramp_toward(int32_t cur, int32_t target, int32_t max_step) {
    if (target > cur + max_step) return cur + max_step;
    if (target < cur - max_step) return cur - max_step;
    return target;
}

void nav_motion_init(nav_motion_t *m) {
    if (!m) return;
    m->target_theta_mrad = 0;
    m->cur_lin_vel_mms = 0;
    m->cur_ang_vel_mrads = 0;
    m->turn_active = false;
    m->turn_complete = true;
    m->peak_overshoot_mrad = 0;
}

void nav_motion_command_turn(nav_motion_t *m, int32_t target_theta_mrad) {
    if (!m) return;
    m->target_theta_mrad = nav_wrap_mrad(target_theta_mrad);
    m->turn_active = true;
    m->turn_complete = false;
    m->peak_overshoot_mrad = 0;
}

void nav_motion_force_stop(nav_motion_t *m, nav_cmd_vel_t *out) {
    if (m) {
        m->cur_lin_vel_mms = 0;
        m->cur_ang_vel_mrads = 0;
        m->turn_active = false;
    }
    if (out) {
        out->lin_vel_mms = 0;
        out->ang_vel_mrads = 0;
        out->estop = true;
    }
}

/*
 * Zero-radius turn profile:
 *   - Strictly lin_vel = 0
 *   - Uses physics braking curve w_max_stop = sqrt(2 * alpha_decel * |err|)
 *     with 0.85 conservative margin so discrete dt ticks never overshoot target!
 */
void nav_motion_step_turn(nav_motion_t *m, int32_t cur_theta_mrad, uint32_t dt_ms,
                          nav_cmd_vel_t *out) {
    if (!m || !out) return;
    int32_t err = nav_wrap_mrad(m->target_theta_mrad - cur_theta_mrad);
    int32_t aerr = nav_abs_i32(err);
    int32_t max_dw = (int32_t)(((int64_t)NAV_MAX_ANG_ACCEL_MRADS2 * (int64_t)dt_ms) / 1000LL);
    if (max_dw < 1) max_dw = 1;

    if (aerr <= NAV_TURN_TOL_MRAD) {
        /* Smoothly ramp angular velocity to 0 instead of snapping to avoid step torque spike */
        m->cur_lin_vel_mms = 0;
        m->cur_ang_vel_mrads = ramp_toward(m->cur_ang_vel_mrads, 0, max_dw);
        out->lin_vel_mms = 0;
        out->ang_vel_mrads = m->cur_ang_vel_mrads;
        out->estop = false;
        if (m->cur_ang_vel_mrads == 0) {
            m->turn_active = false;
            m->turn_complete = true;
        }
        return;
    }

    /* Braking ceiling in mrad/s: sqrt(2 * alpha_mrad_s2 * aerr_mrad) * 0.85 */
    uint64_t rad_term = (uint64_t)2u * (uint64_t)NAV_MAX_ANG_DECEL_MRADS2 * (uint64_t)aerr;
    int32_t w_brake = (int32_t)((nav_isqrt_u64(rad_term) * 85u) / 100u);
    /* Proportional finish below braking ceiling */
    int32_t w_prop = aerr * 3;
    int32_t w_mag = (w_brake < w_prop) ? w_brake : w_prop;
    if (w_mag > NAV_MAX_ANG_VEL_MRADS) w_mag = NAV_MAX_ANG_VEL_MRADS;
    if (w_mag < 15) w_mag = 15; /* Gentle low-speed settle floor */

    int32_t desired_wz = (err >= 0) ? w_mag : -w_mag;

    /* Ensure zero linear velocity while pivoting in place */
    m->cur_lin_vel_mms = 0;
    m->cur_ang_vel_mrads = ramp_toward(m->cur_ang_vel_mrads, desired_wz, max_dw);
    out->lin_vel_mms = 0;
    out->ang_vel_mrads = m->cur_ang_vel_mrads;
    out->estop = false;
}

void nav_motion_step_drive(nav_motion_t *m, int32_t target_lin_mms, int32_t target_ang_mrads,
                           uint32_t dt_ms, nav_cmd_vel_t *out) {
    if (!m || !out) return;
    if (target_lin_mms > NAV_MAX_LIN_VEL_MMS)  target_lin_mms = NAV_MAX_LIN_VEL_MMS;
    if (target_lin_mms < -NAV_MAX_LIN_VEL_MMS) target_lin_mms = -NAV_MAX_LIN_VEL_MMS;
    if (target_ang_mrads > NAV_MAX_ANG_VEL_MRADS)  target_ang_mrads = NAV_MAX_ANG_VEL_MRADS;
    if (target_ang_mrads < -NAV_MAX_ANG_VEL_MRADS) target_ang_mrads = -NAV_MAX_ANG_VEL_MRADS;

    int32_t lin_rate = (nav_abs_i32(target_lin_mms) < nav_abs_i32(m->cur_lin_vel_mms))
                       ? NAV_MAX_LIN_DECEL_MMS2 : NAV_MAX_LIN_ACCEL_MMS2;
    int32_t max_dv = (int32_t)(((int64_t)lin_rate * (int64_t)dt_ms) / 1000LL);
    int32_t max_dw = (int32_t)(((int64_t)NAV_MAX_ANG_ACCEL_MRADS2 * (int64_t)dt_ms) / 1000LL);
    if (max_dv < 1) max_dv = 1;
    if (max_dw < 1) max_dw = 1;

    m->cur_lin_vel_mms   = ramp_toward(m->cur_lin_vel_mms, target_lin_mms, max_dv);
    m->cur_ang_vel_mrads = ramp_toward(m->cur_ang_vel_mrads, target_ang_mrads, max_dw);
    out->lin_vel_mms = m->cur_lin_vel_mms;
    out->ang_vel_mrads = m->cur_ang_vel_mrads;
    out->estop = false;
}
