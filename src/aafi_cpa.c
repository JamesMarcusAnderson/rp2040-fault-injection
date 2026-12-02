/* aafi_cpa.c — Correlation Power Analysis engine.
 *
 * Pearson correlation between the hypothetical leakage (Hamming weight
 * of the first-round S-box output for a guessed key byte) and each
 * sample column of the trace set. The implementation precomputes the
 * per-sample trace sums once, then for each (byte, guess) streams the
 * traces once, accumulating the hypothesis-times-sample products for
 * all samples in a single pass — the whole attack is one multiply-add
 * per (trace, sample, guess) triple, which is the honest cost of CPA.
 */
#include "aafi_cpa.h"
#include "aafi_aes.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

int aafi_cpa_run(const aafi_trace_set_t *set, const uint8_t key[16],
                 aafi_cpa_result_t *result)
{
    int n, s, b, g, j;
    double *sum_t, *sum_t2;
    double *sum_ht;
    uint8_t *h;
    aafi_aes_t aes;

    if (set == NULL || key == NULL || result == NULL ||
        set->n_traces < 2 || set->n_samples <= 0 ||
        set->samples == NULL || set->plaintexts == NULL) {
        return -1;
    }
    n = set->n_traces;
    s = set->n_samples;
    memset(result, 0, sizeof(*result));
    if (aafi_aes_init(&aes, key) != 0) {
        return -1;
    }

    sum_t = (double *)malloc((size_t)s * sizeof(double));
    sum_t2 = (double *)malloc((size_t)s * sizeof(double));
    sum_ht = (double *)malloc((size_t)s * sizeof(double));
    h = (uint8_t *)malloc((size_t)n * sizeof(uint8_t));
    if (sum_t == NULL || sum_t2 == NULL || sum_ht == NULL || h == NULL) {
        free(sum_t);
        free(sum_t2);
        free(sum_ht);
        free(h);
        return -1;
    }
    /* Per-sample trace sums, independent of byte and guess. */
    for (j = 0; j < s; j++) {
        sum_t[j] = 0.0;
        sum_t2[j] = 0.0;
    }
    for (j = 0; j < n; j++) {
        const float *trace = set->samples + (size_t)j * s;
        int k;
        for (k = 0; k < s; k++) {
            double t = (double)trace[k];
            sum_t[k] += t;
            sum_t2[k] += t * t;
        }
    }

    for (b = 0; b < 16; b++) {
        double guess_corr[256];
        double true_corr = 0.0;
        int best_guess = 0;
        double best_corr = -1.0;
        int best_sample = 0;

        for (g = 0; g < 256; g++) {
            double sum_h = 0.0, sum_h2 = 0.0, max_abs = 0.0;
            int max_sample = 0;
            int k;
            for (j = 0; j < n; j++) {
                h[j] = (uint8_t)aafi_aes_hamming_weight(aafi_aes_sbox(
                    &aes, (uint8_t)(set->plaintexts[j][b] ^ (uint8_t)g)));
                sum_h += (double)h[j];
                sum_h2 += (double)h[j] * (double)h[j];
            }
            for (k = 0; k < s; k++) {
                sum_ht[k] = 0.0;
            }
            for (j = 0; j < n; j++) {
                const float *trace = set->samples + (size_t)j * s;
                double hj = (double)h[j];
                int k;
                for (k = 0; k < s; k++) {
                    sum_ht[k] += hj * (double)trace[k];
                }
            }
            for (k = 0; k < s; k++) {
                double num = (double)n * sum_ht[k] - sum_h * sum_t[k];
                double den_a = (double)n * sum_h2 - sum_h * sum_h;
                double den_b = (double)n * sum_t2[k] - sum_t[k] * sum_t[k];
                double r = 0.0;
                if (den_a > 0.0 && den_b > 0.0) {
                    r = num / sqrt(den_a * den_b);
                    if (r < 0.0) {
                        r = -r;
                    }
                }
                if (r > max_abs) {
                    max_abs = r;
                    max_sample = k;
                }
            }
            guess_corr[g] = max_abs;
            if (max_abs > best_corr) {
                best_corr = max_abs;
                best_guess = g;
                best_sample = max_sample;
            }
            if (g == key[b]) {
                true_corr = max_abs;
            }
        }
        /* Rank of the true key byte among the 256 guesses. */
        {
            int rank = 1;
            for (g = 0; g < 256; g++) {
                if (guess_corr[g] > true_corr) {
                    rank++;
                }
            }
            result->byte[b].true_rank = rank;
        }
        result->byte[b].best_guess = best_guess;
        result->byte[b].best_corr = best_corr;
        result->byte[b].best_sample = best_sample;
        result->byte[b].true_corr = true_corr;
        result->recovered_key[b] = (uint8_t)best_guess;
        if (best_guess == key[b]) {
            result->bytes_correct++;
        }
    }

    free(sum_t);
    free(sum_t2);
    free(sum_ht);
    free(h);
    return 0;
}
