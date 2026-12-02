/* aafi_trace.h — simulated power traces for the CPA engine.
 *
 * Part of the AutistAudit fault-injection engine (aafi). Real power
 * traces come from a bench (ADC capture of the victim's supply rail);
 * on this machine there is no bench, so this module generates
 * synthetic traces with a known key, a Hamming-weight leakage model
 * of a real AES-128 encryption, Gaussian noise, slow drift, and
 * per-trace time jitter. The CPA engine must recover the key from
 * these traces — that is the proof the solver works before it ever
 * sees real silicon.
 *
 * One modelling choice matters for alignment: the leakage term
 * (Hamming weight minus 4) has zero mean, so the mean trace carries
 * almost no leakage signal. Real power traces always carry a
 * repeatable component — the device's clock and operation sequence —
 * which is what alignment locks onto. So the model also carries a
 * fixed signature waveform (a short, distinctive power envelope at a
 * fixed offset from the leakage region, the same in every trace).
 * The aligner cross-correlates against the mean trace, which the
 * signature makes work; without it, alignment is noise.
 *
 * Everything here is deterministic: the same seed reproduces the same
 * traces, so the test suite is reproducible.
 */
#ifndef AAFI_TRACE_H
#define AAFI_TRACE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int n_traces;
    int n_samples;
    float *samples;              /* row-major: n_traces x n_samples */
    uint8_t (*plaintexts)[16];   /* one 16-byte plaintext per trace */
    uint8_t key[16];
    int *true_shift;             /* per-trace jitter actually applied */
} aafi_trace_set_t;

typedef struct {
    uint8_t key[16];
    int n_traces;
    int n_samples;
    double noise_sigma; /* per-sample Gaussian noise, standard deviation */
    int jitter;         /* max absolute time shift per trace, in samples */
    double leak_gain;   /* leakage amplitude per Hamming-weight unit */
    int leak_base;      /* sample where key byte 0 leaks */
    int leak_stride;    /* samples between successive key-byte leaks */
    int sig_base;       /* sample where the repeatable signature starts */
    double sig_gain;    /* signature amplitude (0 disables it) */
    uint64_t seed;
} aafi_trace_config_t;

/* Allocate and generate a trace set. Returns 0 on success, -1 on error. */
int aafi_trace_generate(const aafi_trace_config_t *cfg, aafi_trace_set_t *set);

/* Free a trace set allocated by aafi_trace_generate. */
void aafi_trace_free(aafi_trace_set_t *set);

/* Align every trace to a common position, in two rounds: first to
 * trace 0 (a sharp, undistorted reference), then to the mean of the
 * relatively aligned traces (which refines it). The estimated total
 * shift applied to trace i is written to est_shifts[i] when non-NULL,
 * and the trace is shifted back into alignment in place. The shifts
 * are relative to trace 0's position, so est_shifts[i] minus the
 * trace's true shift is the same for all i — only the relative
 * alignment matters for CPA. max_shift bounds the search. */
void aafi_trace_align(aafi_trace_set_t *set, int max_shift, int *est_shifts);

/* Deterministic PRNG (xorshift64star), exposed for tests. */
typedef struct {
    uint64_t state;
} aafi_rng_t;

void aafi_rng_seed(aafi_rng_t *rng, uint64_t seed);
uint64_t aafi_rng_next(aafi_rng_t *rng);
double aafi_rng_uniform(aafi_rng_t *rng);
double aafi_rng_gaussian(aafi_rng_t *rng);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_TRACE_H */
