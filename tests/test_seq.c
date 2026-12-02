/* test_seq.c — the fault-injection sequencer against the analytic
 * bypass window.
 *
 * The expected classification for each (delay, width) is computed
 * here independently from the documented victim model and the
 * documented timing formula — it is not read back from the
 * sequencer's own code. If the PIO timing, the victim model, or the
 * sequencer's sweep is wrong by even one cycle, the window moves and
 * this test fails.
 *
 * Documented model (victim cycle 0 = the trigger edge):
 *   load phase 10..49, decision cycle 82;
 *   glitch high during victim cycles [delay+2, delay+width+2].
 *   crash if that interval overlaps the load phase;
 *   bypass if it covers cycle 82 (and does not overlap the load);
 *   otherwise no effect.
 */
#include "aafi_test.h"
#include "aafi_seq.h"
#include "aafi_pio_program.h"

#include <string.h>

static aafi_seq_class_t expected_class(int delay, int width)
{
    int first = delay + 2;
    int last = delay + width + 2;
    int overlaps_load = (first <= 49 && last >= 10);
    int covers_decision = (first <= 82 && last >= 82);
    if (overlaps_load) {
        return AAFI_SEQ_CRASH;
    }
    if (covers_decision) {
        return AAFI_SEQ_BYPASS;
    }
    return AAFI_SEQ_NO_EFFECT;
}

static void seq_config(aafi_seq_config_t *cfg)
{
    aafi_piosim_config_t pio_cfg;
    memset(cfg, 0, sizeof(*cfg));
    memset(&pio_cfg, 0, sizeof(pio_cfg));
    pio_cfg.in_base = 0;
    pio_cfg.set_base = 1;
    pio_cfg.set_count = 1;
    pio_cfg.out_base = 0;
    pio_cfg.out_count = 32;
    pio_cfg.jmp_pin = 0;
    cfg->delay_min = 1;
    cfg->delay_max = 100;
    cfg->width_min = 1;
    cfg->width_max = 20;
    cfg->shots = 1;
    cfg->trigger_cycle = 100;
    cfg->program = aafi_pio_program;
    cfg->program_len = AAFI_PIO_PROGRAM_LEN;
    cfg->program_origin = AAFI_PIO_PROGRAM_ORIGIN;
    cfg->pio_cfg = pio_cfg;
    cfg->crowbar_pin = 1;
    cfg->trigger_pin = 0;
}

int main(void)
{
    aafi_seq_config_t cfg;
    aafi_seq_result_t res;
    int d, w, idx;
    int exp_bypass = 0, exp_crash = 0, exp_no_effect = 0;

    /* The sweep must match the analytic window point by point. */
    seq_config(&cfg);
    AAFI_CHECK(aafi_seq_run(&cfg, &res) == 0);
    AAFI_CHECK(res.n_points == 2000);
    AAFI_CHECK(res.n_error == 0);
    for (d = cfg.delay_min; d <= cfg.delay_max; d++) {
        for (w = cfg.width_min; w <= cfg.width_max; w++) {
            idx = (d - cfg.delay_min) * 20 + (w - cfg.width_min);
            aafi_seq_class_t want = expected_class(d, w);
            if (want == AAFI_SEQ_BYPASS) exp_bypass++;
            else if (want == AAFI_SEQ_CRASH) exp_crash++;
            else exp_no_effect++;
            AAFI_CHECK_MSG(res.points[idx].cls == want,
                           "d=%d w=%d: got %s, want %s", d, w,
                           aafi_seq_class_name(res.points[idx].cls),
                           aafi_seq_class_name(want));
            /* The measured pin interval must match the formula. */
            AAFI_CHECK_MSG(res.points[idx].assert_cycle ==
                               cfg.trigger_cycle + (uint64_t)d + 2,
                           "d=%d w=%d: assert=%llu", d, w,
                           (unsigned long long)res.points[idx].assert_cycle);
            AAFI_CHECK_MSG(res.points[idx].deassert_cycle ==
                               cfg.trigger_cycle + (uint64_t)d +
                                   (uint64_t)w + 3,
                           "d=%d w=%d: deassert=%llu", d, w,
                           (unsigned long long)res.points[idx].deassert_cycle);
            AAFI_CHECK(res.points[idx].successes == 1);
        }
    }
    AAFI_CHECK_MSG(res.n_bypass == exp_bypass,
                   "bypass count %d want %d", res.n_bypass, exp_bypass);
    AAFI_CHECK_MSG(res.n_crash == exp_crash,
                   "crash count %d want %d", res.n_crash, exp_crash);
    AAFI_CHECK_MSG(res.n_no_effect == exp_no_effect,
                   "no-effect count %d want %d", res.n_no_effect,
                   exp_no_effect);
    AAFI_CHECK(res.n_no_effect + res.n_crash + res.n_bypass +
                   res.n_error == res.n_points);
    aafi_seq_free(&res);

    /* Spot checks at the window edges (readable, one at a time). */
    AAFI_CHECK(expected_class(80, 1) == AAFI_SEQ_BYPASS);
    AAFI_CHECK(expected_class(79, 1) == AAFI_SEQ_BYPASS);
    AAFI_CHECK(expected_class(48, 1) == AAFI_SEQ_NO_EFFECT);
    AAFI_CHECK(expected_class(47, 1) == AAFI_SEQ_CRASH);
    AAFI_CHECK(expected_class(1, 1) == AAFI_SEQ_NO_EFFECT);
    AAFI_CHECK(expected_class(81, 1) == AAFI_SEQ_NO_EFFECT);
    AAFI_CHECK(expected_class(82, 1) == AAFI_SEQ_NO_EFFECT);

    /* Determinism: a second run gives identical results. */
    {
        aafi_seq_result_t res2;
        seq_config(&cfg);
        AAFI_CHECK(aafi_seq_run(&cfg, &res2) == 0);
        AAFI_CHECK(res2.n_bypass == exp_bypass);
        AAFI_CHECK(res2.n_crash == exp_crash);
        AAFI_CHECK(res2.n_no_effect == exp_no_effect);
        aafi_seq_free(&res2);
    }

    /* Bad arguments are rejected. */
    AAFI_CHECK(aafi_seq_run(NULL, &res) != 0);
    seq_config(&cfg);
    cfg.delay_min = 0;
    AAFI_CHECK(aafi_seq_run(&cfg, &res) != 0);
    seq_config(&cfg);
    cfg.shots = 0;
    AAFI_CHECK(aafi_seq_run(&cfg, &res) != 0);

    return aafi_test_finish("test_seq");
}
