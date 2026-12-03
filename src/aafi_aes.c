/* aafi_aes.c — AES-128 encryption, written from the FIPS 197 spec.
 *
 * State is a 4x4 byte array in column-major order: state[4*col + row].
 * All constants below are computed from the AES standard's arithmetic
 * (FIPS 197); no external table is used. The S-box comes from the
 * GF(2^8) inverse plus the affine transform,
 * the round constants are the successive xtime powers, MixColumns uses
 * the spec's polynomial multiplications.
 */
#include "aafi_aes.h"

/* ---- GF(2^8) arithmetic, modulus x^8 + x^4 + x^3 + x + 1 (0x11B) ---- */

static uint8_t aafi_gf_xtime(uint8_t a)
{
    return (uint8_t)((a << 1) ^ ((a & 0x80u) ? 0x1Bu : 0x00u));
}

static uint8_t aafi_gf_mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b != 0) {
        if (b & 1u) {
            r ^= a;
        }
        a = aafi_gf_xtime(a);
        b = (uint8_t)(b >> 1);
    }
    return r;
}

static uint8_t aafi_gf_inverse(uint8_t a)
{
    uint8_t y;
    if (a == 0) {
        return 0;
    }
    for (y = 1; y != 0; y++) {
        if (aafi_gf_mul(a, y) == 1) {
            return y;
        }
    }
    return 0; /* unreachable: every nonzero element has an inverse */
}

static uint8_t aafi_rotl8(uint8_t v, unsigned n)
{
    return (uint8_t)((v << n) | (v >> (8u - n)));
}

/* Build the S-box: inverse in GF(2^8), then the affine transform. */
static void aafi_build_sbox(uint8_t sbox[256])
{
    unsigned i;
    for (i = 0; i < 256; i++) {
        uint8_t inv = aafi_gf_inverse((uint8_t)i);
        uint8_t s = (uint8_t)(inv ^ aafi_rotl8(inv, 1) ^ aafi_rotl8(inv, 2) ^
                              aafi_rotl8(inv, 3) ^ aafi_rotl8(inv, 4) ^ 0x63u);
        sbox[i] = s;
    }
}

/* ---- Key expansion ---- */

static uint32_t aafi_rot_word(uint32_t w)
{
    return (uint32_t)((w << 8) | (w >> 24));
}

static uint32_t aafi_sub_word(const aafi_aes_t *ctx, uint32_t w)
{
    return ((uint32_t)ctx->sbox[(w >> 24) & 0xFFu] << 24) |
           ((uint32_t)ctx->sbox[(w >> 16) & 0xFFu] << 16) |
           ((uint32_t)ctx->sbox[(w >> 8) & 0xFFu] << 8) |
           ((uint32_t)ctx->sbox[w & 0xFFu]);
}

int aafi_aes_init(aafi_aes_t *ctx, const uint8_t key[AAFI_AES_KEY_BYTES])
{
    uint32_t w[44];
    int i, r, c;
    uint8_t rcon = 0x01;

    if (ctx == NULL || key == NULL) {
        return -1;
    }
    aafi_build_sbox(ctx->sbox);

    for (i = 0; i < 4; i++) {
        w[i] = ((uint32_t)key[4 * i] << 24) | ((uint32_t)key[4 * i + 1] << 16) |
               ((uint32_t)key[4 * i + 2] << 8) | ((uint32_t)key[4 * i + 3]);
    }
    for (i = 4; i < 44; i++) {
        uint32_t t = w[i - 1];
        if (i % 4 == 0) {
            t = aafi_sub_word(ctx, aafi_rot_word(t)) ^ ((uint32_t)rcon << 24);
            rcon = aafi_gf_xtime(rcon);
        }
        w[i] = w[i - 4] ^ t;
    }
    for (r = 0; r <= AAFI_AES_ROUNDS; r++) {
        for (c = 0; c < 4; c++) {
            uint32_t word = w[4 * r + c];
            ctx->round_key[r][4 * c + 0] = (uint8_t)(word >> 24);
            ctx->round_key[r][4 * c + 1] = (uint8_t)(word >> 16);
            ctx->round_key[r][4 * c + 2] = (uint8_t)(word >> 8);
            ctx->round_key[r][4 * c + 3] = (uint8_t)word;
        }
    }
    ctx->ready = 1;
    return 0;
}

/* ---- Round functions (state is column-major, state[4*col + row]) ---- */

static void aafi_add_round_key(uint8_t s[16], const uint8_t rk[16])
{
    int i;
    for (i = 0; i < 16; i++) {
        s[i] ^= rk[i];
    }
}

static void aafi_sub_bytes(const aafi_aes_t *ctx, uint8_t s[16])
{
    int i;
    for (i = 0; i < 16; i++) {
        s[i] = ctx->sbox[s[i]];
    }
}

static void aafi_shift_rows(uint8_t s[16])
{
    uint8_t t[16];
    int r, c;
    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            t[4 * c + r] = s[4 * ((c + r) % 4) + r];
        }
    }
    for (r = 0; r < 16; r++) {
        s[r] = t[r];
    }
}

static void aafi_mix_columns(uint8_t s[16])
{
    int c;
    for (c = 0; c < 4; c++) {
        uint8_t a0 = s[4 * c + 0];
        uint8_t a1 = s[4 * c + 1];
        uint8_t a2 = s[4 * c + 2];
        uint8_t a3 = s[4 * c + 3];
        uint8_t x0 = aafi_gf_xtime(a0);
        uint8_t x1 = aafi_gf_xtime(a1);
        uint8_t x2 = aafi_gf_xtime(a2);
        uint8_t x3 = aafi_gf_xtime(a3);
        /* multiply column by [2,3,1,1] / [1,2,3,1] / [1,1,2,3] / [3,1,1,2] */
        s[4 * c + 0] = (uint8_t)(x0 ^ (x1 ^ a1) ^ a2 ^ a3);
        s[4 * c + 1] = (uint8_t)(a0 ^ x1 ^ (x2 ^ a2) ^ a3);
        s[4 * c + 2] = (uint8_t)(a0 ^ a1 ^ x2 ^ (x3 ^ a3));
        s[4 * c + 3] = (uint8_t)((x0 ^ a0) ^ a1 ^ a2 ^ x3);
    }
}

void aafi_aes_encrypt_block(const aafi_aes_t *ctx,
                            const uint8_t in[AAFI_AES_BLOCK_BYTES],
                            uint8_t out[AAFI_AES_BLOCK_BYTES])
{
    uint8_t s[16];
    int round, i;

    for (i = 0; i < 16; i++) {
        s[i] = in[i];
    }
    aafi_add_round_key(s, ctx->round_key[0]);
    for (round = 1; round < AAFI_AES_ROUNDS; round++) {
        aafi_sub_bytes(ctx, s);
        aafi_shift_rows(s);
        aafi_mix_columns(s);
        aafi_add_round_key(s, ctx->round_key[round]);
    }
    aafi_sub_bytes(ctx, s);
    aafi_shift_rows(s);
    aafi_add_round_key(s, ctx->round_key[AAFI_AES_ROUNDS]);
    for (i = 0; i < 16; i++) {
        out[i] = s[i];
    }
}

uint8_t aafi_aes_sbox(const aafi_aes_t *ctx, uint8_t v)
{
    return ctx->sbox[v];
}

int aafi_aes_hamming_weight(uint8_t v)
{
    int n = 0;
    while (v != 0) {
        n += (v & 1u);
        v = (uint8_t)(v >> 1);
    }
    return n;
}
