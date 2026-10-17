/* Host unit test for the posture context (IMU product semantics, 2026-10-16).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_motion.c main/nest_motion.c -o /tmp/ht_motion
 *
 * The product flow this guards:
 *
 *     静置与陪伴 → 拿起 / 轻倾 → 温和回应 → 进 RHYTHM → 放回 → 回到安静
 *
 * Five things a naive "is it moving?" filter gets wrong, each asserted here:
 *
 *   1. PURE TILT IS INVISIBLE TO MAGNITUDE. Rotating the terminal does not
 *      change |accel| - it stays 1g. A filter that only watches magnitude
 *      misses the whole "轻倾" half of the flow. (test 3)
 *   2. EDGES MUST BE CONSUMED. Onset/settle are one-shot; reading them twice
 *      must not give two events, or one pick-up triggers two responses. (test 2)
 *   3. HYSTERESIS: a signal below the ON threshold must not accumulate into a
 *      state change just because it repeats. (test 4)
 *   4. MINIMUM DWELL: dropping back below the OFF threshold for an instant must
 *      not bounce the posture. (test 6)
 *   5. BASELINE MUST NOT FOLLOW WHILE ASTIR. Otherwise holding the terminal at
 *      a tilt would slowly be absorbed and read as "静置". (test 7)
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_motion.h"

static int s_failures;
static int s_checks;

#define CHECK(condition, ...)                 \
    do {                                      \
        ++s_checks;                           \
        if (!(condition)) {                   \
            ++s_failures;                     \
            printf("  FAIL: ");               \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

/* 1g = 4096 LSB（与 nest_motion_get_default_config 的占位一致）。 */
#define ONE_G 4096

static nest_motion_sample_t rest_sample(void)
{
    nest_motion_sample_t s = { 0 };
    s.acc_z = ONE_G; /* 平放：重力全在 z 上 */
    return s;
}

static void feed_rest(uint32_t *t, uint32_t step_ms, int count)
{
    for (int i = 0; i < count; i++) {
        *t += step_ms;
        nest_motion_sample_t s = rest_sample();
        nest_motion_feed(&s, *t);
    }
}

