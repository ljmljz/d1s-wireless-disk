#include "opendrop_tls.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/time.h>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/select.h>
#endif
#include <unistd.h>
#endif

#ifdef AIRDROP_USE_MBEDTLS
static int g_bio_send_errno;
static int g_bio_recv_errno;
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

uint64_t g_tls_bio_us;
uint32_t g_tls_bio_calls;

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
    extern uint64_t txdiag_now_us(void);
    uint64_t b0 = txdiag_now_us();
    ssize_t n = send(fd, buf, len, MSG_DONTWAIT);
    g_tls_bio_us += txdiag_now_us() - b0;
    g_tls_bio_calls++;
    if (n < 0) {
        g_bio_send_errno = errno;
        if (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    if (n == 0)
        return MBEDTLS_ERR_NET_SEND_FAILED;
    return (int)n;
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
    ssize_t n = recv(fd, buf, len, MSG_DONTWAIT);
    if (n < 0) {
        g_bio_recv_errno = errno;
        if (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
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
static int set_nonblock(int fd)
{
#if defined(__linux__)
    return fcntl(fd, F_SETFL, O_NONBLOCK);
#else
    extern int lwip_fcntl(int s, int cmd, int val);
    /* lwIP's F_SETFL accepts only O_NONBLOCK (1). */
    return lwip_fcntl(fd, F_SETFL, 1);
#endif
}
static int wait_socket(int fd, bool write, int timeout_ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval tv = {
        .tv_sec = timeout_ms / 1000,
        .tv_usec = (timeout_ms % 1000) * 1000,
    };
    return select(fd + 1, write ? NULL : &set, write ? &set : NULL, NULL, &tv);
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
static void tls_log_mbedtls(const char *what, int rc)
{
    char errbuf[96];
    errbuf[0] = 0;
    mbedtls_strerror(rc, errbuf, sizeof(errbuf));
    fprintf(stderr, "[opendrop] tls %s failed rc=-0x%04x (%s)\n",
            what, (unsigned)(-rc), errbuf);
}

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

    unsigned int scope = 0;
    if (!have_addr && ss.ss_family == AF_INET6)
        scope = ((struct sockaddr_in6 *)&ss)->sin6_scope_id;
    fprintf(stderr,
            "[opendrop] tls connect peer=%02x:%02x:%02x:%02x:%02x:%02x "
            "port=%u scope=%u\n",
            peer[0], peer[1], peer[2], peer[3], peer[4], peer[5],
            (unsigned)port, scope);
    int fd = make_socket(ss.ss_family ? (int)ss.ss_family : AF_INET6);
    if (fd < 0) {
        fprintf(stderr, "[opendrop] tls socket failed errno=%d\n", (int)errno);
        return -1;
    }
    (void)set_nonblock(fd);
    if (connect(fd, (struct sockaddr *)&ss, sslen) != 0) {
        if (errno != EINPROGRESS) {
            fprintf(stderr, "[opendrop] tls connect failed fd=%d errno=%d\n",
                    fd, (int)errno);
            close_socket(fd);
            return -1;
        }
        int w = wait_socket(fd, true, 20000);
        if (w <= 0) {
            fprintf(stderr, "[opendrop] tls connect timeout fd=%d w=%d errno=%d\n",
                    fd, w, (int)errno);
            close_socket(fd);
            return -1;
        }
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0 ||
            soerr != 0) {
            fprintf(stderr, "[opendrop] tls connect error fd=%d errno=%d\n",
                    fd, soerr ? soerr : (int)errno);
            close_socket(fd);
            return -1;
        }
    }
    fprintf(stderr, "[opendrop] tls tcp connected fd=%d\n", fd);
    t->fd = fd;

#ifdef AIRDROP_USE_MBEDTLS
    const char *tls_stage = "alloc";
    int rc = -1;
    if (t->cfg.enable_tls) {
        struct tls_state *st = calloc(1, sizeof(*st));
        if (!st)
            goto fail_tls;
        t->tls_state = st;
        mbedtls_ssl_init(&st->ssl);
        mbedtls_ssl_config_init(&st->conf);
        mbedtls_entropy_init(&st->entropy);
        mbedtls_ctr_drbg_init(&st->drbg);
        tls_stage = "drbg-seed";
        const char *pers = "airdrop";
        rc = mbedtls_ctr_drbg_seed(&st->drbg, mbedtls_entropy_func,
                                   &st->entropy,
                                   (const unsigned char *)pers,
                                   strlen(pers));
        if (rc != 0)
            goto fail_tls;
        tls_stage = "config-defaults";
        rc = mbedtls_ssl_config_defaults(&st->conf,
                                         MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
        if (rc != 0)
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
            tls_stage = "ca-parse";
            rc = mbedtls_x509_crt_parse(&st->ca, t->cfg.ca_cert,
                                        t->cfg.ca_len);
            if (rc != 0)
                goto fail_tls;
            mbedtls_ssl_conf_ca_chain(&st->conf, &st->ca, NULL);
        }
        if (t->cfg.client_cert && t->cfg.client_cert_len &&
            t->cfg.client_key && t->cfg.client_key_len) {
            mbedtls_x509_crt_init(&st->cert);
            st->cert_init = true;
            mbedtls_pk_init(&st->key);
            st->key_init = true;
            tls_stage = "cert-parse";
            rc = mbedtls_x509_crt_parse(&st->cert, t->cfg.client_cert,
                                        t->cfg.client_cert_len);
            if (rc != 0)
                goto fail_tls;
            tls_stage = "key-parse";
            rc = mbedtls_pk_parse_key(&st->key, t->cfg.client_key,
                                      t->cfg.client_key_len, NULL, 0);
            if (rc != 0)
                goto fail_tls;
            tls_stage = "own-cert";
            rc = mbedtls_ssl_conf_own_cert(&st->conf, &st->cert, &st->key);
            if (rc != 0)
                goto fail_tls;
        }
        tls_stage = "ssl-setup";
        rc = mbedtls_ssl_setup(&st->ssl, &st->conf);
        if (rc != 0)
            goto fail_tls;
        const char *host = t->cfg.hostname ? t->cfg.hostname : "airdrop.local";
        mbedtls_ssl_set_hostname(&st->ssl, host);
        mbedtls_ssl_set_bio(&st->ssl, (void *)(intptr_t)fd, tls_bio_send,
                            tls_bio_recv, NULL);
        tls_stage = "handshake";
        {
            int idle = 0;
            for (;;) {
                rc = mbedtls_ssl_handshake(&st->ssl);
                if (rc == 0)
                    break;
                if (rc == MBEDTLS_ERR_SSL_WANT_READ ||
                    rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
                    int w = wait_socket(fd,
                                        rc == MBEDTLS_ERR_SSL_WANT_WRITE,
                                        1000);
                    if (w < 0) {
                        fprintf(stderr,
                                "[opendrop] tls handshake select failed errno=%d\n",
                                (int)errno);
                        goto fail_tls;
                    }
                    if (w == 0 && ++idle >= 20) {
                        fprintf(stderr,
                                "[opendrop] tls handshake timeout 20s\n");
                        rc = MBEDTLS_ERR_SSL_TIMEOUT;
                        goto fail_tls;
                    }
                    if (w > 0)
                        idle = 0;
                    continue;
                }
                goto fail_tls;
            }
        }
        fprintf(stderr, "[opendrop] tls handshake ok version=%s cipher=%s\n",
                mbedtls_ssl_get_version(&st->ssl),
                mbedtls_ssl_get_ciphersuite(&st->ssl));
    }
#endif
    return 0;

#ifdef AIRDROP_USE_MBEDTLS
fail_tls:
    tls_log_mbedtls(tls_stage, rc);
    tls_state_free((struct tls_state *)t->tls_state);
    t->tls_state = NULL;
    close_socket(t->fd);
    t->fd = -1;
    return -1;
#endif
#endif
}

#define TLS_IDLE_LIMIT 120

static int tls_wait_retry(int fd, bool write, int *idle)
{
    int w = wait_socket(fd, write, 1000);
    if (w < 0) {
        fprintf(stderr, "[opendrop] tls select failed errno=%d\n", (int)errno);
        return -1;
    }
    if (w == 0) {
        if (++*idle >= TLS_IDLE_LIMIT) {
            fprintf(stderr, "[opendrop] tls %s idle timeout\n",
                    write ? "write" : "read");
            return -1;
        }
        return 0;
    }
    *idle = 0;
    return 0;
}

uint64_t g_tls_write_us, g_tls_wait_us, g_tls_bytes;
uint32_t g_tls_calls;

static int tls_send(void *priv, const void *data, size_t len)
{
    struct opendrop_tls_transport *t = priv;
    if (!t || t->fd < 0 || (!data && len))
        return -1;
    const uint8_t *p = data;
    size_t left = len;
    int idle = 0;
#ifdef AIRDROP_USE_MBEDTLS
    if (t->cfg.enable_tls && t->tls_state) {
        struct tls_state *st = t->tls_state;
        extern uint64_t txdiag_now_us(void);
        while (left) {
            uint64_t w0 = txdiag_now_us();
            int n = mbedtls_ssl_write(&st->ssl, p, left);
            g_tls_write_us += txdiag_now_us() - w0;
            g_tls_calls++;
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                uint64_t s0 = txdiag_now_us();
                int wr = tls_wait_retry(t->fd, n == MBEDTLS_ERR_SSL_WANT_WRITE,
                                        &idle);
                g_tls_wait_us += txdiag_now_us() - s0;
                if (wr != 0)
                    return -1;
                continue;
            }
            if (n <= 0) {
                tls_log_mbedtls("write", n);
                fprintf(stderr,
                        "[opendrop] tls write detail rc=%d sock_errno=%d "
                        "bio_errno=%d remaining=%zu\n",
                        n, (int)errno, g_bio_send_errno, left);
                return -1;
            }
            g_tls_bytes += (uint64_t)n;
            p += (size_t)n;
            left -= (size_t)n;
            idle = 0;
        }
        return 0;
    }
#endif
#ifndef _WIN32
    while (left) {
        ssize_t n = send(t->fd, p, left, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN ||
                errno == EINTR) {
                if (tls_wait_retry(t->fd, true, &idle) != 0)
                    return -1;
                continue;
            }
            fprintf(stderr, "[opendrop] tls send failed errno=%d\n",
                    (int)errno);
            return -1;
        }
        if (n == 0)
            return -1;
        p += (size_t)n;
        left -= (size_t)n;
        idle = 0;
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
    int idle = 0;
#ifdef AIRDROP_USE_MBEDTLS
    if (t->cfg.enable_tls && t->tls_state) {
        struct tls_state *st = t->tls_state;
        for (;;) {
            int n = mbedtls_ssl_read(&st->ssl, buf, cap);
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                if (tls_wait_retry(t->fd, n == MBEDTLS_ERR_SSL_WANT_WRITE,
                                   &idle) != 0)
                    return -1;
                continue;
            }
            if (n <= 0) {
                tls_log_mbedtls("read", n);
                fprintf(stderr,
                        "[opendrop] tls read detail rc=%d sock_errno=%d "
                        "bio_errno=%d\n",
                        n, (int)errno, g_bio_recv_errno);
                return -1;
            }
            *out_len = (size_t)n;
            return 0;
        }
    }
#endif
#ifndef _WIN32
    for (;;) {
        ssize_t n = recv(t->fd, buf, cap, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN ||
                errno == EINTR) {
                if (tls_wait_retry(t->fd, false, &idle) != 0)
                    return -1;
                continue;
            }
            return -1;
        }
        if (n <= 0)
            return -1;
        *out_len = (size_t)n;
        return 0;
    }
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
