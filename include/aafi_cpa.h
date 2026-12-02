/* aafi_cpa.h — Correlation Power Analysis engine.
 *
 * Part of the AutistAudit fault-injection engine (aafi). Given a set of
 * power traces and the plaintexts that produced them, this recovers an
 * AES-128 key byte by byte: for each key byte and each of the 256
 * guesses it builds the hypothetical first-round S-box Hamming-weight
 * leakage and correlates it against every sample of the traces. The
 * guess with the highest absolute Pearson correlation wins. The
 * result reports, per byte, the winning guess, its correlation, the
 * sample where it peaked, and the rank of the true key byte — so a
 * test can prove the solver recovered the key and by what margin.
 */
#ifndef AAFI_CPA_H
#define AAFI_CPA_H

#include <stdint.h>

#include "aafi_trace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int best_guess;   /* winning key-byte guess (0..255) */
    double best_corr; /* its absolute Pearson correlation */
    int best_sample;  /* sample where the correlation peaked */
    int true_rank;    /* rank of the true key byte, 1 = best */
    double true_corr; /* the true key byte's absolute correlation */
} aafi_cpa_byte_result_t;

typedef struct {
    aafi_cpa_byte_result_t byte[16];
    uint8_t recovered_key[16];
    int bytes_correct; /* how many of the 16 bytes match the true key */
} aafi_cpa_result_t;

/* Run the attack. `set` must hold aligned traces; `key` is the true
 * key, used only to rank the correct guesses (the solver never sees
 * it). Returns 0 on success, -1 on bad args. */
int aafi_cpa_run(const aafi_trace_set_t *set, const uint8_t key[16],
                 aafi_cpa_result_t *result);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_CPA_H */
