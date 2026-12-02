/* test_serial.c — the host serial link over its simulated backend.
 *
 * The real backend (a POSIX device) cannot be tested on this machine
 * without hardware; the simulated link exercises the same API, and
 * the device end lets the test play the firmware.
 */
#include "aafi_test.h"
#include "aafi_serial.h"

#include <string.h>

int main(void)
{
    aafi_serial_t *s;
    char buf[256];
    int n;

    /* Opening a nonexistent device fails cleanly. */
    AAFI_CHECK(aafi_serial_open("/dev/nonexistent-aafi-tty", 115200) == NULL);
    AAFI_CHECK(aafi_serial_open("/dev/null", 12345) == NULL);

    s = aafi_serial_open_sim();
    AAFI_CHECK(s != NULL);

    /* Host -> device: what the host writes is what the device reads. */
    AAFI_CHECK(aafi_serial_write(s, "ARM 100 5\n", 10) == 0);
    n = aafi_serial_sim_drain(s, buf, sizeof(buf) - 1);
    AAFI_CHECK(n == 10);
    buf[n] = '\0';
    AAFI_CHECK(strcmp(buf, "ARM 100 5\n") == 0);

    /* Device -> host: feed a reply, read it back as a line. */
    AAFI_CHECK(aafi_serial_sim_feed(s, "ARMED 100 5\n", 12) == 0);
    n = aafi_serial_read_line(s, buf, sizeof(buf), 1000);
    AAFI_CHECK(n == 11);
    AAFI_CHECK(strcmp(buf, "ARMED 100 5") == 0);

    /* Multiple lines in one feed are read one at a time. */
    AAFI_CHECK(aafi_serial_sim_feed(s, "PONG aafi 0.1.0\nSTATUS armed=0\n",
                                    31) == 0);
    n = aafi_serial_read_line(s, buf, sizeof(buf), 1000);
    AAFI_CHECK(n == 15);
    AAFI_CHECK(strcmp(buf, "PONG aafi 0.1.0") == 0);
    n = aafi_serial_read_line(s, buf, sizeof(buf), 1000);
    AAFI_CHECK(n == 14);
    AAFI_CHECK(strcmp(buf, "STATUS armed=0") == 0);

    /* A read with no data times out with 0. */
    n = aafi_serial_read_line(s, buf, sizeof(buf), 50);
    AAFI_CHECK(n == 0);

    /* A line longer than the buffer is an error. */
    {
        char long_line[300];
        int k;
        for (k = 0; k < 299; k++) {
            long_line[k] = 'x';
        }
        long_line[299] = '\0';
        AAFI_CHECK(aafi_serial_sim_feed(s, long_line, 299) == 0);
        AAFI_CHECK(aafi_serial_sim_feed(s, "\n", 1) == 0);
        n = aafi_serial_read_line(s, buf, 32, 1000);
        AAFI_CHECK(n == -1);
    }

    /* The sim feed/drain APIs refuse a real (non-sim) link. */
    {
        aafi_serial_t *real = aafi_serial_open("/dev/null", 115200);
        if (real != NULL) {
            AAFI_CHECK(aafi_serial_sim_feed(real, "x", 1) != 0);
            AAFI_CHECK(aafi_serial_sim_drain(real, buf, 1) == -1);
            aafi_serial_close(real);
        }
    }

    aafi_serial_close(s);
    aafi_serial_close(NULL); /* closing NULL is safe */

    return aafi_test_finish("test_serial");
}
