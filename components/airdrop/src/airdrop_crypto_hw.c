#include "airdrop_crypto_hw.h"

#include <stdio.h>
#include <string.h>

#ifdef CONFIG_DRIVERS_CE

#include <rtthread.h>
#include <sunxi_hal_ce.h>
/* ce_reg.h CE_AES_MODE_CTR (private to hal/source/ce) */
#define CE_AES_MODE_CTR_VAL 2u

#define CE_AES_BUF_SIZE 16384u

static __attribute__((aligned(64))) uint8_t ce_src_buf[CE_AES_BUF_SIZE];
static __attribute__((aligned(64))) uint8_t ce_dst_buf[CE_AES_BUF_SIZE];
static __attribute__((aligned(64))) uint8_t ce_key_buf[32];
static __attribute__((aligned(64))) uint8_t ce_iv_buf[16];
static __attribute__((aligned(64))) uint8_t ce_iv_next_buf[16];
static __attribute__((aligned(64))) crypto_aes_req_ctx_t ce_req;
static rt_mutex_t ce_mu;
/* 0 = untested, 1 = ready, -1 = unavailable/disabled after failure */
static int ce_state;

static int ce_run_locked(const uint8_t key[16], const uint8_t ctr[16],
                         const uint8_t *in, uint8_t *out, size_t len)
{
    if (!out || !in || len == 0 || (len & 15u) || len > CE_AES_BUF_SIZE)
        return -1;
    memcpy(ce_key_buf, key, 16);
    memcpy(ce_iv_buf, ctr, 16);
    memset(ce_iv_next_buf, 0, 16);
    /* The CE driver only requires a 4-byte aligned source and performs a
     * cache writeback (not invalidate) on it, so pass the caller's buffer
     * directly when aligned.  The destination stays in an aligned bounce
     * buffer because CE invalidates its lines without writeback. */
    uint8_t *ce_src_ptr = ce_src_buf;
    if (((uintptr_t)in & 3u) == 0) {
        ce_src_ptr = (uint8_t *)in;
    } else {
        memcpy(ce_src_buf, in, len);
    }
    memset(&ce_req, 0, sizeof(ce_req));
    ce_req.src_buffer = ce_src_ptr;
    ce_req.src_length = (uint32_t)len;
    ce_req.dst_buffer = ce_dst_buf;
    ce_req.dst_length = (uint32_t)len;
    ce_req.iv = ce_iv_buf;
    ce_req.iv_next = ce_iv_next_buf;
    ce_req.key = ce_key_buf;
    ce_req.key_length = 16; /* bytes (AES_KEYSIZE_16 in hal ce) */
    ce_req.dir = 0; /* encrypt; CTR direction is symmetric */
    ce_req.mode = CE_AES_MODE_CTR_VAL;
    ce_req.bitwidth = 0;
    int rc = do_aes_crypto(&ce_req);
    if (rc != 0) {
        printf("[ce] do_aes_crypto rc=%d\n", rc);
        return -1;
    }
    memcpy(out, ce_dst_buf, len);
    return 0;
}

static int ce_selftest_locked(void)
{
    static const uint8_t key[16] = {
        0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,
        0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c };
    static const uint8_t ctr[16] = {
        0xf0,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,
        0xf8,0xf9,0xfa,0xfb,0xfc,0xfd,0xfe,0xff };
    static const uint8_t pt[32] = {
        0x6b,0xc1,0xbe,0xe2,0x2e,0x40,0x9f,0x96,
        0xe9,0x3d,0x7e,0x11,0x73,0x93,0x17,0x2a,
        0xae,0x2d,0x8a,0x57,0x1e,0x03,0xac,0x9c,
        0x9e,0xb7,0x6f,0xac,0x45,0xaf,0x8e,0x51 };
    static const uint8_t expect[32] = {
        0x87,0x4d,0x61,0x91,0xb6,0x20,0xe3,0x26,
        0x1b,0xef,0x68,0x64,0x99,0x0d,0xb6,0xce,
        0x98,0x06,0xf6,0x6b,0x79,0x70,0xfd,0xff,
        0x86,0x17,0x18,0x7b,0xb9,0xff,0xfd,0xff };
    uint8_t out[32];
    if (ce_run_locked(key, ctr, pt, out, sizeof(out)) != 0) {
        printf("[ce] AES-CTR selftest run failed\n");
        return -1;
    }
    if (memcmp(out, expect, sizeof(out)) != 0) {
        printf("[ce] AES-CTR selftest mismatch got=");
        for (unsigned i = 0; i < 16; i++)
            printf("%02x", out[i]);
        printf(" want=874d6191b620e3261bef6864990db6ce\n");
        return -1;
    }
    return 0;
}

