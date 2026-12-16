#include "opendrop_tls.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#ifdef AIRDROP_USE_MBEDTLS
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

struct tls_state {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt ca;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    bool ca_init;
    bool cert_init;
    bool key_init;
};

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
    ssize_t n = send(fd, buf, len, 0);
    if (n < 0)
        return MBEDTLS_ERR_NET_SEND_FAILED;
    return (int)n;
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
    ssize_t n = recv(fd, buf, len, 0);
    if (n < 0)
        return MBEDTLS_ERR_NET_RECV_FAILED;
    return (int)n;
}
#endif

#ifdef _WIN32
static int make_socket(int family) { (void)family; return -1; }
static void close_socket(int fd) { (void)fd; }
#else
static int make_socket(int family)
{
    return socket(family, SOCK_STREAM, 0);
}
static void close_socket(int fd)
{
    if (fd >= 0) {
#if defined(__linux__)
        close(fd);
#else
        extern int lwip_close(int s);
        lwip_close(fd);
#endif
    }
}
#endif

static void mac_to_linklocal(const uint8_t mac[6], struct in6_addr *out)
{
    memset(out, 0, sizeof(*out));
    out->s6_addr[0] = 0xfe;
    out->s6_addr[1] = 0x80;
    out->s6_addr[8] = (uint8_t)(mac[0] ^ 0x02);
    out->s6_addr[9] = mac[1];
    out->s6_addr[10] = mac[2];
    out->s6_addr[11] = 0xff;
    out->s6_addr[12] = 0xfe;
    out->s6_addr[13] = mac[3];
    out->s6_addr[14] = mac[4];
    out->s6_addr[15] = mac[5];
}

#ifdef AIRDROP_USE_MBEDTLS
static void tls_state_free(struct tls_state *st)
{
    if (!st)
        return;
    mbedtls_ssl_free(&st->ssl);
    mbedtls_ssl_config_free(&st->conf);
    if (st->ca_init)
        mbedtls_x509_crt_free(&st->ca);
    if (st->cert_init)
        mbedtls_x509_crt_free(&st->cert);
    if (st->key_init)
        mbedtls_pk_free(&st->key);
    mbedtls_ctr_drbg_free(&st->drbg);
    mbedtls_entropy_free(&st->entropy);
    free(st);
}
#endif

static int tls_connect(void *priv, const uint8_t peer[6], uint16_t port)
{
    struct opendrop_tls_transport *t = priv;
    if (!t || !peer)
        return -1;
    if (t->fd >= 0)
        close_socket(t->fd);
    t->fd = -1;
    t->tls_state = NULL;

#if defined(_WIN32) || !defined(AIRDROP_USE_MBEDTLS)
    if (t->cfg.enable_tls)
        return -1;
#endif

    struct sockaddr_storage ss;
    socklen_t sslen = 0;
    memset(&ss, 0, sizeof(ss));
    bool have_addr = false;
    if (t->cfg.resolve &&
        t->cfg.resolve(t->cfg.resolve_ctx, peer, port, &ss, &sslen) == 0) {
        have_addr = true;
    }
#ifdef _WIN32
    (void)mac_to_linklocal;
    (void)sslen;
    (void)have_addr;
    return -1;
#else
    if (!have_addr) {
        struct sockaddr_in6 a6;
        memset(&a6, 0, sizeof(a6));
        a6.sin6_family = AF_INET6;
        a6.sin6_port = htons(port);
        mac_to_linklocal(peer, &a6.sin6_addr);
        uint32_t scope = t->cfg.scope_id;
        if (!scope && t->cfg.iface_name)
            scope = if_nametoindex(t->cfg.iface_name);
        a6.sin6_scope_id = scope;
        memcpy(&ss, &a6, sizeof(a6));
        sslen = sizeof(a6);
    }

    int fd = make_socket(ss.ss_family ? (int)ss.ss_family : AF_INET6);
    if (fd < 0)
        return -1;
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&ss, sslen) != 0) {
        close_socket(fd);
        return -1;
    }
    t->fd = fd;

