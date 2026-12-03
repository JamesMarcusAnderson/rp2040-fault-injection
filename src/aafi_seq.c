/* aafi_seq.c — fault-injection sequencer.
 *
 * Each sweep point is one shot: the sequencer loads the assembled
 * glitch program into the cycle-accurate PIO simulator, feeds it the
 * (delay, width) pair, raises the trigger at the configured cycle, and
 * runs until the program raises its done IRQ (or a cycle budget
 * expires). The crowbar pin's high interval, measured by the
 * simulator, is mapped onto victim cycles (victim cycle 0 is the
 * trigger edge) and classified by the victim model. The sequencer
 * never trusts the nominal delay/width — it always uses the measured
 * pin interval, which is where the cycle accuracy lives.
 */
#include "aafi_seq.h"

#include <stdlib.h>
#include <string.h>

#define AAFI_SEQ_MAX_CYCLES 4096

const char *aafi_seq_class_name(aafi_seq_class_t cls)
{
    switch (cls) {
    case AAFI_SEQ_NO_EFFECT: return "no-effect";
    case AAFI_SEQ_CRASH: return "crash";
    case AAFI_SEQ_BYPASS: return "bypass";
    case AAFI_SEQ_ERROR: return "error";
    default: return "unknown";
    }
}

/* Bench defaults for the glitch sweep: the documented victim timing
 * window and the PIO wiring of the bench. The program itself is the
 * caller's. */
void aafi_seq_config_default(aafi_seq_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->delay_min = 1;
    cfg->delay_max = 100;
    cfg->width_min = 1;
    cfg->width_max = 20;
    cfg->shots = 1;
    cfg->trigger_cycle = 100;
    cfg->crowbar_pin = 1;
    cfg->trigger_pin = 0;
    cfg->pio_cfg.in_base = 0;
    cfg->pio_cfg.set_base = 1;
    cfg->pio_cfg.set_count = 1;
    cfg->pio_cfg.out_base = 0;
    cfg->pio_cfg.out_count = 32;
    cfg->pio_cfg.jmp_pin = 0;
}

aafi_seq_class_t aafi_seq_classify(int64_t first, int64_t last)
{
    int overlaps_load = (first <= AAFI_SEQ_VICTIM_LOAD_LAST &&
                         last >= AAFI_SEQ_VICTIM_LOAD_FIRST);
    int covers_decision = (first <= AAFI_SEQ_VICTIM_DECISION &&
                           last >= AAFI_SEQ_VICTIM_DECISION);
    if (overlaps_load) {
        return AAFI_SEQ_CRASH; /* the load corrupts first, device stops */
    }
    if (covers_decision) {
        return AAFI_SEQ_BYPASS;
    }
    return AAFI_SEQ_NO_EFFECT;
}

/* Run one shot and return the classification plus the measured pin
 * interval (PIO cycles). Returns AAFI_SEQ_ERROR on timeout. */
static aafi_seq_class_t aafi_seq_shot(const aafi_seq_config_t *cfg, int delay,
                                      int width, uint64_t *assert_cycle,
                                      uint64_t *deassert_cycle)
{
    aafi_piosim_t sim;
    uint64_t first_high, first_low;
    uint64_t waited = 0;

    aafi_piosim_init(&sim, cfg->program, cfg->program_len, cfg->program_origin,
                     &cfg->pio_cfg);
    if (aafi_piosim_tx_push(&sim, (uint32_t)delay) != 0 ||
        aafi_piosim_tx_push(&sim, (uint32_t)width) != 0) {
        return AAFI_SEQ_ERROR;
    }
    if (aafi_piosim_schedule_pin(&sim, cfg->trigger_cycle,
                                 (uint32_t)(1u << cfg->trigger_pin),
                                 (uint32_t)(1u << cfg->trigger_pin)) != 0) {
        return AAFI_SEQ_ERROR;
    }
    /* Run until the program raises IRQ 0, or the budget expires. */
    while (!aafi_piosim_irq_raised(&sim, 0) &&
           waited < AAFI_SEQ_MAX_CYCLES) {
        aafi_piosim_step(&sim);
        waited++;
    }
    if (!aafi_piosim_irq_raised(&sim, 0)) {
        return AAFI_SEQ_ERROR;
    }
    if (aafi_piosim_pin_high_interval(&sim, cfg->crowbar_pin, &first_high,
                                      &first_low) != 0) {
        return AAFI_SEQ_ERROR;
    }
    *assert_cycle = first_high;
    *deassert_cycle = first_low;
    /* Map to victim cycles: victim cycle 0 is the trigger edge. */
    {
        int64_t first = (int64_t)first_high - (int64_t)cfg->trigger_cycle;
        int64_t last = (int64_t)first_low - (int64_t)cfg->trigger_cycle - 1;
        return aafi_seq_classify(first, last);
    }
}

int aafi_seq_run(const aafi_seq_config_t *cfg, aafi_seq_result_t *res)
{
    int d, w, s;
    int n_points = 0;

    if (cfg == NULL || res == NULL || cfg->program == NULL ||
        cfg->delay_min < 1 || cfg->delay_max < cfg->delay_min ||
        cfg->width_min < 1 || cfg->width_max < cfg->width_min ||
        cfg->shots < 1) {
        return -1;
    }
    memset(res, 0, sizeof(*res));
    n_points = (cfg->delay_max - cfg->delay_min + 1) *
               (cfg->width_max - cfg->width_min + 1);
    res->points = (aafi_seq_point_t *)malloc((size_t)n_points *
                                             sizeof(aafi_seq_point_t));
    if (res->points == NULL) {
        return -1;
    }
    res->n_points = n_points;

    {
        int idx = 0;
        for (d = cfg->delay_min; d <= cfg->delay_max; d++) {
            for (w = cfg->width_min; w <= cfg->width_max; w++) {
                aafi_seq_point_t *pt = &res->points[idx++];
                uint64_t assert_cycle = 0, deassert_cycle = 0;
                aafi_seq_class_t cls = AAFI_SEQ_ERROR;
                int successes = 0;
                for (s = 0; s < cfg->shots; s++) {
                    aafi_seq_class_t one = aafi_seq_shot(
                        cfg, d, w, &assert_cycle, &deassert_cycle);
                    if (s == 0) {
                        cls = one;
                    }
                    if (one == cls) {
                        successes++;
                    }
                }
                /* Deterministic model: every shot at a point agrees. */
                pt->delay = d;
                pt->width = w;
                pt->cls = cls;
                pt->assert_cycle = assert_cycle;
                pt->deassert_cycle = deassert_cycle;
                pt->successes = successes;
                if (cls == AAFI_SEQ_NO_EFFECT) res->n_no_effect++;
                else if (cls == AAFI_SEQ_CRASH) res->n_crash++;
                else if (cls == AAFI_SEQ_BYPASS) res->n_bypass++;
                else res->n_error++;
            }
        }
    }
    return 0;
}

void aafi_seq_free(aafi_seq_result_t *res)
{
    if (res == NULL) {
        return;
    }
    free(res->points);
    res->points = NULL;
    res->n_points = 0;
}
