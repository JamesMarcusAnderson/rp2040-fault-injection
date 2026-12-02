/* aafi_aes.h — AES-128 block encryption, written from the FIPS 197 spec.
 *
 * Part of the AutistAudit fault-injection engine (aafi). Encryption only:
 * the trace simulator needs a real cipher to leak from, and the test
 * harness needs known-answer vectors to prove the cipher is correct.
 * The S-box is computed at init from GF(2^8) arithmetic, not pasted in
 * as a table, so there is no copied constant data anywhere in this file.
 */
#ifndef AAFI_AES_H
#define AAFI_AES_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AAFI_AES_BLOCK_BYTES 16
#define AAFI_AES_KEY_BYTES 16
#define AAFI_AES_ROUNDS 10

/* Opaque AES context: expanded round keys + S-box, built by aafi_aes_init. */
typedef struct {
    uint8_t round_key[11][AAFI_AES_BLOCK_BYTES];
    uint8_t sbox[256];
    int ready;
} aafi_aes_t;

/* Build the S-box and expand the key. Returns 0 on success, -1 on bad args. */
int aafi_aes_init(aafi_aes_t *ctx, const uint8_t key[AAFI_AES_KEY_BYTES]);

/* Encrypt one 16-byte block. ctx must be initialised. */
void aafi_aes_encrypt_block(const aafi_aes_t *ctx,
                            const uint8_t in[AAFI_AES_BLOCK_BYTES],
                            uint8_t out[AAFI_AES_BLOCK_BYTES]);

/* Single S-box lookup, exposed so the CPA engine can build its
 * hypothesis model from the same S-box the simulator leaks. */
uint8_t aafi_aes_sbox(const aafi_aes_t *ctx, uint8_t v);

/* Hamming weight of one byte. */
int aafi_aes_hamming_weight(uint8_t v);

#ifdef __cplusplus
}
#endif

#endif /* AAFI_AES_H */
