#ifndef AIRDROP_CRYPTO_HW_H
#define AIRDROP_CRYPTO_HW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Allwinner Crypto Engine AES-128-CTR offload for mbedTLS GCM.
 * Returns 0 on success, -1 if the engine is unavailable/failed (caller must
 * fall back to software).  len must be a non-zero multiple of 16 and <= 16384.
 * ctr is the 16-byte big-endian initial counter block for the first block. */
int airdrop_ce_aes_ctr128(const uint8_t key[16], const uint8_t ctr[16],
                          const uint8_t *in, uint8_t *out, size_t len);

/* Split start/finish variant: begin() starts CE AES-CTR and returns while the
 * engine runs; finish() waits for completion and copies the plaintext to the
 * original out buffer.  Must be paired, not nested, single flight only.
 * begin_direct() is the encrypt-path variant that lets CE DMA write straight
 * into an aligned caller output buffer (64-byte aligned, length multiple of
 * 64, in-place or disjoint) when the direct-out selftest passed; otherwise it
 * transparently falls back to the bounce copy. */
int airdrop_ce_aes_ctr128_begin(const uint8_t key[16], const uint8_t ctr[16],
                                const uint8_t *in, uint8_t *out, size_t len);
int airdrop_ce_aes_ctr128_begin_direct(const uint8_t key[16],
                                       const uint8_t ctr[16],
                                       const uint8_t *in, uint8_t *out,
                                       size_t len);
int airdrop_ce_aes_ctr128_finish(void);

/* One-time availability probe (runs a fixed AES-CTR known-answer test). */
int airdrop_ce_available(void);

#ifdef __cplusplus
}
#endif

#endif
