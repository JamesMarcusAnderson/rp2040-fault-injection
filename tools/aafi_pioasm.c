/* aafi_pioasm.c — from-scratch PIO assembler for the RP2040.
 *
 * Reads a small subset of PIO assembly and emits a C header holding the
 * 16-bit instruction words. The encoding follows the RP2040 PIO
 * instruction format: bits 15:13 opcode, bits 12:8 delay, bits 7:0
 * operand. Supported instructions: jmp, wait, in, out, push, pull,
 * mov, irq, set, nop. Optional per-instruction delay is written as a
 * trailing [N] (0-31). Directives: .program <name>, .origin <n>.
 * Labels are `name:` at the start of a line (alone, or before an
 * instruction). Comments start with ';'.
 *
 * Usage: aafi_pioasm <input.pio> <output.h>
 * Exit status is 0 on success, 1 on any assembly error.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#define AAFI_ASM_MAX_PROGRAM 32
#define AAFI_ASM_MAX_LABELS 64
#define AAFI_ASM_MAX_LINE 256
#define AAFI_ASM_MAX_TOKENS 8
#define AAFI_ASM_MAX_TOKEN_LEN 48

typedef struct {
    char name[AAFI_ASM_MAX_TOKEN_LEN];
    int address;
} aafi_label_t;

typedef struct {
    aafi_label_t labels[AAFI_ASM_MAX_LABELS];
    int nlabels;
    char program_name[AAFI_ASM_MAX_TOKEN_LEN];
    int origin;
    int length;
    int errors;
    const char *filename;
    int lineno;
} aafi_asm_t;

static void aafi_asm_error(aafi_asm_t *a, const char *msg)
{
    fprintf(stderr, "%s:%d: error: %s\n", a->filename, a->lineno, msg);
    a->errors++;
}

/* ---- text helpers ---- */

static void aafi_trim(char *s)
{
    size_t n = strlen(s);
    size_t i = 0;
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
    while (s[i] != '\0' && isspace((unsigned char)s[i])) {
        i++;
    }
    if (i > 0) {
        memmove(s, s + i, strlen(s + i) + 1);
    }
}

