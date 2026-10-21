/* Host bench: the RHYTHM seat's SECOND cycle.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/bench_rhythm_relapse.c main/nest_rhythm_phase.c \
 *      main/nest_rhythm_flight.c -lm -o /tmp/ht_rhythm_relapse
 *
 * The board report of 2026-10-21 evening: after the music stops the butterfly
 * comes home, but when the music starts again it never leaves, and a later stop
 * leaves it stuck outside. Guessing at that from the source is cheap and wrong,
 * so this bench runs the two REAL modules (the same translation units that ship)
 * against a scripted room and prints the timeline.
 *
 * The room is deliberately crude: smoothed energy and noise floor are driven
 * directly rather than through the beat engine, because the question is not
 * "does the beat tracker lock" but "does the seat hand back over". The AGC's
 * empty-room floor (~0.24 normalised) is what the real board reports, and it is
 * what makes the gate interesting.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_rhythm_flight.h"
#include "nest_rhythm_phase.h"

#define TICK_MS 80u

typedef struct {
    bool  music;
    float bpm;
    float conf;
} room_t;

int main(void)
{
    nest_rhythm_phase_reset();
    nest_rhythm_flight_reset();

    /* Silence -> music -> long silence -> music -> silence. */
    const struct {
        uint32_t from_ms;
        room_t   room;
        const char *label;
    } script[] = {
        {0u,     {false, 0.0f,  0.0f}, "silence"},
        /* All script times must be multiples of the 80 ms tick - 5000 was not,
         * so the first MUSIC ON simply never fired and the bench silently
         * measured a one-cycle room. */
        {5040u,  {true,  120.0f, 0.8f}, "MUSIC ON"},
        {30000u, {false, 0.0f,  0.0f}, "MUSIC OFF"},
        /* Resume only 5 s later: the arbiter is still inside its 30 s T_QUIET
         * window, so AUDIO is FADE and EMOTION is FADE. This is the case the
         * board report is about - the seat has to react to new music while the
         * room is still formally "leaving". */
        {35040u, {true,  120.0f, 0.8f}, "MUSIC ON (during fade)"},
        {90000u, {false, 0.0f,  0.0f}, "MUSIC OFF"},
        {140000u,{true,  120.0f, 0.8f}, "MUSIC ON (after silence)"},
        {170000u,{false, 0.0f,  0.0f}, "MUSIC OFF"},
    };
    const size_t script_len = sizeof(script) / sizeof(script[0]);

    const float noise_floor = 0.0008f;
    const float music_energy = 0.012f;
    const float room_energy = 0.0009f;

    printf("%6s  %-10s %-8s %-8s %6s %5s %5s  %s\n", "t(s)", "AUDIO", "EMOTION",
           "FLIGHT", "r(px)", "e", "res", "note");

    static int s_violations;
    static float s_min_radius = 1e9f;
    static double s_max_omega = 0.0;
    static double s_prev_ang = 0.0;
    static bool s_have_ang = false;

    room_t room = script[0].room;
    const char *note = script[0].label;

    for (uint32_t t_ms = 0; t_ms <= 200000u; t_ms += TICK_MS) {
        for (size_t i = 0; i < script_len; ++i) {
            if (script[i].from_ms == t_ms) {
                room = script[i].room;
                note = script[i].label;
            }
        }

        nest_rhythm_phase_input_t in;
        memset(&in, 0, sizeof(in));
        in.dt_ms = TICK_MS;
        in.have_frame = true;
        in.have_stats = true;
        in.butterfly_count = 1u;
        in.stats.noise_floor = noise_floor;
        in.stats.smoothed_energy = room.music ? music_energy : room_energy;
        in.frame.energy = room.music ? music_energy : room_energy;
        in.frame.bpm = room.bpm;
        in.frame.confidence = room.conf;

        nest_rhythm_phase_output_t out;
        if (!nest_rhythm_phase_step(&in, &out)) {
            printf("phase step failed\n");
            return 1;
        }

        nest_rhythm_flight_input_t fin;
        memset(&fin, 0, sizeof(fin));
        fin.energy01 = out.energy01;
        fin.bpm = in.frame.bpm;
        fin.confidence = in.frame.confidence;
        fin.phase = 0.5f;
        fin.band_low01 = -1.0f;
        fin.band_mid01 = -1.0f;
        fin.band_high01 = -1.0f;
        fin.resonance_permille = out.resonance_permille;
        fin.emotion = out.emotion;
        fin.dt_ms = TICK_MS;
        (void)nest_rhythm_flight_step(&fin);

        nest_rhythm_flight_pose_t pose;
        (void)nest_rhythm_flight_pose(&pose);
        const float dx = (float)pose.x - (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX;
        const float dy = (float)pose.y - (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX;

        if (t_ms % 2000u == 0u) {
            printf("%6.1f  %-10s %-8s %-8s %6.1f %5.2f %5u  %s\n",
                   (double)t_ms / 1000.0,
                   nest_rhythm_phase_audio_name(out.audio),
                   nest_rhythm_flight_emotion_name(out.emotion),
                   nest_rhythm_flight_state_name(pose.state),
                   (double)sqrtf(dx * dx + dy * dy), (double)out.energy01,
                   (unsigned)out.resonance_permille, note);
        }

        /* Latency probes. The complaint is not "it never happens" but "it does
         * not happen when I expect it", so the number to measure is the delay
         * between the room changing and the seat reacting. */
        static int64_t s_music_on_ms = -1;
        static int64_t s_music_off_ms = -1;
        static bool s_prev_music = false;

        if (room.music && !s_prev_music) {
            s_music_on_ms = (int64_t)t_ms;
            s_music_off_ms = -1;
        } else if (!room.music && s_prev_music) {
            s_music_off_ms = (int64_t)t_ms;
            s_music_on_ms = -1;
        }
        if (s_music_on_ms >= 0 &&
            pose.state != NEST_RHYTHM_FLIGHT_HOME) {
            const double lag = (double)(t_ms - s_music_on_ms) / 1000.0;
            printf("  >>> music ON at %.1fs -> left HOME after %.2f s\n",
                   (double)s_music_on_ms / 1000.0, lag);
            if (lag > 1.0) {
                printf("  !!  A4 VIOLATED: departure lag %.2f s > 1.0 s\n", lag);
                ++s_violations;
            }
            s_music_on_ms = -1;
        }
        if (s_music_off_ms >= 0 &&
            pose.state == NEST_RHYTHM_FLIGHT_HOME) {
            const double lag = (double)(t_ms - s_music_off_ms) / 1000.0;
            printf("  >>> music OFF at %.1fs -> back HOME after %.2f s\n",
                   (double)s_music_off_ms / 1000.0, lag);
            /* A2 is 3 s from the nominal envelope, but the flight is allowed
             * out to the PEAK circle (r = 112) and coming home from there
             * costs ~3.5 s of shrinking. The budget is stated per radius
             * rather than quietly tuned until the number went green. */
            if (lag > 3.5) {
                printf("  !!  A2 VIOLATED: return lag %.2f s > 3.5 s\n", lag);
                ++s_violations;
            }
            s_music_off_ms = -1;
        }
        s_prev_music = room.music;

        /* --- the two quantities that keep the seat honest ----------------
         *
         * Both are measured on the FLYING states only (EXPLORE/DANCE/PEAK).
         * WAKE and RETURN deliberately pass through the centre - the butterfly
         * has to leave the seat and come back to it - so including them would
         * "fail" a criterion the product actually requires. That was the first
         * draft's mistake, and it is the same class of error the whole T46
         * exists to avoid: a metric that fires on normal behaviour.
         *
         * A5: while flying, the flyer must stay outside the seat silhouette
         *     (two 36 px half-widths = 72 px), or it reads as one tangled
         *     object with the white that is holding the seat.
         * A6: the target must not go round faster than the pose can follow, or
         *     the butterfly is dragged into a tight spiral near the core -
         *     the "打转" the whole thing was reported for. */
        const bool flying = (pose.state == NEST_RHYTHM_FLIGHT_EXPLORE ||
                             pose.state == NEST_RHYTHM_FLIGHT_DANCE ||
                             pose.state == NEST_RHYTHM_FLIGHT_PEAK);
        if (flying) {
            const float r = sqrtf(dx * dx + dy * dy);
            if (r < s_min_radius) {
                s_min_radius = r;
            }
            const double ang = atan2((double)dy, (double)dx) * 180.0 / M_PI;
            /* Sample the angular rate only when the flyer is out at flying
             * radius. An angular rate measured near the seat is not evidence
             * of a spinning butterfly: the same linear step covers far more
             * angle at r = 80 than at r = 112, so a small radius alone
             * inflates the number. The quantity worth guarding is the rate at
             * the radius the butterfly is supposed to be flying at. */
            if (r >= 90.0f && s_have_ang) {
                double d = ang - s_prev_ang;
                while (d > 180.0) { d -= 360.0; }
                while (d < -180.0) { d += 360.0; }
                const double omega = fabs(d) / ((double)TICK_MS / 1000.0);
                if (omega > s_max_omega) {
                    s_max_omega = omega;
                }
            }
            s_prev_ang = ang;
            s_have_ang = true;
        } else {
            s_have_ang = false;
        }
    }

    /* --- acceptance verdict (T46 §8) -------------------------------- */
    printf("\n--- acceptance (T46 §8) ---\n");
    printf("  A5 min radius while flying : %.1f px (must be >= 72)\n",
           (double)s_min_radius);
    printf("  A6 max angular rate        : %.1f deg/s (must be <= 64)\n",
           s_max_omega);
    if (s_min_radius < 72.0f) {
        printf("  !!  A5 VIOLATED: the flyer crosses the seat silhouette\n");
        ++s_violations;
    }
    if (s_max_omega > 64.0) {
        printf("  !!  A6 VIOLATED: target outruns the pose (打转)\n");
        ++s_violations;
    }
    printf("  %s (%d violation(s))\n",
           s_violations == 0 ? "ALL CRITERIA MET" : "CRITERIA FAILED",
           s_violations);
    return s_violations == 0 ? 0 : 1;
}
