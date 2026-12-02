/* aafi_piosim.c — cycle-accurate simulator for one RP2040 PIO state machine.
 *
 * This is a from-scratch model, written from the PIO instruction set
 * description: one instruction per cycle (plus delay bits), X/Y/OSR/ISR
 * registers, TX/RX FIFOs, IRQ flags, and GPIO pin inputs/outputs.
 *
 * Semantics pinned down here (documented, so the bench can check them):
 * - JMP X-- / Y-- : decrement the register, then jump if the result is
 *   not zero. A loop with X = N therefore takes exactly N cycles, and
 *   X = 0 wraps to 0xFFFFFFFF and never exits (the program must not do
 *   that; the glitch program requires delay >= 1).
 * - A pin change made by an instruction executing in cycle c is visible
 *   to the outside world from cycle c + 1. Input events scheduled for
 *   cycle c are applied before cycle c executes.
 * - WAIT samples its source every cycle and retires on the first cycle
 *   the condition holds; a blocking PULL stalls while the TX FIFO is
 *   empty; a blocking PUSH stalls while the RX FIFO is full.
 */
#include "aafi_piosim.h"

#include <string.h>

void aafi_piosim_config_default(aafi_piosim_config_t *cfg)
{
    cfg->in_base = 0;
    cfg->set_base = 0;
    cfg->set_count = 32;
    cfg->out_base = 0;
    cfg->out_count = 32;
    cfg->jmp_pin = 0;
}

void aafi_piosim_init(aafi_piosim_t *sim, const uint16_t *program, int len,
                      int origin, const aafi_piosim_config_t *cfg)
{
    int i;
    memset(sim, 0, sizeof(*sim));
    for (i = 0; i < len && i < 32; i++) {
        sim->prog[i] = program[i];
    }
    sim->prog_len = len;
    sim->origin = origin;
    sim->pc = origin;
    if (cfg != NULL) {
        sim->cfg = *cfg;
    } else {
        aafi_piosim_config_default(&sim->cfg);
    }
}

int aafi_piosim_tx_push(aafi_piosim_t *sim, uint32_t value)
{
    if (sim->tx_count >= AAFI_PIOSIM_FIFO_DEPTH) {
        return -1;
    }
    sim->tx_fifo[sim->tx_tail] = value;
    sim->tx_tail = (sim->tx_tail + 1) % AAFI_PIOSIM_FIFO_DEPTH;
    sim->tx_count++;
    return 0;
}

int aafi_piosim_schedule_pin(aafi_piosim_t *sim, uint64_t cycle,
                             uint32_t mask, uint32_t value)
{
    if (sim->n_pin_events >= AAFI_PIOSIM_MAX_PIN_EVENTS) {
        return -1;
    }
    sim->pin_events[sim->n_pin_events].cycle = cycle;
    sim->pin_events[sim->n_pin_events].mask = mask;
    sim->pin_events[sim->n_pin_events].value = value;
    sim->n_pin_events++;
    return 0;
}

void aafi_piosim_set_pins_in(aafi_piosim_t *sim, uint32_t pins)
{
    sim->pins_in = pins;
}

static void aafi_piosim_log_out(aafi_piosim_t *sim, uint64_t cycle)
{
    if (sim->out_log_len < AAFI_PIOSIM_MAX_OUT_EVENTS) {
        sim->out_log[sim->out_log_len].cycle = cycle;
        sim->out_log[sim->out_log_len].pins = sim->pins_out;
        sim->out_log_len++;
    }
}

static uint32_t aafi_reverse32(uint32_t v)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < 32; i++) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

/* Write `count` bits of `value` (LSB first) into the pin group that
 * starts at `base`. Used by SET/MOV to PINS and PINDIRS. */
static void aafi_write_pin_group(uint32_t *pins,
                                 int base, int count, uint32_t value)
{
    int i;
    for (i = 0; i < count && base + i < 32; i++) {
        if ((value >> i) & 1u) {
            *pins |= (1u << (base + i));
        } else {
            *pins &= ~(1u << (base + i));
        }
    }
}

