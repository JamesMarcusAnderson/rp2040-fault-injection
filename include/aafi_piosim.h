/* aafi_piosim.h — cycle-accurate simulator for the RP2040 PIO.
 *
 * Part of the AutistAudit fault-injection engine (aafi). This is a
 * from-scratch model of one PIO state machine: it executes the
 * assembled 16-bit program one cycle at a time, models the TX/RX
 * FIFOs, the X/Y/OSR/ISR registers, IRQ flags, and the GPIO pin
 * inputs and outputs. It exists so the glitch program's timing can be
 * proven cycle-exact on this machine, where no RP2040 is attached.
 *
 * Timing model: every instruction takes 1 cycle plus its delay bits.
 * A pin change made by an instruction executing in cycle c is visible
 * to the outside world from cycle c + 1 (the victim samples pins at
 * the start of each cycle). Input pin events scheduled for cycle c are
 * applied before cycle c executes.
 */
#ifndef AAFI_PIOSIM_H
#define AAFI_PIOSIM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AAFI_PIOSIM_FIFO_DEPTH 4
#define AAFI_PIOSIM_MAX_PIN_EVENTS 64
#define AAFI_PIOSIM_MAX_OUT_EVENTS 4096

/* One scheduled input-pin change: at `cycle`, the bits in `mask` of
 * the GPIO inputs take the values in `value`. */
typedef struct {
    uint64_t cycle;
    uint32_t mask;
    uint32_t value;
} aafi_pin_event_t;

/* One recorded output change: after `cycle` executed, pins_out was `pins`. */
typedef struct {
    uint64_t cycle;
    uint32_t pins;
} aafi_out_event_t;

/* Pin mapping, matching the firmware's SM configuration. */
typedef struct {
    int in_base;   /* first GPIO used by WAIT PIN / IN */
    int set_base;  /* first GPIO written by SET PINS / MOV PINS */
    int set_count; /* how many GPIOs the SET group covers */
    int out_base;  /* first GPIO written by OUT */
    int out_count; /* how many GPIOs the OUT group covers */
    int jmp_pin;   /* GPIO sampled by the JMP PIN condition */
} aafi_piosim_config_t;

typedef struct {
    uint16_t prog[32];
    int prog_len;
    int origin;
    int pc;
    uint32_t x, y;
    uint32_t osr, isr;
    int osr_count, isr_count;
    uint32_t pins_in;
    uint32_t pins_out;
    uint32_t pins_dir;
    uint32_t irq_flags;
    uint32_t tx_fifo[AAFI_PIOSIM_FIFO_DEPTH];
    int tx_head, tx_tail, tx_count;
    uint32_t rx_fifo[AAFI_PIOSIM_FIFO_DEPTH];
    int rx_head, rx_tail, rx_count;
    int busy; /* remaining delay cycles of the current instruction */
    uint64_t cycles;
    int halted;
    aafi_piosim_config_t cfg;
    aafi_pin_event_t pin_events[AAFI_PIOSIM_MAX_PIN_EVENTS];
    int n_pin_events;
    int next_pin_event; /* index of the next unapplied pin event */
    aafi_out_event_t out_log[AAFI_PIOSIM_MAX_OUT_EVENTS];
    int out_log_len;
} aafi_piosim_t;

/* Default pin mapping: everything based at GPIO 0, 32 pins wide. */
void aafi_piosim_config_default(aafi_piosim_config_t *cfg);

/* Load a program (words from the assembler) and reset the machine. */
void aafi_piosim_init(aafi_piosim_t *sim, const uint16_t *program, int len,
                      int origin, const aafi_piosim_config_t *cfg);

/* Push one word into the TX FIFO. Returns 0, or -1 if the FIFO is full. */
int aafi_piosim_tx_push(aafi_piosim_t *sim, uint32_t value);

/* Schedule an input-pin change. Events must be added in non-decreasing
 * cycle order. Returns 0, or -1 if the table is full. */
int aafi_piosim_schedule_pin(aafi_piosim_t *sim, uint64_t cycle,
                             uint32_t mask, uint32_t value);

/* Set the whole GPIO input state immediately (before the next cycle). */
void aafi_piosim_set_pins_in(aafi_piosim_t *sim, uint32_t pins);

/* Execute one PIO cycle. */
void aafi_piosim_step(aafi_piosim_t *sim);

/* Execute n cycles. */
void aafi_piosim_run(aafi_piosim_t *sim, uint64_t cycles);

/* IRQ flag state. */
int aafi_piosim_irq_raised(const aafi_piosim_t *sim, int n);
void aafi_piosim_irq_clear(aafi_piosim_t *sim, int n);

/* Current output pin state. */
uint32_t aafi_piosim_pins_out(const aafi_piosim_t *sim);

/* Find the victim-observed interval during which `pin` was high:
 * the first cycle it was seen high and the first cycle it was seen low
 * again (both in the simulator's cycle numbering). Returns 0 if the pin
 * went high at least once, -1 if it never did. */
int aafi_piosim_pin_high_interval(const aafi_piosim_t *sim, int pin,
                                  uint64_t *first_high, uint64_t *first_low);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_PIOSIM_H */
