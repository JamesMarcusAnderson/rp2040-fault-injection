/* aafi_serial.c — host-side serial link to the glitch firmware.
 *
 * Real backend: POSIX termios, raw mode, 115200 8N1 (or the baud the
 * caller asks for). Simulated backend: two in-memory ring buffers,
 * one per direction, so the CLI and the firmware protocol can be
 * tested without any hardware attached.
 */
/* Feature-test macros first: cfmakeraw needs _DEFAULT_SOURCE and
 * nanosleep needs _POSIX_C_SOURCE under strict -std=c11. */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "aafi_serial.h"

#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/select.h>
#include <time.h>

#define AAFI_SIM_BUF_SIZE 4096

struct aafi_serial {
    int fd;     /* real device, or -1 for the simulated link */
    int is_sim;
    char h2d[AAFI_SIM_BUF_SIZE]; /* host -> device */
    int h2d_head, h2d_tail;
    char d2h[AAFI_SIM_BUF_SIZE]; /* device -> host */
    int d2h_head, d2h_tail;
};

static int aafi_baud_to_speed(int baud)
{
    switch (baud) {
    case 9600: return B9600;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    default: return -1;
    }
}

aafi_serial_t *aafi_serial_open(const char *path, int baud)
{
    aafi_serial_t *s;
    struct termios tio;
    int speed;

    if (path == NULL) {
        return NULL;
    }
    speed = aafi_baud_to_speed(baud);
    if (speed < 0) {
        return NULL;
    }
    s = (aafi_serial_t *)calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    s->fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (s->fd < 0) {
        free(s);
        return NULL;
    }
    if (tcgetattr(s->fd, &tio) != 0) {
        close(s->fd);
        free(s);
        return NULL;
    }
    cfmakeraw(&tio);
    cfsetispeed(&tio, (speed_t)speed);
    cfsetospeed(&tio, (speed_t)speed);
    tio.c_cflag |= CREAD | CLOCAL;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(s->fd, TCSANOW, &tio) != 0) {
        close(s->fd);
        free(s);
        return NULL;
    }
    tcflush(s->fd, TCIOFLUSH);
    s->is_sim = 0;
    return s;
}

aafi_serial_t *aafi_serial_open_sim(void)
{
    aafi_serial_t *s = (aafi_serial_t *)calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    s->fd = -1;
    s->is_sim = 1;
    return s;
}

void aafi_serial_close(aafi_serial_t *s)
{
    if (s == NULL) {
        return;
    }
    if (s->fd >= 0) {
        close(s->fd);
    }
    free(s);
}

/* Ring buffer helpers (simulated link). head = write index, tail =
 * read index; one slot is always left empty to distinguish full from
 * empty. */
static int aafi_ring_put(char *buf, int *head, int tail, char c)
{
    int next = (*head + 1) % AAFI_SIM_BUF_SIZE;
    if (next == tail) {
        return -1; /* full */
    }
    buf[*head] = c;
    *head = next;
    return 0;
}

static int aafi_ring_get(char *buf, int head, int *tail, char *c)
{
    if (*tail == head) {
        return 0; /* empty */
    }
    *c = buf[*tail];
    *tail = (*tail + 1) % AAFI_SIM_BUF_SIZE;
    return 1;
}

int aafi_serial_write(aafi_serial_t *s, const char *data, size_t len)
{
    size_t i;
    if (s == NULL || data == NULL) {
        return -1;
    }
    if (s->is_sim) {
        for (i = 0; i < len; i++) {
            if (aafi_ring_put(s->h2d, &s->h2d_head, s->h2d_tail,
                              data[i]) != 0) {
                return -1;
            }
        }
        return 0;
    }
    {
        size_t written = 0;
        while (written < len) {
            ssize_t n = write(s->fd, data + written, len - written);
            if (n < 0) {
                return -1;
            }
            written += (size_t)n;
        }
    }
    return 0;
}

int aafi_serial_read(aafi_serial_t *s, char *buf, size_t len,
                     int timeout_ms)
{
    size_t got = 0;
    if (s == NULL || buf == NULL || len == 0) {
        return -1;
    }
    if (s->is_sim) {
        struct timespec step;
        int waited = 0;
        step.tv_sec = 0;
        step.tv_nsec = 1000000L; /* 1 ms */
        while (got < len && waited <= timeout_ms) {
            char c;
            if (aafi_ring_get(s->d2h, s->d2h_head, &s->d2h_tail, &c) == 1) {
                buf[got++] = c;
            } else {
                if (got > 0) {
                    break; /* return what we have */
                }
                if (waited >= timeout_ms) {
                    break;
                }
                nanosleep(&step, NULL);
                waited++;
            }
        }
        return (int)got;
    }
    /* Real device: select() with the timeout, then one read. */
    {
        fd_set rfds;
        struct timeval tv;
        FD_ZERO(&rfds);
        FD_SET(s->fd, &rfds);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        if (select(s->fd + 1, &rfds, NULL, NULL, &tv) <= 0) {
            return 0; /* timeout or error treated as no data */
        }
        {
            ssize_t n = read(s->fd, buf, len);
            if (n < 0) {
                return -1;
            }
            return (int)n;
        }
    }
}

int aafi_serial_read_line(aafi_serial_t *s, char *buf, size_t buf_len,
                          int timeout_ms)
{
    size_t len = 0;
    if (s == NULL || buf == NULL || buf_len < 2) {
        return -1;
    }
    for (;;) {
        char c;
        int n = aafi_serial_read(s, &c, 1, timeout_ms);
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return len == 0 ? 0 : (int)len; /* timeout */
        }
        if (c == '\n') {
            buf[len] = '\0';
            return (int)len;
        }
        if (len + 1 >= buf_len) {
            return -1; /* overflow */
        }
        buf[len++] = c;
    }
}

int aafi_serial_sim_feed(aafi_serial_t *s, const char *data, size_t len)
{
    size_t i;
    if (s == NULL || !s->is_sim || data == NULL) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        if (aafi_ring_put(s->d2h, &s->d2h_head, s->d2h_tail, data[i]) != 0) {
            return -1;
        }
    }
    return 0;
}

int aafi_serial_sim_drain(aafi_serial_t *s, char *buf, size_t len)
{
    size_t got = 0;
    if (s == NULL || !s->is_sim || buf == NULL) {
        return -1;
    }
    while (got < len) {
        char c;
        if (aafi_ring_get(s->h2d, s->h2d_head, &s->h2d_tail, &c) != 1) {
            break;
        }
        buf[got++] = c;
    }
    return (int)got;
}
