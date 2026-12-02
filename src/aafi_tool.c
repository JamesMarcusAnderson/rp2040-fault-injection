/* aafi_tool.c — host CLI for the fault-injection engine.
 *
 *   aafi_tool cpa [--traces N] [--samples S] [--seed N]
 *                 [--noise SIGMA] [--jitter J] [--key HEX]
 *       Generate simulated AES traces, align them, run the CPA
 *       solver, and print the recovered key with per-byte ranks.
 *
 *   aafi_tool sweep [--delay-min N] [--delay-max N]
 *                   [--width-min N] [--width-max N]
 *                   [--trigger N] [--shots N]
 *       Run the fault-injection sweep against the cycle-accurate PIO
 *       simulator and print the classification counts and the bypass
 *       window.
 *
 *   aafi_tool bench --device DEV ARM <delay> <width>
 *       Drive one live shot on the bench: send ARM to the firmware
 *       over the serial link and poll STATUS until the shot is done.
 *       The victim outcome on the real bench is the operator's to
 *       read (its own console); this tool reports the glitcher's
 *       timing, which is what it owns.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aafi_aes.h"
#include "aafi_trace.h"
#include "aafi_cpa.h"
#include "aafi_seq.h"
#include "aafi_piosim.h"
#include "aafi_pio_program.h"
#include "aafi_serial.h"

static void usage(void)
{
    printf("usage:\n");
    printf("  aafi_tool cpa [--traces N] [--samples S] [--seed N]\n");
    printf("                [--noise SIGMA] [--jitter J] [--key HEX]\n");
    printf("  aafi_tool sweep [--delay-min N] [--delay-max N]\n");
    printf("                  [--width-min N] [--width-max N]\n");
    printf("                  [--trigger N] [--shots N]\n");
    printf("  aafi_tool bench --device DEV ARM <delay> <width>\n");
}

static int parse_int(const char *s, int *out)
{
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < 0 || v > 1000000) {
        return -1;
    }
    *out = (int)v;
    return 0;
}

static int parse_double(const char *s, double *out)
{
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end != '\0' || v < 0.0 || v > 100.0) {
        return -1;
    }
    *out = v;
    return 0;
}

static int parse_hex_key(const char *s, uint8_t key[16])
{
    int i;
    if (strlen(s) != 32) {
        return -1;
    }
    for (i = 0; i < 16; i++) {
        int hi, lo;
        char a = s[2 * i], b = s[2 * i + 1];
        hi = (a >= '0' && a <= '9') ? a - '0'
             : (a >= 'a' && a <= 'f') ? a - 'a' + 10
             : (a >= 'A' && a <= 'F') ? a - 'A' + 10 : -1;
        lo = (b >= '0' && b <= '9') ? b - '0'
             : (b >= 'a' && b <= 'f') ? b - 'a' + 10
             : (b >= 'A' && b <= 'F') ? b - 'A' + 10 : -1;
        if (hi < 0 || lo < 0) {
            return -1;
        }
        key[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static void print_key_hex(const uint8_t key[16])
{
    int i;
    for (i = 0; i < 16; i++) {
        printf("%02x", key[i]);
    }
    printf("\n");
}

static int cmd_cpa(int argc, char **argv)
{
    aafi_trace_config_t cfg;
    aafi_trace_set_t set;
    aafi_cpa_result_t result;
    int *est = NULL;
    int i, arg;
    uint8_t key[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                       0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};

    cfg.n_traces = 800;
    cfg.n_samples = 128;
    cfg.seed = 0xA0F1C0FFEEu;
    cfg.noise_sigma = 2.5;
    cfg.leak_gain = 1.0;
    cfg.leak_base = 16;
    cfg.leak_stride = 4;
    cfg.sig_base = 4;
    cfg.sig_gain = 8.0;
    cfg.jitter = 4;
    memcpy(cfg.key, key, 16);

    for (arg = 0; arg < argc; arg++) {
        if (strcmp(argv[arg], "--traces") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.n_traces) != 0) return 1;
        } else if (strcmp(argv[arg], "--samples") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.n_samples) != 0) return 1;
        } else if (strcmp(argv[arg], "--seed") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], (int *)&cfg.seed) != 0) return 1;
        } else if (strcmp(argv[arg], "--noise") == 0 && arg + 1 < argc) {
            if (parse_double(argv[++arg], &cfg.noise_sigma) != 0) return 1;
        } else if (strcmp(argv[arg], "--jitter") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.jitter) != 0) return 1;
        } else if (strcmp(argv[arg], "--key") == 0 && arg + 1 < argc) {
            if (parse_hex_key(argv[++arg], key) != 0) return 1;
            memcpy(cfg.key, key, 16);
        } else {
            fprintf(stderr, "cpa: unknown option %s\n", argv[arg]);
            return 1;
        }
    }

    if (aafi_trace_generate(&cfg, &set) != 0) {
        fprintf(stderr, "cpa: trace generation failed\n");
        return 1;
    }
    est = (int *)malloc((size_t)set.n_traces * sizeof(int));
    if (est == NULL) {
        aafi_trace_free(&set);
        return 1;
    }
    aafi_trace_align(&set, cfg.jitter, est);
    free(est);

    if (aafi_cpa_run(&set, cfg.key, &result) != 0) {
        fprintf(stderr, "cpa: solver failed\n");
        aafi_trace_free(&set);
        return 1;
    }
    printf("traces=%d samples=%d jitter=%d\n", set.n_traces, set.n_samples,
           cfg.jitter);
    printf("byte  guess  corr    sample  true-rank  true-corr\n");
    for (i = 0; i < 16; i++) {
        printf("%4d  %02x     %.4f  %6d  %9d  %.4f\n", i,
               result.byte[i].best_guess, result.byte[i].best_corr,
               result.byte[i].best_sample, result.byte[i].true_rank,
               result.byte[i].true_corr);
    }
    printf("recovered: ");
    print_key_hex(result.recovered_key);
    printf("true:      ");
    print_key_hex(cfg.key);
    printf("bytes correct: %d/16\n", result.bytes_correct);
    aafi_trace_free(&set);
    return result.bytes_correct == 16 ? 0 : 2;
}

static int cmd_sweep(int argc, char **argv)
{
    aafi_seq_config_t cfg;
    aafi_seq_result_t res;
    aafi_piosim_config_t pio_cfg;
    int arg;

    cfg.delay_min = 1;
    cfg.delay_max = 100;
    cfg.width_min = 1;
    cfg.width_max = 20;
    cfg.shots = 1;
    cfg.trigger_cycle = 100;
    cfg.program = aafi_pio_program;
    cfg.program_len = AAFI_PIO_PROGRAM_LEN;
    cfg.program_origin = AAFI_PIO_PROGRAM_ORIGIN;
    cfg.crowbar_pin = 1;
    cfg.trigger_pin = 0;

    for (arg = 0; arg < argc; arg++) {
        if (strcmp(argv[arg], "--delay-min") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.delay_min) != 0) return 1;
        } else if (strcmp(argv[arg], "--delay-max") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.delay_max) != 0) return 1;
        } else if (strcmp(argv[arg], "--width-min") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.width_min) != 0) return 1;
        } else if (strcmp(argv[arg], "--width-max") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.width_max) != 0) return 1;
        } else if (strcmp(argv[arg], "--trigger") == 0 && arg + 1 < argc) {
            int t;
            if (parse_int(argv[++arg], &t) != 0) return 1;
            cfg.trigger_cycle = (uint64_t)t;
        } else if (strcmp(argv[arg], "--shots") == 0 && arg + 1 < argc) {
            if (parse_int(argv[++arg], &cfg.shots) != 0) return 1;
        } else {
            fprintf(stderr, "sweep: unknown option %s\n", argv[arg]);
            return 1;
        }
    }

    memset(&pio_cfg, 0, sizeof(pio_cfg));
    pio_cfg.in_base = 0;
    pio_cfg.set_base = 1;
    pio_cfg.set_count = 1;
    pio_cfg.out_base = 0;
    pio_cfg.out_count = 32;
    pio_cfg.jmp_pin = 0;
    cfg.pio_cfg = pio_cfg;

    if (aafi_seq_run(&cfg, &res) != 0) {
        fprintf(stderr, "sweep: failed\n");
        return 1;
    }
    printf("points=%d no-effect=%d crash=%d bypass=%d error=%d\n",
           res.n_points, res.n_no_effect, res.n_crash, res.n_bypass,
           res.n_error);
    /* Print the bypass window as contiguous delay runs per width. */
    {
        int w, d;
        for (w = cfg.width_min; w <= cfg.width_max; w++) {
            int run_start = -1, run_end = -1;
            for (d = cfg.delay_min; d <= cfg.delay_max; d++) {
                int idx = (d - cfg.delay_min) *
                              (cfg.width_max - cfg.width_min + 1) +
                          (w - cfg.width_min);
                int is_bypass = res.points[idx].cls == AAFI_SEQ_BYPASS;
                if (is_bypass && run_start < 0) {
                    run_start = d;
                    run_end = d;
                } else if (is_bypass) {
                    run_end = d;
                } else if (run_start >= 0) {
                    printf("bypass: width=%d delay=%d..%d\n", w, run_start,
                           run_end);
                    run_start = -1;
                }
            }
            if (run_start >= 0) {
                printf("bypass: width=%d delay=%d..%d\n", w, run_start,
                       run_end);
            }
        }
    }
    aafi_seq_free(&res);
    return 0;
}

