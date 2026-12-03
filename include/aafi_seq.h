/* aafi_seq.h — fault-injection sequencer.
 *
 * Part of the AutistAudit fault-injection engine (aafi). The sequencer
 * sweeps glitch delay and width, drives the cycle-accurate PIO
 * simulator for each shot, and classifies the outcome against a
 * cycle-counted victim model. On real hardware the same sweep runs
 * against the live target over the serial link; here the victim is a
 * deterministic model, so the sweep is fully reproducible.
 *
 * Victim model (victim cycle 0 = the trigger edge):
 *   cycles 10..49 : signature load phase — a glitch here corrupts the
 *                   load and the device stops responding (CRASH).
 *   cycles 50..81 : signature compare — a glitch here is contained,
 *                   the device fails closed (NO_EFFECT).
 *   cycle 82      : branch decision — a glitch covering this cycle
 *                   skips the branch and the device boots despite the
 *                   bad signature (BYPASS).
 *   all else     : the glitch lands outside the sensitive window
 *                   (NO_EFFECT).
 * This is a deliberately simple deterministic model. Real silicon is
 * probabilistic: the same (delay, width) sometimes bypasses and
 * sometimes does not, which is why the sequencer counts successes
 * over repeated shots on the bench.
 */
#ifndef AAFI_SEQ_H
#define AAFI_SEQ_H

#include <stdint.h>

#include "aafi_piosim.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Victim phase boundaries, in victim cycles (trigger edge = cycle 0). */
#define AAFI_SEQ_VICTIM_LOAD_FIRST 10
#define AAFI_SEQ_VICTIM_LOAD_LAST 49
#define AAFI_SEQ_VICTIM_COMPARE_FIRST 50
#define AAFI_SEQ_VICTIM_COMPARE_LAST 81
#define AAFI_SEQ_VICTIM_DECISION 82

typedef enum {
    AAFI_SEQ_NO_EFFECT = 0,
    AAFI_SEQ_CRASH = 1,
    AAFI_SEQ_BYPASS = 2,
    AAFI_SEQ_ERROR = 3
} aafi_seq_class_t;

typedef struct {
    int delay_min, delay_max; /* glitch delay sweep, PIO cycles, >= 1 */
    int width_min, width_max; /* glitch width sweep, PIO cycles, >= 1 */
    int shots;                /* shots per point (>= 1) */
    uint64_t trigger_cycle;   /* PIO cycle the trigger pin goes high */
    const uint16_t *program;
    int program_len;
    int program_origin;
    aafi_piosim_config_t pio_cfg;
    int crowbar_pin; /* GPIO of the crowbar output */
    int trigger_pin; /* GPIO of the trigger input */
} aafi_seq_config_t;

typedef struct {
    int delay, width;
    aafi_seq_class_t cls;
    uint64_t assert_cycle;   /* PIO cycle the crowbar was first seen high */
    uint64_t deassert_cycle; /* PIO cycle it was first seen low again */
    int successes;           /* shots that produced this classification */
} aafi_seq_point_t;

typedef struct {
    aafi_seq_point_t *points;
    int n_points;
    int n_no_effect, n_crash, n_bypass, n_error;
} aafi_seq_result_t;

const char *aafi_seq_class_name(aafi_seq_class_t cls);

/* Classify a glitch that is high during victim cycles
 * [first, last] (inclusive). */
aafi_seq_class_t aafi_seq_classify(int64_t first, int64_t last);

/* Bench defaults for the glitch sweep: the documented victim timing
 * window and the PIO wiring of the bench. The program itself is the
 * caller's. */
void aafi_seq_config_default(aafi_seq_config_t *cfg);

/* Run the full sweep. Returns 0 on success, -1 on bad args or
 * allocation failure. */
int aafi_seq_run(const aafi_seq_config_t *cfg, aafi_seq_result_t *res);

void aafi_seq_free(aafi_seq_result_t *res);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_SEQ_H */