int airdrop_ce_available(void)
{
    if (!ce_mu)
        ce_mu = rt_mutex_create("cemu", RT_IPC_FLAG_FIFO);
    if (!ce_mu)
        return 0;
    rt_mutex_take(ce_mu, RT_WAITING_FOREVER);
    if (ce_state == 0) {
        if (sunxi_ce_init() != 0) {
            printf("[ce] sunxi_ce_init failed\n");
            ce_state = -1;
        } else if (ce_selftest_locked() != 0) {
            ce_state = -1;
        } else {
            ce_state = 1;
            printf("[ce] AES-128-CTR ready\n");
        }
    }
    int ok = ce_state == 1;
    rt_mutex_release(ce_mu);
    return ok;
}

int airdrop_ce_aes_ctr128(const uint8_t key[16], const uint8_t ctr[16],
                          const uint8_t *in, uint8_t *out, size_t len)
{
    if (!airdrop_ce_available())
        return -1;
    rt_mutex_take(ce_mu, RT_WAITING_FOREVER);
    int rc = ce_state == 1 ? ce_run_locked(key, ctr, in, out, len) : -1;
    if (rc != 0) {
        printf("[ce] AES-CTR operation failed, disabling offload\n");
        ce_state = -1;
    }
    rt_mutex_release(ce_mu);
    return rc;
}

/* Split AES-CTR for decrypt: start the engine, run GHASH on the ciphertext
 * while the engine is busy, then finish and copy out.  Only one split
 * operation may be in flight (protected by ce_mu). */
static void *ce_pending_handle;
static uint8_t *ce_pending_out;
static size_t ce_pending_len;
static int ce_pending_active;

int airdrop_ce_aes_ctr128_begin(const uint8_t key[16], const uint8_t ctr[16],
                                const uint8_t *in, uint8_t *out, size_t len)
{
    if (!out || !in || len == 0 || (len & 15u) || len > CE_AES_BUF_SIZE)
        return -1;
    if (!airdrop_ce_available())
        return -1;
    rt_mutex_take(ce_mu, RT_WAITING_FOREVER);
    if (ce_state != 1 || ce_pending_active) {
        rt_mutex_release(ce_mu);
        return -1;
    }
    memcpy(ce_key_buf, key, 16);
    memcpy(ce_iv_buf, ctr, 16);
    memset(ce_iv_next_buf, 0, 16);
    uint8_t *ce_src_ptr = ce_src_buf;
    if (((uintptr_t)in & 3u) == 0) {
        ce_src_ptr = (uint8_t *)in;
    } else {
        memcpy(ce_src_buf, in, len);
    }
    memset(&ce_req, 0, sizeof(ce_req));
    ce_req.src_buffer = ce_src_ptr;
    ce_req.src_length = (uint32_t)len;
    ce_req.dst_buffer = ce_dst_buf;
    ce_req.dst_length = (uint32_t)len;
    ce_req.iv = ce_iv_buf;
    ce_req.iv_next = ce_iv_next_buf;
    ce_req.key = ce_key_buf;
    ce_req.key_length = 16; /* bytes (AES_KEYSIZE_16 in hal ce) */
    ce_req.dir = 0; /* encrypt; CTR direction is symmetric */
    ce_req.mode = CE_AES_MODE_CTR_VAL;
    ce_req.bitwidth = 0;
    void *handle = NULL;
    int rc = do_aes_crypto_start(&ce_req, &handle);
    if (rc != 0 || !handle) {
        printf("[ce] do_aes_crypto_start rc=%d\n", rc);
        ce_state = -1;
        rt_mutex_release(ce_mu);
        return -1;
    }
    ce_pending_handle = handle;
    ce_pending_out = out;
    ce_pending_len = len;
    ce_pending_active = 1;
    return 0;
}

int airdrop_ce_aes_ctr128_finish(void)
{
    if (!ce_pending_active || !ce_pending_handle) {
        return -1;
    }
    int rc = do_aes_crypto_finish(ce_pending_handle, &ce_req);
    uint8_t *out = ce_pending_out;
    size_t len = ce_pending_len;
    ce_pending_active = 0;
    ce_pending_handle = NULL;
    ce_pending_out = NULL;
    ce_pending_len = 0;
    if (rc != 0) {
        printf("[ce] do_aes_crypto_finish rc=%d, disabling offload\n", rc);
        ce_state = -1;
    } else {
        memcpy(out, ce_dst_buf, len);
    }
    rt_mutex_release(ce_mu);
    return rc;
}

#else /* !CONFIG_DRIVERS_CE */

int airdrop_ce_available(void) { return 0; }
int airdrop_ce_aes_ctr128(const uint8_t key[16], const uint8_t ctr[16],
                          const uint8_t *in, uint8_t *out, size_t len)
{
    (void)key; (void)ctr; (void)in; (void)out; (void)len;
    return -1;
}

int airdrop_ce_aes_ctr128_begin(const uint8_t key[16], const uint8_t ctr[16],
                                const uint8_t *in, uint8_t *out, size_t len)
{
    (void)key; (void)ctr; (void)in; (void)out; (void)len;
    return -1;
}

int airdrop_ce_aes_ctr128_finish(void)
{
    return -1;
}

#endif