/* One cycle. Returns 1 if the instruction retired, 0 if it stalled. */
static int aafi_piosim_exec(aafi_piosim_t *sim, uint16_t instr, int *next_pc)
{
    int opcode = (instr >> 13) & 7;
    int delay = (instr >> 8) & 31;
    int stalled = 0;
    (void)delay; /* delay is applied by the caller via sim->busy */

    *next_pc = sim->pc + 1;
    if (*next_pc > 31) {
        *next_pc = sim->origin;
    }

    switch (opcode) {
    case 0: { /* JMP */
        int cond = (instr >> 5) & 7;
        int addr = instr & 31;
        int taken = 0;
        switch (cond) {
        case 0: taken = 1; break;
        case 1: taken = (sim->x == 0); break;
        case 2: sim->x = sim->x - 1; taken = (sim->x != 0); break;
        case 3: taken = (sim->y == 0); break;
        case 4: sim->y = sim->y - 1; taken = (sim->y != 0); break;
        case 5: taken = (sim->x != sim->y); break;
        case 6: taken = ((sim->pins_in >> sim->cfg.jmp_pin) & 1u) != 0; break;
        case 7: taken = (sim->osr_count >= 32); break;
        default: break;
        }
        if (taken) {
            *next_pc = sim->origin + addr;
        }
        break;
    }
    case 1: { /* WAIT */
        int pol = (instr >> 7) & 1;
        int src = (instr >> 5) & 3;
        int idx = instr & 31;
        int sample = 0;
        if (src == 0) {
            sample = (int)((sim->pins_in >> idx) & 1u);
        } else if (src == 1) {
            sample = (int)((sim->pins_in >> (sim->cfg.in_base + idx)) & 1u);
        } else if (src == 2) {
            sample = (int)((sim->irq_flags >> idx) & 1u);
        }
        if (sample == pol) {
            /* condition met: retire */
        } else {
            stalled = 1;
        }
        break;
    }
    case 2: { /* IN */
        int src = (instr >> 5) & 7;
        int count = instr & 31;
        int i;
        uint32_t value = 0;
        if (count == 0) {
            count = 32;
        }
        if (src == 0) {
            value = sim->pins_in;
        } else if (src == 1) {
            value = sim->x;
        } else if (src == 2) {
            value = sim->y;
        } else if (src == 3) {
            value = 0;
        } else if (src == 4) {
            value = 0; /* STATUS: modeled as zero (not used by our program) */
        } else if (src == 5) {
            value = sim->isr;
        } else if (src == 6) {
            value = sim->osr;
        }
        /* Shift right: new bits enter at the top, LSB first from source. */
        for (i = 0; i < count; i++) {
            sim->isr = (sim->isr >> 1) | (((value >> i) & 1u) << 31);
            sim->isr_count++;
        }
        if (sim->isr_count >= 32) {
            /* autopush */
            if (sim->rx_count < AAFI_PIOSIM_FIFO_DEPTH) {
                sim->rx_fifo[sim->rx_tail] = sim->isr;
                sim->rx_tail = (sim->rx_tail + 1) % AAFI_PIOSIM_FIFO_DEPTH;
                sim->rx_count++;
                sim->isr = 0;
                sim->isr_count = 0;
            }
        }
        break;
    }
    case 3: { /* OUT */
        int dst = (instr >> 5) & 7;
        int count = instr & 31;
        int i;
        uint32_t value = 0;
        if (count == 0) {
            count = 32;
        }
        for (i = 0; i < count; i++) {
            value |= ((sim->osr >> i) & 1u) << i;
        }
        sim->osr >>= count;
        sim->osr_count += count;
        if (dst == 0) {
            aafi_write_pin_group(&sim->pins_out, sim->cfg.out_base,
                                 sim->cfg.out_count, value);
        } else if (dst == 1) {
            sim->x = value;
        } else if (dst == 2) {
            sim->y = value;
        } else if (dst == 4) {
            aafi_write_pin_group(&sim->pins_dir, sim->cfg.out_base,
                                 sim->cfg.out_count, value);
        } else if (dst == 5) {
            *next_pc = (int)(value & 31u);
        } else if (dst == 6) {
            sim->isr = value;
            sim->isr_count = 0;
        } else if (dst == 7) {
            sim->osr = value;
            sim->osr_count = 0;
        }
        if (sim->osr_count >= 32) {
            /* autopull */
            if (sim->tx_count > 0) {
                sim->osr = sim->tx_fifo[sim->tx_head];
                sim->tx_head = (sim->tx_head + 1) % AAFI_PIOSIM_FIFO_DEPTH;
                sim->tx_count--;
                sim->osr_count = 0;
            }
        }
        break;
    }
    case 4: { /* PUSH / PULL */
        int is_pull = (instr >> 7) & 1;
        int block = (instr >> 6) & 1;
        int flag = (instr >> 5) & 1;
        if (!is_pull) {
            /* PUSH */
            if (flag && sim->isr_count < 32) {
                break; /* iffull: only push when the shift count is met */
            }
            if (sim->rx_count >= AAFI_PIOSIM_FIFO_DEPTH) {
                if (block) {
                    stalled = 1;
                }
                break;
            }
            sim->rx_fifo[sim->rx_tail] = sim->isr;
            sim->rx_tail = (sim->rx_tail + 1) % AAFI_PIOSIM_FIFO_DEPTH;
            sim->rx_count++;
            sim->isr = 0;
            sim->isr_count = 0;
        } else {
            /* PULL */
            if (flag && sim->osr_count < 32) {
                break; /* ifempty: only pull when the OSR is empty */
            }
            if (sim->tx_count == 0) {
                if (block) {
                    stalled = 1;
                } else {
                    sim->osr = sim->x;
                    sim->osr_count = 0;
                }
                break;
            }
            sim->osr = sim->tx_fifo[sim->tx_head];
            sim->tx_head = (sim->tx_head + 1) % AAFI_PIOSIM_FIFO_DEPTH;
            sim->tx_count--;
            sim->osr_count = 0;
        }
        break;
    }
    case 5: { /* MOV */
        int dst = (instr >> 5) & 7;
        int op = (instr >> 3) & 3;
        int src = instr & 7;
        uint32_t value = 0;
        if (src == 0) {
            value = sim->pins_in;
        } else if (src == 1) {
            value = sim->x;
        } else if (src == 2) {
            value = sim->y;
        } else if (src == 3) {
            value = 0;
        } else if (src == 4) {
            value = 0; /* STATUS: modeled as zero */
        } else if (src == 5) {
            value = sim->isr;
        } else if (src == 6) {
            value = sim->osr;
        }
        if (op == 1) {
            value = ~value;
        } else if (op == 2) {
            value = aafi_reverse32(value);
        }
        if (dst == 0) {
            aafi_write_pin_group(&sim->pins_out, sim->cfg.out_base,
                                 sim->cfg.out_count, value);
        } else if (dst == 1) {
            sim->x = value;
        } else if (dst == 2) {
            sim->y = value;
        } else if (dst == 4) {
            aafi_write_pin_group(&sim->pins_dir, sim->cfg.out_base,
                                 sim->cfg.out_count, value);
        } else if (dst == 5) {
            *next_pc = (int)(value & 31u);
        } else if (dst == 6) {
            sim->isr = value;
            sim->isr_count = 0;
        } else if (dst == 7) {
            sim->osr = value;
            sim->osr_count = 0;
        }
        break;
    }
    case 6: { /* IRQ */
        int clear = (instr >> 7) & 1;
        int wait = (instr >> 6) & 1;
        int idx = instr & 31;
        if (idx > 7) {
            break;
        }
        if (clear) {
            sim->irq_flags &= ~(1u << idx);
        } else {
            sim->irq_flags |= (1u << idx);
        }
        if (wait) {
            /* stall until the flag leaves the state this instruction set */
            int active = clear ? 0 : 1;
            int now = (int)((sim->irq_flags >> idx) & 1u);
            if (now == active) {
                stalled = 1;
            }
        }
        break;
    }
    case 7: { /* SET */
        int dst = (instr >> 5) & 7;
        uint32_t data = (uint32_t)(instr & 31);
        if (dst == 0) {
            aafi_write_pin_group(&sim->pins_out, sim->cfg.set_base,
                                 sim->cfg.set_count, data);
        } else if (dst == 1) {
            sim->x = data;
        } else if (dst == 2) {
            sim->y = data;
        } else if (dst == 4) {
            aafi_write_pin_group(&sim->pins_dir, sim->cfg.set_base,
                                 sim->cfg.set_count, data);
        }
        break;
    }
    default:
        break;
    }
    return stalled ? 0 : 1;
}

