/* aafi_firmware.h — RP2040 glitch firmware.
 *
 * Part of the AutistAudit fault-injection engine (aafi). The firmware
 * loads the assembled glitch program into PIO0 state machine 0,
 * arms it with a (delay, width) pair over the UART command link, and
 * reports the trigger-to-done timing. The same source compiles for
 * the RP2040 target and, with AAFI_HOST_TEST defined, for the host
 * test harness (the HAL simulates the registers there).
 *
 * Command protocol (115200 8N1, one line per command, LF-terminated):
 *   PING            -> "PONG aafi <version>\n"
 *   ARM <delay> <width>
 *                   -> "ARMED <delay> <width>\n" or "ERR <reason>\n"
 *   STATUS          -> "STATUS armed=<0|1> done=<0|1> arm_us=<n>
 *                      done_us=<n> delta_us=<n>\n"
 *   RESET           -> "RESET OK\n" (state machine reset, IRQ cleared)
 * delay and width are PIO cycles; both must be >= 1. The firmware
 * never glitches without an ARM command: an unarmed state machine
 * blocks on its first PULL and can never fire.
 */
#ifndef AAFI_FIRMWARE_H
#define AAFI_FIRMWARE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AAFI_FW_VERSION "0.1.0"
#define AAFI_FW_UART_BAUD 115200u
#define AAFI_FW_MAX_DELAY 65535u
#define AAFI_FW_MAX_WIDTH 65535u
#define AAFI_FW_LINE_MAX 64

typedef struct {
    uint32_t sysclk_hz;
    int armed;
    int done;
    uint64_t arm_us;
    uint64_t done_us;
    char line[AAFI_FW_LINE_MAX];
    int line_len;
} aafi_fw_t;

void aafi_fw_init(aafi_fw_t *fw, uint32_t sysclk_hz);

/* Read the free-running 1 MHz timer (microseconds since reset). */
uint64_t aafi_fw_timestamp_us(void);

/* Arm a shot. Returns 0 on success, -1 if delay/width are out of
 * range or the TX FIFO did not accept the words. */
int aafi_fw_arm(aafi_fw_t *fw, uint32_t delay, uint32_t width);

/* Poll the done IRQ. Returns 1 if a shot completed (records the
 * timestamp and clears the IRQ), 0 if not yet, -1 on error. */
int aafi_fw_poll(aafi_fw_t *fw);

/* Reset the state machine and the firmware's shot state. */
void aafi_fw_reset(aafi_fw_t *fw);

/* Handle one complete command line (no newline). Writes the reply
 * to the UART. */
void aafi_fw_command(aafi_fw_t *fw, const char *line);

/* One iteration of the main loop: consume at most one available
 * UART character, dispatching a complete line. Returns 1 if a
 * command was processed, 0 otherwise. */
int aafi_fw_loop_once(aafi_fw_t *fw);

/* The real main loop (never returns). Target build only. */
void aafi_fw_main(aafi_fw_t *fw);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_FIRMWARE_H */
