/* aafi_trace.c — simulated power traces with an AES leakage model.
 *
 * Leakage model: during the first AES round, the S-box output for each
 * key byte leaks its Hamming weight at a fixed sample offset (one
 * offset per key byte, spaced `leak_stride` samples apart). The leak
 * appears as a small bump (peak plus half-amplitude neighbours) on top
 * of Gaussian noise and a slow per-trace drift, and the whole trace is
 * then shifted by a random integer jitter. This is the standard
 * first-order leakage model used to validate CPA solvers; it is a
 * model, not a claim about any real device's leakage.
 */
#include "aafi_trace.h"
#include "aafi_aes.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

void aafi_rng_seed(aafi_rng_t *rng, uint64_t seed)
{
    rng->state = seed != 0 ? seed : 0x9E3779B97F4A7C15ull;
}

uint64_t aafi_rng_next(aafi_rng_t *rng)
{
    uint64_t x = rng->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng->state = x;
    return x * 0x2545F4914F6CDD1Dull;
}

double aafi_rng_uniform(aafi_rng_t *rng)
{
    /* 53 random bits -> [0, 1) */
    return (double)(aafi_rng_next(rng) >> 11) * (1.0 / 9007199254740992.0);
}

/* The repeatable signature: a fixed 12-sample power envelope (a
 * ramp, a spike, a dip, a second spike) at a fixed offset from the
 * leakage region. The same in every trace, so the mean trace carries
 * it and the aligner can lock onto it. Values are relative; the
 * config's sig_gain scales them. */
#define AAFI_SIG_LEN 12
static const double aafi_signature[AAFI_SIG_LEN] = {
    0.5, 1.0, 1.5, 2.0, 1.0, 0.5, -0.5, -1.0, 1.5, 2.5, 1.0, 0.0,
};

double aafi_rng_gaussian(aafi_rng_t *rng)
{
    /* Box-Muller, one sample per call (the spare is discarded). */
    double u1 = aafi_rng_uniform(rng);
    double u2 = aafi_rng_uniform(rng);
    double r, t;
    if (u1 < 1e-12) {
        u1 = 1e-12;
    }
    r = sqrt(-2.0 * log(u1));
    t = 2.0 * 3.14159265358979323846 * u2;
    return r * cos(t);
}

int aafi_trace_generate(const aafi_trace_config_t *cfg, aafi_trace_set_t *set)
{
    aafi_aes_t aes;
    aafi_rng_t rng;
    int i, j, b;
    size_t total;

    if (cfg == NULL || set == NULL || cfg->n_traces <= 0 ||
        cfg->n_samples <= 0 || cfg->leak_stride <= 0) {
        return -1;
    }
    if (cfg->leak_base + 15 * cfg->leak_stride + 1 >= cfg->n_samples) {
        return -1; /* leakage window does not fit in the trace */
    }
    if (cfg->sig_gain != 0.0 &&
        (cfg->sig_base < 0 ||
         cfg->sig_base + AAFI_SIG_LEN > cfg->n_samples)) {
        return -1; /* signature window does not fit in the trace */
    }
    memset(set, 0, sizeof(*set));
    set->n_traces = cfg->n_traces;
    set->n_samples = cfg->n_samples;
    memcpy(set->key, cfg->key, 16);

    total = (size_t)cfg->n_traces * (size_t)cfg->n_samples;
    set->samples = (float *)malloc(total * sizeof(float));
    set->plaintexts = (uint8_t (*)[16])malloc((size_t)cfg->n_traces * 16);
    set->true_shift = (int *)malloc((size_t)cfg->n_traces * sizeof(int));
    if (set->samples == NULL || set->plaintexts == NULL ||
        set->true_shift == NULL) {
        aafi_trace_free(set);
        return -1;
    }
    if (aafi_aes_init(&aes, cfg->key) != 0) {
        aafi_trace_free(set);
        return -1;
    }
    aafi_rng_seed(&rng, cfg->seed);

    for (i = 0; i < cfg->n_traces; i++) {
        float *trace = set->samples + (size_t)i * cfg->n_samples;
        uint8_t pt[16];
        uint8_t ct[16];
        double phase = aafi_rng_uniform(&rng) * 2.0 * 3.14159265358979323846;
        int shift = 0;
        float *shifted;

        for (b = 0; b < 16; b++) {
            pt[b] = (uint8_t)(aafi_rng_next(&rng) & 0xFFu);
        }
        memcpy(set->plaintexts[i], pt, 16);
        aafi_aes_encrypt_block(&aes, pt, ct);
        (void)ct; /* the ciphertext is real; only the leakage is modelled */

        /* Baseline: Gaussian noise plus a slow drift. */
        for (j = 0; j < cfg->n_samples; j++) {
            double drift = 0.3 * sin(2.0 * 3.14159265358979323846 *
                                     (double)j / 64.0 + phase);
            trace[j] = (float)(aafi_rng_gaussian(&rng) * cfg->noise_sigma + drift);
        }
        /* Repeatable signature: the device's operation envelope,
         * the same in every trace (this is what alignment locks
         * onto). It sits before the leakage region, so it never
         * overlaps a leakage bump. */
        if (cfg->sig_gain != 0.0) {
            for (j = 0; j < AAFI_SIG_LEN; j++) {
                trace[cfg->sig_base + j] =
                    (float)(trace[cfg->sig_base + j] +
                            cfg->sig_gain * aafi_signature[j]);
            }
        }
        /* Leakage bumps: one per key byte, Hamming weight of the
         * first-round S-box output, centred on the peak sample. */
        for (b = 0; b < 16; b++) {
            int peak = cfg->leak_base + b * cfg->leak_stride;
            int hw = aafi_aes_hamming_weight(
                aafi_aes_sbox(&aes, (uint8_t)(pt[b] ^ cfg->key[b])));
            double amp = ((double)hw - 4.0) * cfg->leak_gain;
            trace[peak] = (float)(trace[peak] + amp);
            trace[peak - 1] = (float)(trace[peak - 1] + amp * 0.5);
            trace[peak + 1] = (float)(trace[peak + 1] + amp * 0.5);
        }
        /* Time jitter: shift the whole trace by a random integer. */
        if (cfg->jitter > 0) {
            shift = (int)(aafi_rng_next(&rng) % (uint64_t)(2 * cfg->jitter + 1)) -
                    cfg->jitter;
        }
        set->true_shift[i] = shift;
        if (shift != 0) {
            shifted = (float *)malloc((size_t)cfg->n_samples * sizeof(float));
            if (shifted == NULL) {
                aafi_trace_free(set);
                return -1;
            }
            for (j = 0; j < cfg->n_samples; j++) {
                shifted[j] = 0.0f;
            }
            for (j = 0; j < cfg->n_samples; j++) {
                int dst = j + shift;
                if (dst >= 0 && dst < cfg->n_samples) {
                    shifted[dst] = trace[j];
                }
            }
            memcpy(trace, shifted, (size_t)cfg->n_samples * sizeof(float));
            free(shifted);
        }
    }
    return 0;
}

