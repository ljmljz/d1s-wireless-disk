#ifndef AIRDROP_CRYPTO_H
#define AIRDROP_CRYPTO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct airdrop_identity {
    const uint8_t *cert_der;
    size_t cert_len;
    const uint8_t *key_der;
    size_t key_len;
};

int airdrop_crypto_init(const struct airdrop_identity *id);
int airdrop_crypto_random(void *buf, size_t len);
int airdrop_crypto_sha256(const void *data, size_t len, uint8_t out[32]);

#ifdef __cplusplus
}
#endif

#endif