/* Split a line into tokens on whitespace and commas. Returns token count. */
static int aafi_tokenize(char *line, char tokens[][AAFI_ASM_MAX_TOKEN_LEN], int max)
{
    int n = 0;
    char *p = line;
    while (*p != '\0' && n < max) {
        while (*p != '\0' && (isspace((unsigned char)*p) || *p == ',')) {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        size_t len = 0;
        while (*p != '\0' && !isspace((unsigned char)*p) && *p != ',' &&
               len + 1 < AAFI_ASM_MAX_TOKEN_LEN) {
            tokens[n][len++] = *p++;
        }
        tokens[n][len] = '\0';
        n++;
    }
    return n;
}

static int aafi_parse_number(const char *s, long *out)
{
    char *end = NULL;
    long v;
    if (s == NULL || *s == '\0') {
        return -1;
    }
    v = strtol(s, &end, 0);
    if (end == s || *end != '\0') {
        return -1;
    }
    *out = v;
    return 0;
}

/* Extract a trailing [N] delay from a line (mutates the line). */
static int aafi_extract_delay(char *line)
{
    char *open = strrchr(line, '[');
    char *close;
    long v;
    if (open == NULL) {
        return 0;
    }
    close = strchr(open, ']');
    if (close == NULL || close[1] != '\0') {
        return -1;
    }
    *close = '\0';
    if (aafi_parse_number(open + 1, &v) != 0 || v < 0 || v > 31) {
        return -1;
    }
    *open = '\0';
    return (int)v;
}

/* ---- operand tables ---- */

static int aafi_reg_code(const char *s, int is_mov_src)
{
    /* Shared register table for IN source, OUT dest, MOV dest/src. */
    if (strcmp(s, "pins") == 0) return 0;
    if (strcmp(s, "x") == 0) return 1;
    if (strcmp(s, "y") == 0) return 2;
    if (strcmp(s, "null") == 0) return 3;
    if (is_mov_src) {
        if (strcmp(s, "status") == 0) return 4;
        if (strcmp(s, "isr") == 0) return 5;
        if (strcmp(s, "osr") == 0) return 6;
    } else {
        if (strcmp(s, "pindirs") == 0) return 4;
        if (strcmp(s, "pc") == 0) return 5;
        if (strcmp(s, "isr") == 0) return 6;
        if (strcmp(s, "osr") == 0) return 7;
    }
    return -1;
}

static int aafi_jmp_cond(const char *s)
{
    if (strcmp(s, "always") == 0) return 0;
    if (strcmp(s, "!x") == 0) return 1;
    if (strcmp(s, "x--") == 0) return 2;
    if (strcmp(s, "!y") == 0) return 3;
    if (strcmp(s, "y--") == 0) return 4;
    if (strcmp(s, "x!=y") == 0) return 5;
    if (strcmp(s, "pin") == 0) return 6;
    if (strcmp(s, "!osre") == 0) return 7;
    return -1;
}

static int aafi_find_label(aafi_asm_t *a, const char *name)
{
    int i;
    for (i = 0; i < a->nlabels; i++) {
        if (strcmp(a->labels[i].name, name) == 0) {
            return a->labels[i].address;
        }
    }
    return -1;
}

static void aafi_add_label(aafi_asm_t *a, const char *name, int address)
{
    if (a->nlabels >= AAFI_ASM_MAX_LABELS) {
        aafi_asm_error(a, "too many labels");
        return;
    }
    if (aafi_find_label(a, name) >= 0) {
        aafi_asm_error(a, "duplicate label");
        return;
    }
    snprintf(a->labels[a->nlabels].name, AAFI_ASM_MAX_TOKEN_LEN, "%s", name);
    a->labels[a->nlabels].address = address;
    a->nlabels++;
}

/* ---- one instruction, assembled in pass 2 ---- */

static uint16_t aafi_assemble_instr(aafi_asm_t *a, char tokens[][AAFI_ASM_MAX_TOKEN_LEN],
                                    int ntok, int delay)
{
    long v;
    uint16_t word = 0;

    if (ntok == 0) {
        return 0;
    }

    if (strcmp(tokens[0], "nop") == 0) {
        if (ntok != 1) {
            aafi_asm_error(a, "nop takes no operands");
            return 0;
        }
        /* nop is mov y, y */
        return (uint16_t)(0xA000u | ((uint16_t)delay << 8) | 0x0042u);
    }

    if (strcmp(tokens[0], "jmp") == 0) {
        int cond;
        const char *target;
        if (ntok == 2) {
            /* `jmp <target>` is shorthand for `jmp always, <target>` */
            cond = 0;
            target = tokens[1];
        } else if (ntok == 3) {
            cond = aafi_jmp_cond(tokens[1]);
            if (cond < 0) {
                aafi_asm_error(a, "unknown jmp condition");
                return 0;
            }
            target = tokens[2];
        } else {
            aafi_asm_error(a, "jmp needs a condition and a target");
            return 0;
        }
        if (aafi_parse_number(target, &v) == 0) {
            if (v < 0 || v > 31) {
                aafi_asm_error(a, "jmp target out of range");
                return 0;
            }
        } else {
            v = aafi_find_label(a, target);
            if (v < 0) {
                aafi_asm_error(a, "unknown label in jmp");
                return 0;
            }
        }
        word = (uint16_t)(0x0000u | ((uint16_t)delay << 8) |
                          ((uint16_t)cond << 5) | (uint16_t)v);
        return word;
    }

    if (strcmp(tokens[0], "wait") == 0) {
        int src;
        if (ntok != 4) {
            aafi_asm_error(a, "wait needs polarity, source and index");
            return 0;
        }
        if (aafi_parse_number(tokens[1], &v) != 0 || (v != 0 && v != 1)) {
            aafi_asm_error(a, "wait polarity must be 0 or 1");
            return 0;
        }
        if (strcmp(tokens[2], "gpio") == 0) src = 0;
        else if (strcmp(tokens[2], "pin") == 0) src = 1;
        else if (strcmp(tokens[2], "irq") == 0) src = 2;
        else {
            aafi_asm_error(a, "wait source must be gpio, pin or irq");
            return 0;
        }
        if (aafi_parse_number(tokens[3], &v) != 0 || v < 0 || v > 31) {
            aafi_asm_error(a, "wait index out of range");
            return 0;
        }
        word = (uint16_t)(0x2000u | ((uint16_t)delay << 8) |
                          ((uint16_t)(strcmp(tokens[1], "1") == 0 ? 1 : 0) << 7) |
                          ((uint16_t)src << 5) | (uint16_t)v);
        return word;
    }

    if (strcmp(tokens[0], "in") == 0 || strcmp(tokens[0], "out") == 0) {
        int is_out = (strcmp(tokens[0], "out") == 0);
        int reg;
        if (ntok != 3) {
            aafi_asm_error(a, "in/out need a register and a bit count");
            return 0;
        }
        reg = aafi_reg_code(tokens[1], !is_out);
        if (reg < 0) {
            aafi_asm_error(a, "unknown in/out register");
            return 0;
        }
        if (aafi_parse_number(tokens[2], &v) != 0 || v < 1 || v > 32) {
            aafi_asm_error(a, "in/out bit count must be 1..32");
            return 0;
        }
        word = (uint16_t)(((is_out ? 0x6000u : 0x4000u)) |
                          ((uint16_t)delay << 8) |
                          ((uint16_t)reg << 5) | (uint16_t)(v & 31));
        return word;
    }

    if (strcmp(tokens[0], "push") == 0 || strcmp(tokens[0], "pull") == 0) {
        int is_pull = (strcmp(tokens[0], "pull") == 0);
        int block = 0, flag = 0, i;
        for (i = 1; i < ntok; i++) {
            if (strcmp(tokens[i], "block") == 0) block = 1;
            else if (strcmp(tokens[i], "iffull") == 0 && !is_pull) flag = 1;
            else if (strcmp(tokens[i], "ifempty") == 0 && is_pull) flag = 1;
            else {
                aafi_asm_error(a, "unknown push/pull flag");
                return 0;
            }
        }
        word = (uint16_t)(0x8000u | ((uint16_t)delay << 8) |
                          ((uint16_t)(is_pull ? 1 : 0) << 7) |
                          ((uint16_t)block << 6) | ((uint16_t)flag << 5));
        return word;
    }

    if (strcmp(tokens[0], "mov") == 0) {
        int dst, src, op = 0;
        const char *src_tok;
        if (ntok != 3 && ntok != 4) {
            aafi_asm_error(a, "mov needs a destination and a source");
            return 0;
        }
        dst = aafi_reg_code(tokens[1], 0);
        if (dst < 0 || dst == 3) {
            /* mov to null is allowed (dest code 3); keep it */
        }
        if (dst < 0) {
            aafi_asm_error(a, "unknown mov destination");
            return 0;
        }
        if (ntok == 4) {
            if (strcmp(tokens[2], "!") == 0) op = 1;
            else if (strcmp(tokens[2], "::") == 0) op = 2;
            else {
                aafi_asm_error(a, "mov operator must be ! or ::");
                return 0;
            }
            src_tok = tokens[3];
        } else {
            src_tok = tokens[2];
            if (src_tok[0] == '!') {
                op = 1;
                src_tok++;
            } else if (src_tok[0] == ':' && src_tok[1] == ':') {
                op = 2;
                src_tok += 2;
            }
        }
        src = aafi_reg_code(src_tok, 1);
        if (src < 0) {
            aafi_asm_error(a, "unknown mov source");
            return 0;
        }
        word = (uint16_t)(0xA000u | ((uint16_t)delay << 8) |
                          ((uint16_t)dst << 5) | ((uint16_t)op << 3) |
                          (uint16_t)src);
        return word;
    }

    if (strcmp(tokens[0], "irq") == 0) {
        int clear = 0, wait = 0, i, idx = -1;
        for (i = 1; i < ntok; i++) {
            if (strcmp(tokens[i], "clear") == 0) clear = 1;
            else if (strcmp(tokens[i], "wait") == 0) wait = 1;
            else if (strcmp(tokens[i], "set") == 0) { /* default, no-op */ }
            else if (aafi_parse_number(tokens[i], &v) == 0) idx = (int)v;
            else {
                aafi_asm_error(a, "unknown irq operand");
                return 0;
            }
        }
        if (idx < 0 || idx > 7) {
            aafi_asm_error(a, "irq index must be 0..7");
            return 0;
        }
        word = (uint16_t)(0xC000u | ((uint16_t)delay << 8) |
                          ((uint16_t)clear << 7) | ((uint16_t)wait << 6) |
                          (uint16_t)idx);
        return word;
    }

    if (strcmp(tokens[0], "set") == 0) {
        int dst;
        if (ntok != 3) {
            aafi_asm_error(a, "set needs a destination and a value");
            return 0;
        }
        dst = aafi_reg_code(tokens[1], 0);
        if (dst < 0 || dst > 4) {
            aafi_asm_error(a, "set destination must be pins, x, y, null or pindirs");
            return 0;
        }
        if (aafi_parse_number(tokens[2], &v) != 0 || v < 0 || v > 31) {
            aafi_asm_error(a, "set value must be 0..31");
            return 0;
        }
        word = (uint16_t)(0xE000u | ((uint16_t)delay << 8) |
                          ((uint16_t)dst << 5) | (uint16_t)v);
        return word;
    }

    aafi_asm_error(a, "unknown instruction");
    return 0;
}

/* ---- line handling ---- */

/* Strip a leading "label:" from a token list; returns tokens consumed. */
static int aafi_strip_label(aafi_asm_t *a, char tokens[][AAFI_ASM_MAX_TOKEN_LEN],
                            int ntok, int address, int record)
{
    size_t len;
    if (ntok == 0) {
        return 0;
    }
    len = strlen(tokens[0]);
    if (len > 1 && tokens[0][len - 1] == ':') {
        if (record) {
            char name[AAFI_ASM_MAX_TOKEN_LEN];
            size_t copy = len - 1;
            if (copy >= AAFI_ASM_MAX_TOKEN_LEN) {
                copy = AAFI_ASM_MAX_TOKEN_LEN - 1;
            }
            memcpy(name, tokens[0], copy);
            name[copy] = '\0';
            aafi_add_label(a, name, address);
        }
        return 1;
    }
    return 0;
}

static int aafi_process_file(aafi_asm_t *a, FILE *in, int record, uint16_t *out)
{
    char line[AAFI_ASM_MAX_LINE];
    int address = 0;
    a->lineno = 0;
    while (fgets(line, sizeof(line), in) != NULL) {
        char tokens[AAFI_ASM_MAX_TOKENS][AAFI_ASM_MAX_TOKEN_LEN];
        int ntok, delay, used;
        char *semi;
        a->lineno++;
        semi = strchr(line, ';');
        if (semi != NULL) {
            *semi = '\0';
        }
        aafi_trim(line);
        if (line[0] == '\0') {
            continue;
        }
        delay = aafi_extract_delay(line);
        if (delay < 0) {
            aafi_asm_error(a, "bad [delay] suffix");
            continue;
        }
        aafi_trim(line);
        if (line[0] == '\0') {
            continue;
        }
        ntok = aafi_tokenize(line, tokens, AAFI_ASM_MAX_TOKENS);
        if (ntok == 0) {
            continue;
        }
        if (tokens[0][0] == '.') {
            long v;
            if (strcmp(tokens[0], ".program") == 0) {
                if (ntok != 2) {
                    aafi_asm_error(a, ".program needs a name");
                    continue;
                }
                strncpy(a->program_name, tokens[1], AAFI_ASM_MAX_TOKEN_LEN - 1);
                a->program_name[AAFI_ASM_MAX_TOKEN_LEN - 1] = '\0';
            } else if (strcmp(tokens[0], ".origin") == 0) {
                if (ntok != 2 || aafi_parse_number(tokens[1], &v) != 0 ||
                    v < 0 || v > 31) {
                    aafi_asm_error(a, ".origin needs a value 0..31");
                    continue;
                }
                a->origin = (int)v;
            } else {
                aafi_asm_error(a, "unknown directive");
            }
            continue;
        }
        used = aafi_strip_label(a, tokens, ntok, a->origin + address, record);
        ntok -= used;
        if (ntok == 0) {
            continue;
        }
        if (address >= AAFI_ASM_MAX_PROGRAM) {
            aafi_asm_error(a, "program exceeds 32 instructions");
            continue;
        }
        if (!record) {
            out[address] = aafi_assemble_instr(a, tokens + used, ntok, delay);
        }
        address++;
    }
    a->length = address;
    return a->errors;
}

int main(int argc, char **argv)
{
    aafi_asm_t asm_state;
    FILE *in, *out;
    uint16_t words[AAFI_ASM_MAX_PROGRAM];
    int i;

    if (argc != 3) {
        fprintf(stderr, "usage: %s <input.pio> <output.h>\n", argv[0]);
        return 1;
    }
    memset(&asm_state, 0, sizeof(asm_state));
    asm_state.filename = argv[1];
    strcpy(asm_state.program_name, "aafi_pio");

    in = fopen(argv[1], "r");
    if (in == NULL) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    /* Pass 1: collect labels and length. */
    if (aafi_process_file(&asm_state, in, 1, NULL) != 0) {
        fclose(in);
        return 1;
    }
    rewind(in);
    asm_state.errors = 0;
    /* Pass 2: emit words. */
    if (aafi_process_file(&asm_state, in, 0, words) != 0) {
        fclose(in);
        return 1;
    }
    fclose(in);

    if (asm_state.origin + asm_state.length > AAFI_ASM_MAX_PROGRAM) {
        fprintf(stderr, "%s: error: program overflows the 32-word instruction memory\n",
                argv[1]);
        return 1;
    }

    out = fopen(argv[2], "w");
    if (out == NULL) {
        fprintf(stderr, "cannot open %s for writing\n", argv[2]);
        return 1;
    }
    fprintf(out, "/* Generated by aafi_pioasm from %s - do not edit by hand. */\n",
            argv[1]);
    fprintf(out, "#ifndef AAFI_PIO_PROGRAM_H\n");
    fprintf(out, "#define AAFI_PIO_PROGRAM_H\n\n");
    fprintf(out, "#include <stdint.h>\n\n");
    fprintf(out, "#define AAFI_PIO_PROGRAM_LEN %d\n", asm_state.length);
    fprintf(out, "#define AAFI_PIO_PROGRAM_ORIGIN %d\n\n", asm_state.origin);
    fprintf(out, "static const uint16_t aafi_pio_program[AAFI_PIO_PROGRAM_LEN] = {\n");
    for (i = 0; i < asm_state.length; i++) {
        fprintf(out, "    0x%04x,%s\n", words[i],
                (i == asm_state.length - 1) ? "" : "");
    }
    fprintf(out, "};\n\n");
    fprintf(out, "#endif /* AAFI_PIO_PROGRAM_H */\n");
    fclose(out);

    printf("assembled %s: %d instructions, origin %d\n",
           asm_state.program_name, asm_state.length, asm_state.origin);
    return 0;
}
