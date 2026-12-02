/* test_aes.c — AES-128 against the FIPS 197 test vectors.
 *
 * The S-box is computed from the GF(2^8) inverse plus the affine
 * transform, not pasted from a table — so these vectors are the
 * proof the computation is right, not a copy of the answer.
 */
#include "aafi_test.h"
#include "aafi_aes.h"

#include <string.h>

int main(void)
{
    aafi_aes_t aes;
    uint8_t out[16];
    int i;

    /* FIPS 197 Appendix B: key 000102...0f, pt 00112233...ff. */
    {
        static const uint8_t key[16] = {0x00, 0x01, 0x02, 0x03,
                                        0x04, 0x05, 0x06, 0x07,
                                        0x08, 0x09, 0x0a, 0x0b,
                                        0x0c, 0x0d, 0x0e, 0x0f};
        static const uint8_t pt[16] = {0x00, 0x11, 0x22, 0x33,
                                       0x44, 0x55, 0x66, 0x77,
                                       0x88, 0x99, 0xaa, 0xbb,
                                       0xcc, 0xdd, 0xee, 0xff};
        static const uint8_t ct[16] = {0x69, 0xc4, 0xe0, 0xd8,
                                       0x6a, 0x7b, 0x04, 0x30,
                                       0xd8, 0xcd, 0xb7, 0x80,
                                       0x70, 0xb4, 0xc5, 0x5a};
        AAFI_CHECK(aafi_aes_init(&aes, key) == 0);
        aafi_aes_encrypt_block(&aes, pt, out);
        AAFI_CHECK(memcmp(out, ct, 16) == 0);
    }

    /* FIPS 197 Appendix A.1: all-zero key and plaintext. */
    {
        static const uint8_t key[16] = {0};
        static const uint8_t pt[16] = {0};
        static const uint8_t ct[16] = {0x66, 0xe9, 0x4b, 0xd4,
                                       0xef, 0x8a, 0x2c, 0x3b,
                                       0x88, 0x4c, 0xfa, 0x59,
                                       0xca, 0x34, 0x2b, 0x2e};
        AAFI_CHECK(aafi_aes_init(&aes, key) == 0);
        aafi_aes_encrypt_block(&aes, pt, out);
        AAFI_CHECK(memcmp(out, ct, 16) == 0);
    }

    /* S-box spot checks (FIPS 197, section 5.1.1). */
    AAFI_CHECK(aafi_aes_init(&aes, (const uint8_t[16]){0}) == 0);
    AAFI_CHECK(aafi_aes_sbox(&aes, 0x00) == 0x63);
    AAFI_CHECK(aafi_aes_sbox(&aes, 0x53) == 0xed);
    AAFI_CHECK(aafi_aes_sbox(&aes, 0xff) == 0x16);
    AAFI_CHECK(aafi_aes_sbox(&aes, 0x01) == 0x7c);

    /* The S-box must be a permutation of 0..255. */
    {
        int seen[256];
        memset(seen, 0, sizeof(seen));
        for (i = 0; i < 256; i++) {
            seen[aafi_aes_sbox(&aes, (uint8_t)i)]++;
        }
        for (i = 0; i < 256; i++) {
            AAFI_CHECK(seen[i] == 1);
        }
    }

    /* Hamming weight. */
    AAFI_CHECK(aafi_aes_hamming_weight(0x00) == 0);
    AAFI_CHECK(aafi_aes_hamming_weight(0xff) == 8);
    AAFI_CHECK(aafi_aes_hamming_weight(0x63) == 4);
    AAFI_CHECK(aafi_aes_hamming_weight(0x80) == 1);

    /* Bad arguments are rejected. */
    AAFI_CHECK(aafi_aes_init(NULL, (const uint8_t[16]){0}) != 0);
    AAFI_CHECK(aafi_aes_init(&aes, NULL) != 0);

    return aafi_test_finish("test_aes");
}
