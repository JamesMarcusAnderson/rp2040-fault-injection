/* test_piosim.c — the PIO simulator's timing against the documented
 * model.
 *
 * The documented model: with the trigger edge at cycle T0, the
 * crowbar pin goes high at T0 + delay + 2 and low again at
 * T0 + delay + width + 3, so the pin is high for width + 1 cycles.
 * This test runs the assembled glitch program in the simulator and
 * checks the measured pin interval against that formula, at several
 * (delay, width) points, plus the stall and re-arm behaviour.
 */
#include "aafi_test.h"
#include "aafi_piosim.h"
#include "aafi_pio_program.h"

#include <string.h>

static void sim_config(aafi_piosim_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->in_base = 0;
    cfg->set_base = 1;
    cfg->set_count = 1;
    cfg->out_base = 0;
    cfg->out_count = 32;
    cfg->jmp_pin = 0;
}

/* Run one shot and return the measured crowbar interval. */
static int run_shot(int delay, int width, uint64_t trigger,
                    uint64_t *first_high, uint64_t *first_low)
{
    aafi_piosim_t sim;
    aafi_piosim_config_t cfg;
    uint64_t waited = 0;

    sim_config(&cfg);
    aafi_piosim_init(&sim, aafi_pio_program, AAFI_PIO_PROGRAM_LEN,
                     AAFI_PIO_PROGRAM_ORIGIN, &cfg);
    if (aafi_piosim_tx_push(&sim, (uint32_t)delay) != 0 ||
        aafi_piosim_tx_push(&sim, (uint32_t)width) != 0) {
        return -1;
    }
    if (aafi_piosim_schedule_pin(&sim, trigger, 1u << 0, 1u << 0) != 0) {
        return -1;
    }
    while (!aafi_piosim_irq_raised(&sim, 0) && waited < 4096) {
        aafi_piosim_step(&sim);
        waited++;
    }
    if (!aafi_piosim_irq_raised(&sim, 0)) {
        return -1;
    }
    return aafi_piosim_pin_high_interval(&sim, 1, first_high, first_low);
}

static void check_interval(int delay, int width, uint64_t trigger)
{
    uint64_t first_high = 0, first_low = 0;
    int rc = run_shot(delay, width, trigger, &first_high, &first_low);
    uint64_t want_high = trigger + (uint64_t)delay + 2;
    uint64_t want_low = trigger + (uint64_t)delay + (uint64_t)width + 3;
    AAFI_CHECK_MSG(rc == 0, "shot d=%d w=%d did not complete", delay,
                   width);
    if (rc == 0) {
        AAFI_CHECK_MSG(first_high == want_high,
                       "d=%d w=%d: first_high=%llu want %llu", delay,
                       width, (unsigned long long)first_high,
                       (unsigned long long)want_high);
        AAFI_CHECK_MSG(first_low == want_low,
                       "d=%d w=%d: first_low=%llu want %llu", delay,
                       width, (unsigned long long)first_low,
                       (unsigned long long)want_low);
        AAFI_CHECK_MSG(first_low - first_high == (uint64_t)width + 1,
                       "d=%d w=%d: pulse width %llu want %d", delay,
                       width,
                       (unsigned long long)(first_low - first_high),
                       width + 1);
    }
}

int main(void)
{
    aafi_piosim_t sim;
    aafi_piosim_config_t cfg;

    /* The assembled program is the 11-word glitch program. */
    AAFI_CHECK(AAFI_PIO_PROGRAM_LEN == 11);
    AAFI_CHECK(AAFI_PIO_PROGRAM_ORIGIN == 0);

    /* Timing formula at several points, including the minimums. */
    check_interval(10, 5, 100);
    check_interval(1, 1, 100);
    check_interval(1, 20, 100);
    check_interval(80, 3, 100);
    check_interval(50, 10, 1000);
    check_interval(200, 50, 500);

    /* Stall behaviour: with no TX words the machine blocks on the
     * first PULL (pc 0) and never raises the IRQ. */
    sim_config(&cfg);
    aafi_piosim_init(&sim, aafi_pio_program, AAFI_PIO_PROGRAM_LEN,
                     AAFI_PIO_PROGRAM_ORIGIN, &cfg);
    aafi_piosim_run(&sim, 50);
    AAFI_CHECK(sim.pc == 0);
    AAFI_CHECK(!aafi_piosim_irq_raised(&sim, 0));
    AAFI_CHECK((aafi_piosim_pins_out(&sim) & (1u << 1)) == 0);

    /* With the parameters pushed but no trigger, the machine stalls
     * on WAIT (pc 4) and the crowbar stays low. */
    sim_config(&cfg);
    aafi_piosim_init(&sim, aafi_pio_program, AAFI_PIO_PROGRAM_LEN,
                     AAFI_PIO_PROGRAM_ORIGIN, &cfg);
    AAFI_CHECK(aafi_piosim_tx_push(&sim, 10) == 0);
    AAFI_CHECK(aafi_piosim_tx_push(&sim, 5) == 0);
    aafi_piosim_run(&sim, 100);
    AAFI_CHECK(sim.pc == 4);
    AAFI_CHECK(!aafi_piosim_irq_raised(&sim, 0));
    AAFI_CHECK((aafi_piosim_pins_out(&sim) & (1u << 1)) == 0);

    /* Re-arm: after one shot completes, a second pair can be pushed
     * and the program fires again (the IRQ fires a second time). */
    {
        aafi_piosim_t sim2;
        uint64_t waited = 0;
        sim_config(&cfg);
        aafi_piosim_init(&sim2, aafi_pio_program, AAFI_PIO_PROGRAM_LEN,
                         AAFI_PIO_PROGRAM_ORIGIN, &cfg);
        AAFI_CHECK(aafi_piosim_tx_push(&sim2, 10) == 0);
        AAFI_CHECK(aafi_piosim_tx_push(&sim2, 5) == 0);
        AAFI_CHECK(aafi_piosim_schedule_pin(&sim2, 100, 1u << 0,
                                            1u << 0) == 0);
        while (!aafi_piosim_irq_raised(&sim2, 0) && waited < 4096) {
            aafi_piosim_step(&sim2);
            waited++;
        }
        AAFI_CHECK(aafi_piosim_irq_raised(&sim2, 0));
        aafi_piosim_irq_clear(&sim2, 0);
        AAFI_CHECK(aafi_piosim_tx_push(&sim2, 20) == 0);
        AAFI_CHECK(aafi_piosim_tx_push(&sim2, 7) == 0);
        waited = 0;
        while (!aafi_piosim_irq_raised(&sim2, 0) && waited < 4096) {
            aafi_piosim_step(&sim2);
            waited++;
        }
        AAFI_CHECK(aafi_piosim_irq_raised(&sim2, 0));
    }

    return aafi_test_finish("test_piosim");
}
