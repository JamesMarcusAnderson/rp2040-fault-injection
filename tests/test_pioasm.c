/* test_pioasm.c — the PIO assembler against hand-computed encodings.
 *
 * Every encoding here is computed by hand from the RP2040 PIO
 * instruction format (opcode in bits 15:13, delay in bits 12:8),
 * independently of the assembler — so the test is a real check, not
 * the assembler agreeing with itself. The real glitch program's 11
 * words are checked against the values verified by hand earlier.
 */
#include "aafi_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>

#ifndef AAFI_PIOASM_BIN
#define AAFI_PIOASM_BIN "bin/aafi_pioasm"
#endif

/* Run the assembler on a snippet; return its exit code. */
static int run_asm(const char *pio_path, const char *h_path)
{
    char cmd[512];
    int rc;
    snprintf(cmd, sizeof(cmd), "%s %s %s", AAFI_PIOASM_BIN, pio_path,
             h_path);
    rc = system(cmd);
    if (rc == -1) {
        return -1;
    }
    return WEXITSTATUS(rc);
}

/* Write a .pio snippet and assemble it. Returns the exit code. */
static int assemble_snippet(const char *text, const char *tag)
{
    char pio_path[128], h_path[128];
    FILE *f;
    snprintf(pio_path, sizeof(pio_path), "build/test-%s.pio", tag);
    snprintf(h_path, sizeof(h_path), "build/test-%s.h", tag);
    f = fopen(pio_path, "w");
    if (f == NULL) {
        return -1;
    }
    fprintf(f, ".program %s\n%s", tag, text);
    fclose(f);
    return run_asm(pio_path, h_path);
}

/* Read the words out of a generated header. Returns the count. */
static int read_words(const char *tag, uint16_t *words, int max_words)
{
    char h_path[128], line[256];
    FILE *f;
    int n = 0;
    snprintf(h_path, sizeof(h_path), "build/test-%s.h", tag);
    f = fopen(h_path, "r");
    if (f == NULL) {
        return -1;
    }
    while (fgets(line, sizeof(line), f) != NULL && n < max_words) {
        char *p = strstr(line, "0x");
        if (p != NULL) {
            words[n++] = (uint16_t)strtol(p, NULL, 16);
        }
    }
    fclose(f);
    return n;
}

static void check_one(const char *text, const char *tag, uint16_t want)
{
    uint16_t words[8];
    int rc = assemble_snippet(text, tag);
    AAFI_CHECK_MSG(rc == 0, "assemble %s failed (rc=%d)", tag, rc);
    if (rc == 0) {
        int n = read_words(tag, words, 8);
        AAFI_CHECK_MSG(n == 1, "%s: expected 1 word, got %d", tag, n);
        if (n == 1) {
            AAFI_CHECK_MSG(words[0] == want,
                           "%s: got 0x%04x, want 0x%04x", tag, words[0],
                           want);
        }
    }
}

int main(void)
{
    uint16_t words[32];
    int n;

    /* One instruction at a time, hand-computed encodings. */
    check_one("    set pins, 1\n", "setpins1", 0xE001);
    check_one("    set pins, 0\n", "setpins0", 0xE000);
    check_one("    set y, 5\n", "sety5", 0xE045);
    check_one("    set pindirs, 1\n", "setpindirs1", 0xE081);
    check_one("    nop\n", "nop", 0xA042);
    check_one("    mov y, y\n", "movy", 0xA042);
    check_one("    mov x, osr\n", "movxosr", 0xA026);
    check_one("    mov y, osr\n", "movyosr", 0xA046);
    check_one("    jmp x--, 5\n", "jmpx", 0x0045);
    check_one("    jmp 0\n", "jmp0", 0x0000);
    check_one("    jmp !x, 7\n", "jmpnotx", 0x0027);
    check_one("    wait 1 pin 0\n", "waitpin", 0x20A0);
    check_one("    wait 0 gpio 3\n", "waitgpio", 0x2003);
    check_one("    pull block\n", "pullblock", 0x80C0);
    check_one("    push block\n", "pushblock", 0x8040);
    check_one("    in pins, 1\n", "inpins", 0x4001);
    check_one("    out pins, 1\n", "outpins", 0x6001);
    check_one("    irq 0\n", "irq0", 0xC000);
    check_one("    set pins, 1 [3]\n", "setdelay", 0xE301);

    /* Labels: backward and forward. */
    {
        int rc = assemble_snippet("top:\n    jmp top\n", "labelback");
        AAFI_CHECK(rc == 0);
        if (rc == 0) {
            n = read_words("labelback", words, 32);
            AAFI_CHECK(n == 1 && words[0] == 0x0000);
        }
    }
    {
        int rc = assemble_snippet("    jmp end\n    nop\nend:\n    nop\n",
                                  "labelfwd");
        AAFI_CHECK(rc == 0);
        if (rc == 0) {
            n = read_words("labelfwd", words, 32);
            AAFI_CHECK(n == 3);
            if (n == 3) {
                AAFI_CHECK(words[0] == 0x0002);
                AAFI_CHECK(words[1] == 0xA042);
                AAFI_CHECK(words[2] == 0xA042);
            }
        }
    }

    /* The real glitch program: all 11 words, hand-verified. */
    {
        static const uint16_t want[11] = {0x80c0, 0xa026, 0x80c0, 0xa046,
                                          0x20a0, 0x0045, 0xe001, 0x0087,
                                          0xe000, 0xc000, 0x0000};
        int rc = run_asm("pio/aafi_glitch.pio", "build/test-glitch.h");
        int i;
        AAFI_CHECK(rc == 0);
        if (rc == 0) {
            n = read_words("glitch", words, 32);
            AAFI_CHECK_MSG(n == 11, "glitch program: %d words", n);
            if (n == 11) {
                for (i = 0; i < 11; i++) {
                    AAFI_CHECK_MSG(words[i] == want[i],
                                   "glitch word %d: got 0x%04x, want 0x%04x",
                                   i, words[i], want[i]);
                }
            }
        }
    }

    /* Error cases must fail. */
    AAFI_CHECK(assemble_snippet("    frobnicate pins, 1\n", "badins") != 0);
    AAFI_CHECK(assemble_snippet("    jmp nowhere\n", "badlabel") != 0);
    AAFI_CHECK(assemble_snippet("dup:\n    nop\ndup:\n    nop\n",
                                "duplabel") != 0);
    AAFI_CHECK(assemble_snippet("    set banana, 1\n", "badreg") != 0);

    return aafi_test_finish("test_pioasm");
}