void aafi_piosim_step(aafi_piosim_t *sim)
{
    uint64_t cycle = sim->cycles;
    uint32_t pins_before = sim->pins_out;

    /* Apply input pin events scheduled for this cycle or earlier,
     * in the order they were added. */
    while (sim->next_pin_event < sim->n_pin_events &&
           sim->pin_events[sim->next_pin_event].cycle <= cycle) {
        sim->pins_in = (sim->pins_in &
                        ~sim->pin_events[sim->next_pin_event].mask) |
                       (sim->pin_events[sim->next_pin_event].value &
                        sim->pin_events[sim->next_pin_event].mask);
        sim->next_pin_event++;
    }

    if (sim->halted) {
        sim->cycles++;
        return;
    }

    if (sim->busy > 0) {
        sim->busy--;
        sim->cycles++;
        return;
    }

    if (sim->pc < sim->origin || sim->pc >= sim->origin + sim->prog_len) {
        sim->halted = 1;
        sim->cycles++;
        return;
    }

    {
        uint16_t instr = sim->prog[sim->pc - sim->origin];
        int delay = (instr >> 8) & 31;
        int next_pc = sim->pc;
        int retired = aafi_piosim_exec(sim, instr, &next_pc);
        if (retired) {
            sim->pc = next_pc;
            sim->busy = delay;
        }
    }

    if (sim->pins_out != pins_before) {
        aafi_piosim_log_out(sim, cycle);
    }
    sim->cycles++;
}

