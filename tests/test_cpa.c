/* test_cpa.c — the CPA solver must recover a known AES key from
 * simulated traces.
 *
 * Standard case: 800 traces, 128 samples, jitter +/-4, noise sigma
 * 2.5 — every byte must come back rank 1 with a clear correlation
 * margin. Also checked: the aligner recovers (nearly) every trace's
 * true shift, the solver works with no jitter at all, and it still
 * recovers the key at higher noise with more traces.
 */
#include "aafi_test.h"
#include "aafi_trace.h"
#include "aafi_cpa.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t TEST_KEY[16] = {0x00, 0x11, 0x22, 0x33, 0x44,
                                     0x55, 0x66, 0x77, 0x88, 0x99,
                                     0xaa, 0xbb, 0xcc, 0xdd, 0xee,
                                     0xff};

static void base_config(aafi_trace_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->key, TEST_KEY, 16);
    cfg->n_traces = 800;
    cfg->n_samples = 128;
    cfg->seed = 0xA0F1C0FFEEu;
    cfg->noise_sigma = 2.5;
    cfg->leak_gain = 1.0;
    cfg->leak_base = 16;
    cfg->leak_stride = 4;
    cfg->sig_base = 4;
    cfg->sig_gain = 8.0;
    cfg->jitter = 4;
}

static void check_recovery(const char *name, const aafi_trace_config_t *cfg,
                           int align)
{
    aafi_trace_set_t set;
    aafi_cpa_result_t result;
    int *est = NULL;
    int i;
    AAFI_CHECK(aafi_trace_generate(cfg, &set) == 0);
    if (align) {
        est = (int *)malloc((size_t)set.n_traces * sizeof(int));
        AAFI_CHECK(est != NULL);
        if (est != NULL) {
            int exact = 0, within_one = 0;
            int offset;
            aafi_trace_align(&set, cfg->jitter, est);
            /* The shifts are relative to trace 0's position: the
             * invariant is that est[i] - true_shift[i] is the same
             * for every trace. */
            offset = est[0] - set.true_shift[0];
            for (i = 0; i < set.n_traces; i++) {
                int rel = est[i] - set.true_shift[i];
                if (rel == offset) {
                    exact++;
                }
                if (rel >= offset - 1 && rel <= offset + 1) {
                    within_one++;
                }
            }
            /* The aligner must nail (nearly) every shift. A few
             * outlier traces landing 2+ samples off is normal for a
             * correlator; the CPA is robust to them (it recovers
             * 16/16 regardless), so within-one is a 95% bar, not
             * perfection. */
            AAFI_CHECK_MSG(exact * 10 >= set.n_traces * 9,
                           "%s: aligner exact (relative) on %d/%d traces",
                           name, exact, set.n_traces);
            AAFI_CHECK_MSG(within_one * 20 >= set.n_traces * 19,
                           "%s: aligner within 1 (relative) on %d/%d traces",
                           name, within_one, set.n_traces);
            free(est);
        }
    }
    AAFI_CHECK(aafi_cpa_run(&set, cfg->key, &result) == 0);
    AAFI_CHECK_MSG(result.bytes_correct == 16,
                   "%s: recovered %d/16 bytes", name,
                   result.bytes_correct);
    for (i = 0; i < 16; i++) {
        AAFI_CHECK_MSG(result.byte[i].true_rank == 1,
                       "%s: byte %d rank %d", name, i,
                       result.byte[i].true_rank);
        AAFI_CHECK_MSG(result.byte[i].best_corr > 0.2,
                       "%s: byte %d corr %.4f too low", name, i,
                       result.byte[i].best_corr);
    }
    aafi_trace_free(&set);
}

int main(void)
{
    aafi_trace_config_t cfg;

    base_config(&cfg);
    check_recovery("standard", &cfg, 1);

    /* No jitter: the solver works without alignment too. */
    base_config(&cfg);
    cfg.jitter = 0;
    check_recovery("no-jitter", &cfg, 0);

    /* Higher noise, more traces: still recovers. */
    base_config(&cfg);
    cfg.noise_sigma = 4.0;
    cfg.n_traces = 1500;
    check_recovery("high-noise", &cfg, 1);

    /* Bad arguments are rejected. */
    {
        aafi_trace_set_t set;
        aafi_cpa_result_t result;
        base_config(&cfg);
        AAFI_CHECK(aafi_trace_generate(&cfg, &set) == 0);
        AAFI_CHECK(aafi_cpa_run(NULL, cfg.key, &result) != 0);
        AAFI_CHECK(aafi_cpa_run(&set, NULL, &result) != 0);
        AAFI_CHECK(aafi_cpa_run(&set, cfg.key, NULL) != 0);
        aafi_trace_free(&set);
    }

    return aafi_test_finish("test_cpa");
}