#ifdef AIRDROP_USE_MBEDTLS
    if (t->cfg.enable_tls) {
        struct tls_state *st = calloc(1, sizeof(*st));
        if (!st)
            goto fail_tls;
        t->tls_state = st;
        mbedtls_ssl_init(&st->ssl);
        mbedtls_ssl_config_init(&st->conf);
        mbedtls_entropy_init(&st->entropy);
        mbedtls_ctr_drbg_init(&st->drbg);
        const char *pers = "airdrop";
        if (mbedtls_ctr_drbg_seed(&st->drbg, mbedtls_entropy_func,
                                  &st->entropy,
                                  (const unsigned char *)pers,
                                  strlen(pers)) != 0)
            goto fail_tls;
        if (mbedtls_ssl_config_defaults(&st->conf,
                                        MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0)
            goto fail_tls;
        mbedtls_ssl_conf_authmode(&st->conf,
                                  t->cfg.authmode == 2
                                      ? MBEDTLS_SSL_VERIFY_REQUIRED
                                      : t->cfg.authmode == 1
                                            ? MBEDTLS_SSL_VERIFY_OPTIONAL
                                            : MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&st->conf, mbedtls_ctr_drbg_random,
                             &st->drbg);
        if (t->cfg.ca_cert && t->cfg.ca_len) {
            mbedtls_x509_crt_init(&st->ca);
            st->ca_init = true;
            if (mbedtls_x509_crt_parse(&st->ca, t->cfg.ca_cert,
                                       t->cfg.ca_len) != 0)
                goto fail_tls;
            mbedtls_ssl_conf_ca_chain(&st->conf, &st->ca, NULL);
        }
        if (t->cfg.client_cert && t->cfg.client_cert_len &&
            t->cfg.client_key && t->cfg.client_key_len) {
            mbedtls_x509_crt_init(&st->cert);
            st->cert_init = true;
            mbedtls_pk_init(&st->key);
            st->key_init = true;
            if (mbedtls_x509_crt_parse(&st->cert, t->cfg.client_cert,
                                       t->cfg.client_cert_len) != 0 ||
                mbedtls_pk_parse_key(&st->key, t->cfg.client_key,
                                     t->cfg.client_key_len, NULL, 0) != 0 ||
                mbedtls_ssl_conf_own_cert(&st->conf, &st->cert,
                                          &st->key) != 0)
                goto fail_tls;
        }
        if (mbedtls_ssl_setup(&st->ssl, &st->conf) != 0)
            goto fail_tls;
        const char *host = t->cfg.hostname ? t->cfg.hostname : "airdrop.local";
        mbedtls_ssl_set_hostname(&st->ssl, host);
        mbedtls_ssl_set_bio(&st->ssl, (void *)(intptr_t)fd, tls_bio_send,
                            tls_bio_recv, NULL);
        int rc;
        do {
            rc = mbedtls_ssl_handshake(&st->ssl);
        } while (rc == MBEDTLS_ERR_SSL_WANT_READ ||
                 rc == MBEDTLS_ERR_SSL_WANT_WRITE);
        if (rc != 0)
            goto fail_tls;
    }
#endif
    return 0;

#ifdef AIRDROP_USE_MBEDTLS
fail_tls:
    tls_state_free((struct tls_state *)t->tls_state);
    t->tls_state = NULL;
    close_socket(t->fd);
    t->fd = -1;
    return -1;
#endif
#endif
}

static int tls_send(void *priv, const void *data, size_t len)
{
    struct opendrop_tls_transport *t = priv;
    if (!t || t->fd < 0 || (!data && len))
        return -1;
    const uint8_t *p = data;
    size_t left = len;
#ifdef AIRDROP_USE_MBEDTLS
    if (t->cfg.enable_tls && t->tls_state) {
        struct tls_state *st = t->tls_state;
        while (left) {
            int n = mbedtls_ssl_write(&st->ssl, p, left);
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            if (n <= 0)
                return -1;
            p += (size_t)n;
            left -= (size_t)n;
        }
        return 0;
    }
#endif
#ifndef _WIN32
    while (left) {
        ssize_t n = send(t->fd, p, left, 0);
        if (n <= 0)
            return -1;
        p += (size_t)n;
        left -= (size_t)n;
    }
    return 0;
#else
    (void)p;
    (void)left;
    return -1;
#endif
}

static int tls_recv(void *priv, void *buf, size_t cap, size_t *out_len)
{
    struct opendrop_tls_transport *t = priv;
    if (!t || t->fd < 0 || !buf || !out_len)
        return -1;
#ifdef AIRDROP_USE_MBEDTLS
    if (t->cfg.enable_tls && t->tls_state) {
        struct tls_state *st = t->tls_state;
        for (;;) {
            int n = mbedtls_ssl_read(&st->ssl, buf, cap);
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            if (n <= 0)
                return -1;
            *out_len = (size_t)n;
            return 0;
        }
    }
#endif
#ifndef _WIN32
    ssize_t n = recv(t->fd, buf, cap, 0);
    if (n <= 0)
        return -1;
    *out_len = (size_t)n;
    return 0;
#else
    (void)cap;
    return -1;
#endif
}

static void tls_close(void *priv)
{
    struct opendrop_tls_transport *t = priv;
    if (!t)
        return;
#ifdef AIRDROP_USE_MBEDTLS
    if (t->tls_state) {
        struct tls_state *st = t->tls_state;
        (void)mbedtls_ssl_close_notify(&st->ssl);
        tls_state_free(st);
        t->tls_state = NULL;
    }
#endif
    close_socket(t->fd);
    t->fd = -1;
}

int opendrop_tls_transport_init(struct opendrop_tls_transport *t,
                                const struct opendrop_tls_config *cfg)
{
    if (!t || !cfg)
        return -1;
#if !defined(AIRDROP_USE_MBEDTLS)
    if (cfg->enable_tls)
        return -1;
#endif
    memset(t, 0, sizeof(*t));
    t->cfg = *cfg;
    t->fd = -1;
    t->ops.priv = t;
    t->ops.connect = tls_connect;
    t->ops.send = tls_send;
    t->ops.recv = tls_recv;
    t->ops.close = tls_close;
    return 0;
}

void opendrop_tls_transport_deinit(struct opendrop_tls_transport *t)
{
    if (!t)
        return;
    tls_close(t);
}