void aafi_piosim_run(aafi_piosim_t *sim, uint64_t cycles)
{
    uint64_t i;
    for (i = 0; i < cycles; i++) {
        aafi_piosim_step(sim);
    }
}

int aafi_piosim_irq_raised(const aafi_piosim_t *sim, int n)
{
    if (n < 0 || n > 7) {
        return 0;
    }
    return (int)((sim->irq_flags >> n) & 1u);
}

void aafi_piosim_irq_clear(aafi_piosim_t *sim, int n)
{
    if (n >= 0 && n <= 7) {
        sim->irq_flags &= ~(1u << n);
    }
}

uint32_t aafi_piosim_pins_out(const aafi_piosim_t *sim)
{
    return sim->pins_out;
}

int aafi_piosim_pin_high_interval(const aafi_piosim_t *sim, int pin,
                                  uint64_t *first_high, uint64_t *first_low)
{
    int i;
    uint64_t rise = 0, fall = 0;
    int found_rise = 0, found_fall = 0;
    uint32_t bit = 1u << pin;
    uint32_t prev = 0;

    for (i = 0; i < sim->out_log_len; i++) {
        uint32_t now = sim->out_log[i].pins;
        if (!found_rise && (now & bit) && !(prev & bit)) {
            /* Pin change made in cycle c is visible from cycle c + 1. */
            rise = sim->out_log[i].cycle + 1;
            found_rise = 1;
        } else if (found_rise && !found_fall && !(now & bit) && (prev & bit)) {
            fall = sim->out_log[i].cycle + 1;
            found_fall = 1;
            break;
        }
        prev = now;
    }
    if (!found_rise) {
        return -1;
    }
    *first_high = rise;
    *first_low = found_fall ? fall : sim->cycles;
    return 0;
}