void aafi_trace_free(aafi_trace_set_t *set)
{
    if (set == NULL) {
        return;
    }
    free(set->samples);
    free(set->plaintexts);
    free(set->true_shift);
    set->samples = NULL;
    set->plaintexts = NULL;
    set->true_shift = NULL;
    set->n_traces = 0;
    set->n_samples = 0;
}

/* One alignment round. The reference is either a single trace
 * (ref_trace != NULL) or the mean of all traces (ref_trace == NULL).
 * For each trace the shift that maximises the correlation with the
 * reference is found and the trace is shifted back by it; the shift
 * applied is added to acc[i] when acc is non-NULL. */
static void aafi_align_round(aafi_trace_set_t *set, int max_shift,
                             const float *ref_trace, int *acc)
{
    int i, j, d;
    int n = set->n_traces;
    int s = set->n_samples;
    double *ref;
    float *shifted;

    ref = (double *)malloc((size_t)s * sizeof(double));
    shifted = (float *)malloc((size_t)s * sizeof(float));
    if (ref == NULL || shifted == NULL) {
        free(ref);
        free(shifted);
        return;
    }
    if (ref_trace != NULL) {
        for (j = 0; j < s; j++) {
            ref[j] = (double)ref_trace[j];
        }
    } else {
        for (j = 0; j < s; j++) {
            double sum = 0.0;
            for (i = 0; i < n; i++) {
                sum += (double)set->samples[(size_t)i * s + j];
            }
            ref[j] = sum / (double)n;
        }
    }

    for (i = 0; i < n; i++) {
        float *trace = set->samples + (size_t)i * s;
        double best_r = -2.0;
        int best_d = 0;
        for (d = -max_shift; d <= max_shift; d++) {
            int lo = d < 0 ? -d : 0;
            int hi = d < 0 ? s : s - d;
            double num = 0.0, den_a = 0.0, den_b = 0.0, r;
            for (j = lo; j < hi; j++) {
                double a = ref[j];
                double b = (double)trace[j + d];
                num += a * b;
                den_a += a * a;
                den_b += b * b;
            }
            if (den_a <= 0.0 || den_b <= 0.0) {
                continue;
            }
            r = num / sqrt(den_a * den_b);
            if (r > best_r) {
                best_r = r;
                best_d = d;
            }
        }
        if (acc != NULL) {
            acc[i] += best_d;
        }
        /* Shift the trace back by best_d: new[j] = trace[j + best_d]. */
        for (j = 0; j < s; j++) {
            shifted[j] = 0.0f;
        }
        for (j = 0; j < s; j++) {
            int src = j + best_d;
            if (src >= 0 && src < s) {
                shifted[j] = trace[src];
            }
        }
        memcpy(trace, shifted, (size_t)s * sizeof(float));
    }
    free(ref);
    free(shifted);
}

void aafi_trace_align(aafi_trace_set_t *set, int max_shift, int *est_shifts)
{
    int i;
    if (set == NULL || set->n_traces <= 0 || set->n_samples <= 0 ||
        max_shift < 0) {
        return;
    }
    if (est_shifts != NULL) {
        for (i = 0; i < set->n_traces; i++) {
            est_shifts[i] = 0;
        }
    }
    /* Round 1: align to trace 0. A single trace is a sharp,
     * undistorted reference — the mean of jittered traces is not,
     * because smearing an asymmetric signature moves its peak and
     * the aligner then locks onto the wrong position. This round
     * aligns every trace to trace 0's position (relative alignment).
     * Round 2: align to the mean of the now relatively aligned
     * traces, which is sharp and refines the result. The final
     * position is trace 0's position, so the estimated shifts are
     * relative: est[i] - true_shift[i] is the same for all i. */
    aafi_align_round(set, max_shift, set->samples, est_shifts);
    aafi_align_round(set, max_shift, NULL, est_shifts);
}
