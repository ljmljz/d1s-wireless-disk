#include "airdrop_crypto.h"

static struct airdrop_identity g_identity;

int airdrop_crypto_init(const struct airdrop_identity *id)
{
    if (!id || !id->cert_der || !id->key_der)
        return -1;
    g_identity = *id;
    return 0;
}

int airdrop_crypto_random(void *buf, size_t len)
{
    if (!buf || !len)
        return -1;
    return -1;
}

int airdrop_crypto_sha256(const void *data, size_t len, uint8_t out[32])
{
    (void)data;
    (void)len;
    (void)out;
    return -1;
}
