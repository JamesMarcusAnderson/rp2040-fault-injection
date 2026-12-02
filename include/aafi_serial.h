/* aafi_serial.h — host-side serial link to the glitch firmware.
 *
 * Part of the AutistAudit fault-injection engine (aafi). Two
 * backends behind one API: a real POSIX serial device (the RP2040
 * over a USB-UART bridge at 115200 8N1) and an in-memory simulated
 * link the tests use to exercise the CLI without hardware. The
 * simulated link has a device end the test drives, so a test can
 * play the firmware and watch what the host sends it.
 */
#ifndef AAFI_SERIAL_H
#define AAFI_SERIAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct aafi_serial aafi_serial_t;

/* Open a real serial device (e.g. /dev/ttyACM0) at the given baud.
 * Returns NULL on failure. */
aafi_serial_t *aafi_serial_open(const char *path, int baud);

/* Open an in-memory simulated link. */
aafi_serial_t *aafi_serial_open_sim(void);

void aafi_serial_close(aafi_serial_t *s);

/* Write bytes to the device. Returns 0 on success, -1 on error. */
int aafi_serial_write(aafi_serial_t *s, const char *data, size_t len);

/* Read up to len bytes, waiting at most timeout_ms. Returns the
 * number of bytes read (0 on timeout), or -1 on error. */
int aafi_serial_read(aafi_serial_t *s, char *buf, size_t len,
                     int timeout_ms);

/* Read one LF-terminated line (the '\n' is stripped). Returns the
 * line length, 0 on timeout with no data, or -1 on error/overflow. */
int aafi_serial_read_line(aafi_serial_t *s, char *buf, size_t buf_len,
                          int timeout_ms);

/* Device end of a simulated link: bytes the (fake) firmware sends to
 * the host. Returns 0 on success, -1 if the link is not simulated. */
int aafi_serial_sim_feed(aafi_serial_t *s, const char *data, size_t len);

/* Device end of a simulated link: read bytes the host sent to the
 * (fake) firmware. Returns the number of bytes read. */
int aafi_serial_sim_drain(aafi_serial_t *s, char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_SERIAL_H */