static int cmd_bench(int argc, char **argv)
{
    const char *device = NULL;
    const char *delay_s = NULL, *width_s = NULL;
    aafi_serial_t *s;
    char line[256];
    int arg, delay, width, tries;

    for (arg = 0; arg < argc; arg++) {
        if (strcmp(argv[arg], "--device") == 0 && arg + 1 < argc) {
            device = argv[++arg];
        } else if (strcmp(argv[arg], "ARM") == 0 && arg + 2 < argc) {
            delay_s = argv[++arg];
            width_s = argv[++arg];
        } else {
            fprintf(stderr, "bench: unknown option %s\n", argv[arg]);
            return 1;
        }
    }
    if (device == NULL || delay_s == NULL || width_s == NULL ||
        parse_int(delay_s, &delay) != 0 ||
        parse_int(width_s, &width) != 0) {
        fprintf(stderr, "bench: need --device DEV ARM <delay> <width>\n");
        return 1;
    }
    s = aafi_serial_open(device, 115200);
    if (s == NULL) {
        fprintf(stderr, "bench: cannot open %s\n", device);
        return 1;
    }
    /* The firmware prints a banner on boot; read whatever is there. */
    if (aafi_serial_read_line(s, line, sizeof(line), 2000) > 0) {
        printf("banner: %s\n", line);
    }
    {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "ARM %d %d\n", delay, width);
        if (aafi_serial_write(s, cmd, strlen(cmd)) != 0) {
            fprintf(stderr, "bench: write failed\n");
            aafi_serial_close(s);
            return 1;
        }
    }
    if (aafi_serial_read_line(s, line, sizeof(line), 2000) <= 0) {
        fprintf(stderr, "bench: no ARM reply\n");
        aafi_serial_close(s);
        return 1;
    }
    printf("arm: %s\n", line);
    /* Poll STATUS until done=1, up to ~5 seconds. */
    for (tries = 0; tries < 50; tries++) {
        if (aafi_serial_write(s, "STATUS\n", 7) != 0) {
            break;
        }
        if (aafi_serial_read_line(s, line, sizeof(line), 200) <= 0) {
            continue;
        }
        printf("status: %s\n", line);
        if (strstr(line, "done=1") != NULL) {
            aafi_serial_close(s);
            return 0;
        }
    }
    fprintf(stderr, "bench: shot did not complete\n");
    aafi_serial_close(s);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    if (strcmp(argv[1], "cpa") == 0) {
        return cmd_cpa(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "sweep") == 0) {
        return cmd_sweep(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "bench") == 0) {
        return cmd_bench(argc - 2, argv + 2);
    }
    usage();
    return 1;
}