int main(void)
{
    nest_motion_config_t cfg;
    nest_motion_get_default_config(&cfg);
    CHECK(cfg.accel_one_g_lsb == ONE_G, "default config should use the 8G-scale placeholder");

    /* --- 1. 静置：一直是 REST，不产生任何边沿 ----------------------------- */
    nest_motion_init(&cfg);
    uint32_t t = 0;
    feed_rest(&t, 100, 30);
    CHECK(nest_motion_posture() == NEST_MOTION_REST, "rest must stay REST");
    CHECK(!nest_motion_take_onset(), "rest must not raise an onset edge");
    CHECK(!nest_motion_take_settle(), "rest must not raise a settle edge");
    CHECK(nest_motion_intensity() == 0, "rest intensity must be 0, got %d",
          nest_motion_intensity());

    /* --- 2. 拿起：进 ASTIR + onset 边沿，且边沿只给一次 -------------------- */
    t += 100;
    nest_motion_sample_t lift = rest_sample();
    lift.acc_z = ONE_G + 1200; /* 明显的线性加速度 */
    nest_motion_feed(&lift, t);
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR, "a lift must enter ASTIR");
    CHECK(nest_motion_take_onset(), "REST->ASTIR must raise exactly one onset edge");
    CHECK(!nest_motion_take_onset(), "the onset edge must be consumed by the first read");

    /* --- 3. 纯倾斜：模长不变，只转方向 —— 必须也能进 ASTIR ---------------- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30); /* 先把基线落在"平放"上 */
    CHECK(nest_motion_posture() == NEST_MOTION_REST, "baseline settle must stay REST");

    /* 绕 y 轴转 30°：模长仍是 1g，只有方向变了。 */
    nest_motion_sample_t tilt = { 0 };
    tilt.acc_x = 2048;              /* 4096 * sin30 */
    tilt.acc_z = 3547;              /* 4096 * cos30 */
    t += 100;
    nest_motion_feed(&tilt, t);
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR,
          "a 30 deg tilt with UNCHANGED magnitude must still enter ASTIR");
    CHECK(nest_motion_take_onset(), "tilt must raise an onset edge");

    /* --- 4. 迟滞：低于 ON 阈值的重复小信号不得翻状态 ---------------------- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    for (int i = 0; i < 50; i++) {
        t += 100;
        nest_motion_sample_t tiny = rest_sample();
        tiny.acc_z = ONE_G + 200; /* 0.05g：低于 ON(0.12g) 高于 OFF(0.04g) */
        nest_motion_feed(&tiny, t);
    }
    CHECK(nest_motion_posture() == NEST_MOTION_REST,
          "a sub-threshold signal repeated 50 times must not enter ASTIR");

    /* --- 5. 放回：连续安静足够久 → 回 REST + settle 边沿 ------------------ */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    t += 100;
    nest_motion_feed(&lift, t);
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR, "lift entered ASTIR (setup)");
    (void)nest_motion_take_onset();

    /* 静置 3 s（> SETTLE_DWELL 2500 ms） */
    for (int i = 0; i < 30; i++) {
        t += 100;
        nest_motion_sample_t s = rest_sample();
        nest_motion_feed(&s, t);
    }
    CHECK(nest_motion_posture() == NEST_MOTION_REST,
          "putting it down must return to REST after the settle dwell");
    CHECK(nest_motion_take_settle(), "ASTIR->REST must raise exactly one settle edge");
    CHECK(!nest_motion_take_settle(), "the settle edge must be consumed by the first read");

    /* --- 6. 最小驻留：刚进 ASTIR 就安静，不足 400 ms 不得弹回 ------------- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    t += 100;
    nest_motion_feed(&lift, t);
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR, "lift entered ASTIR (setup)");
    t += 100; /* 只过了 100 ms，远小于 MIN_ASTIR 400 ms */
    nest_motion_sample_t s = rest_sample();
    nest_motion_feed(&s, t);
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR,
          "must not bounce back to REST before the minimum dwell");

    /* --- 7. 基线不得在 ASTIR 期间跟随：一直倾斜拿着仍是 ASTIR ------------- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    for (int i = 0; i < 200; i++) {
        t += 100;
        nest_motion_feed(&tilt, t); /* 持续 20 s 保持 30° */
    }
    CHECK(nest_motion_posture() == NEST_MOTION_ASTIR,
          "holding a constant tilt for 20 s must NOT be absorbed as rest");

    /* --- 8. 强度：静置 0，大动作饱和到上限 -------------------------------- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    CHECK(nest_motion_intensity() == 0, "rest intensity 0");
    t += 100;
    nest_motion_sample_t huge = rest_sample();
    huge.acc_z = ONE_G * 3;
    nest_motion_feed(&huge, t);
    CHECK(nest_motion_intensity() == 255, "a large jolt must saturate intensity, got %d",
          nest_motion_intensity());

    /* --- 9. T42 倾斜方向：静置归零；往哪边倾就往哪边给分量，且不串轴 ---- */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    nest_motion_tilt_t tl;
    nest_motion_tilt(&tl);
    CHECK(tl.x_permille == 0 && tl.y_permille == 0,
          "level with the baseline must read as no lean (got %d, %d)",
          tl.x_permille, tl.y_permille);

    /* 绕 y 轴倾 30°：重力在 +x 上分出 sin30 = 0.5 → +500 permille，
     * 而模长仍然是 1g —— 正是"只看模长根本看不见轻倾"那一课的同一件事。 */
    nest_motion_sample_t lean_x = rest_sample();
    lean_x.acc_x = ONE_G * 500 / 1000;
    lean_x.acc_z = ONE_G * 866 / 1000;
    t += 100;
    nest_motion_feed(&lean_x, t);
    nest_motion_tilt(&tl);
    CHECK(tl.x_permille > 300 && tl.x_permille < 700,
          "leaning +x must read as a positive x lean (~500), got %d", tl.x_permille);
    CHECK(tl.y_permille == 0,
          "leaning +x must not invent a y lean, got %d", tl.y_permille);

    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    nest_motion_sample_t lean_y = rest_sample();
    lean_y.acc_y = ONE_G * 500 / 1000;
    lean_y.acc_z = ONE_G * 866 / 1000;
    t += 100;
    nest_motion_feed(&lean_y, t);
    nest_motion_tilt(&tl);
    CHECK(tl.y_permille > 300 && tl.y_permille < 700,
          "leaning +y must read as a positive y lean (~500), got %d", tl.y_permille);

    /* 反向必须是负分量：否则 RHYTHM 彩蝶和 NATURE 粒子会往同一边飘。 */
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    nest_motion_sample_t lean_neg = rest_sample();
    lean_neg.acc_x = -(ONE_G * 500 / 1000);
    lean_neg.acc_z = ONE_G * 866 / 1000;
    t += 100;
    nest_motion_feed(&lean_neg, t);
    nest_motion_tilt(&tl);
    CHECK(tl.x_permille < -300 && tl.x_permille > -700,
          "leaning -x must read as a negative x lean (~-500), got %d", tl.x_permille);

    /* --- 10. T42 修正：IMU 帧→屏幕帧重映射（nest_motion_tilt_screen）---
     * 板子实测 IMU 在 PCB 反面（2026-10-17），相对圆屏转了 90° + 镜像。
     * H2 校准：上下对、左右反 → 翻 NEST_TILT_SCREEN_X_FROM_Y 为 -1，
     * 契约定为 "向下倾→屏幕Y正(下)、IMU +y 倾→屏幕X负(左)"。
     * 这里锁死这个契约，免得以后有人改宏把方向又弄反。 */
    nest_motion_tilt_t sc;
    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    nest_motion_sample_t lm_x = rest_sample();
    lm_x.acc_x = ONE_G * 500 / 1000;
    lm_x.acc_z = ONE_G * 866 / 1000;
    t += 100;
    nest_motion_feed(&lm_x, t);
    nest_motion_tilt_screen(&sc);
    CHECK(sc.y_permille > 300 && sc.y_permille < 700,
          "IMU +x lean must map to screen DOWN (+y), got (%d,%d)",
          sc.x_permille, sc.y_permille);
    CHECK(sc.x_permille == 0,
          "IMU +x lean must not map to any screen x, got %d", sc.x_permille);

    nest_motion_init(&cfg);
    t = 0;
    feed_rest(&t, 100, 30);
    nest_motion_sample_t lm_y = rest_sample();
    lm_y.acc_y = ONE_G * 500 / 1000;
    lm_y.acc_z = ONE_G * 866 / 1000;
    t += 100;
    nest_motion_feed(&lm_y, t);
    nest_motion_tilt_screen(&sc);
    CHECK(sc.x_permille < -300 && sc.x_permille > -700,
          "IMU +y lean must map to screen LEFT (-x) after H2 sign fix, got (%d,%d)",
          sc.x_permille, sc.y_permille);
    CHECK(sc.y_permille == 0,
          "IMU +y lean must not map to any screen y, got %d", sc.y_permille);

    printf("motion: %d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
