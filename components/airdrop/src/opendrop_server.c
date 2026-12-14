#include "opendrop_server.h"
#include "opendrop.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#ifdef AIRDROP_USE_MBEDTLS
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#endif

struct srv_conn {
    int fd;
    void *tls;
};

static int conn_read(struct srv_conn *c, void *buf, size_t cap)
{
#ifdef AIRDROP_USE_MBEDTLS
    if (c->tls) {
        mbedtls_ssl_context *ssl = c->tls;
        for (;;) {
            int n = mbedtls_ssl_read(ssl, buf, cap);
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            return n;
        }
    }
#endif
#ifndef _WIN32
    return (int)recv(c->fd, buf, cap, 0);
#else
    (void)c;
    (void)buf;
    (void)cap;
    return -1;
#endif
}

static int conn_write_all(struct srv_conn *c, const void *data, size_t len)
{
    const uint8_t *p = data;
#ifdef AIRDROP_USE_MBEDTLS
    if (c->tls) {
        mbedtls_ssl_context *ssl = c->tls;
        while (len) {
            int n = mbedtls_ssl_write(ssl, p, len);
            if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                n == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            if (n <= 0)
                return -1;
            p += (size_t)n;
            len -= (size_t)n;
        }
        return 0;
    }
#endif
#ifndef _WIN32
    while (len) {
        ssize_t n = send(c->fd, p, len, 0);
        if (n <= 0)
            return -1;
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
#else
    (void)c;
    (void)p;
    (void)len;
    return -1;
#endif
}

#ifdef AIRDROP_USE_MBEDTLS
static int srv_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
#ifndef _WIN32
    ssize_t n = send(fd, buf, len, 0);
    return n < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)n;
#else
    (void)fd; (void)buf; (void)len;
    return MBEDTLS_ERR_NET_SEND_FAILED;
#endif
}

static int srv_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    int fd = (int)(intptr_t)ctx;
#ifndef _WIN32
    ssize_t n = recv(fd, buf, len, 0);
    return n < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : (int)n;
#else
    (void)fd; (void)buf; (void)len;
    return MBEDTLS_ERR_NET_RECV_FAILED;
#endif
}

struct srv_tls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
};
#endif

static int chunked_end(const uint8_t *buf, size_t len, size_t start,
                       size_t *end_out)
{
    size_t p = start;
    for (;;) {
        size_t line = p;
        while (line + 1 < len &&
               !(buf[line] == '\r' && buf[line + 1] == '\n'))
            line++;
        if (line + 1 >= len)
            return 0;
        size_t sz = 0;
        int digits = 0;
        for (size_t i = p; i < line; i++) {
            uint8_t c = buf[i];
            unsigned v;
            if (c == ';')
                break;
            if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = (unsigned)(c - 'A' + 10);
            else return -1;
            sz = (sz << 4) | v;
            digits++;
        }
        if (!digits)
            return -1;
        p = line + 2;
        if (sz == 0) {
            if (p + 2 <= len && buf[p] == '\r' && buf[p + 1] == '\n') {
                *end_out = p + 2;
                return 1;
            }
            return 0;
        }
        if (sz > len - p)
            return 0;
        p += sz;
        if (p + 2 > len)
            return 0;
        if (buf[p] != '\r' || buf[p + 1] != '\n')
            return -1;
        p += 2;
    }
}

static int request_end(const uint8_t *buf, size_t len, size_t hdr_end,
                       size_t *end_out)
{
    const char *h = (const char *)buf;
    for (size_t i = 0; i + 15 <= hdr_end; i++) {
        if ((i == 0 || h[i - 1] == '\n') &&
            (h[i] == 'T' || h[i] == 't')) {
            static const char te[] = "transfer-encoding:";
            int ok = 1;
            for (size_t k = 0; k < sizeof(te) - 1; k++) {
                char c = h[i + k];
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
                if (c != te[k]) { ok = 0; break; }
            }
            if (ok)
                return chunked_end(buf, len, hdr_end, end_out);
        }
    }
    for (size_t i = 0; i + 15 <= hdr_end; i++) {
        if ((i == 0 || h[i - 1] == '\n') &&
            (h[i] == 'C' || h[i] == 'c')) {
            static const char cl[] = "content-length:";
            int ok = 1;
            for (size_t k = 0; k < sizeof(cl) - 1; k++) {
                char c = h[i + k];
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
                if (c != cl[k]) { ok = 0; break; }
            }
            if (ok) {
                size_t n = (size_t)strtoull(h + i + sizeof(cl) - 1, NULL, 10);
                if (n > SIZE_MAX - hdr_end)
                    return -1;
                if (len < hdr_end + n)
                    return 0;
                *end_out = hdr_end + n;
                return 1;
            }
        }
    }
    *end_out = hdr_end;
    return 1;
}

static int handle_conn(struct opendrop_server *s, struct srv_conn *c)
{
    size_t cap = 8192;
    size_t max = s->cfg.max_request ? s->cfg.max_request : 32u * 1024u * 1024u;
    uint8_t *buf = malloc(cap);
    if (!buf)
        return -1;
    size_t len = 0;
    int rc = 0;
    for (;;) {
        if (len == cap && cap < max) {
            size_t ncap = cap * 2;
            if (ncap > max)
                ncap = max;
            uint8_t *nb = realloc(buf, ncap);
            if (!nb) {
                rc = -1;
                break;
            }
            buf = nb;
            cap = ncap;
        }
        int n = conn_read(c, buf + len, cap - len);
        if (n <= 0)
            break;
        len += (size_t)n;
        for (;;) {
            size_t hdr_end = 0;
            for (size_t i = 0; i + 4 <= len; i++) {
                if (memcmp(buf + i, "\r\n\r\n", 4) == 0) {
                    hdr_end = i + 4;
                    break;
                }
            }
            if (!hdr_end)
                break;
            size_t end = 0;
            int st = request_end(buf, len, hdr_end, &end);
            if (st < 0) {
                rc = -1;
                break;
            }
            if (st == 0)
                break;
            uint8_t resp[16384];
            size_t rlen = 0;
            if (opendrop_handle_http(buf, end, resp, sizeof(resp),
                                     &rlen) != 0) {
                rc = -1;
                break;
            }
            if (conn_write_all(c, resp, rlen) != 0) {
                rc = -1;
                break;
            }
            memmove(buf, buf + end, len - end);
            len -= end;
        }
        if (rc != 0)
            break;
    }
    free(buf);
    return rc;
}

#ifdef AIRDROP_USE_MBEDTLS
static void srv_tls_free(struct srv_tls *st)
{
    if (!st)
        return;
    mbedtls_ssl_free(&st->ssl);
    mbedtls_ssl_config_free(&st->conf);
    mbedtls_x509_crt_free(&st->cert);
    mbedtls_pk_free(&st->key);
    mbedtls_ctr_drbg_free(&st->drbg);
    mbedtls_entropy_free(&st->entropy);
    free(st);
}
#endif

static int setup_tls(struct opendrop_server *s, struct srv_conn *c)
{
    if (!s->cfg.enable_tls)
        return 0;
#ifdef AIRDROP_USE_MBEDTLS
    if (!s->cfg.cert || !s->cfg.key)
        return -1;
    struct srv_tls *st = calloc(1, sizeof(*st));
    if (!st)
        return -1;
    mbedtls_ssl_init(&st->ssl);
    mbedtls_ssl_config_init(&st->conf);
    mbedtls_entropy_init(&st->entropy);
    mbedtls_ctr_drbg_init(&st->drbg);
    mbedtls_x509_crt_init(&st->cert);
    mbedtls_pk_init(&st->key);
    const char *pers = "airdrop-srv";
    if (mbedtls_ctr_drbg_seed(&st->drbg, mbedtls_entropy_func,
                              &st->entropy,
                              (const unsigned char *)pers,
                              strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&st->conf, MBEDTLS_SSL_IS_SERVER,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0)
        goto fail;
    mbedtls_ssl_conf_rng(&st->conf, mbedtls_ctr_drbg_random, &st->drbg);
    if (mbedtls_x509_crt_parse(&st->cert, s->cfg.cert, s->cfg.cert_len) != 0 ||
        mbedtls_pk_parse_key(&st->key, s->cfg.key, s->cfg.key_len, NULL, 0) != 0 ||
        mbedtls_ssl_conf_own_cert(&st->conf, &st->cert, &st->key) != 0 ||
        mbedtls_ssl_setup(&st->ssl, &st->conf) != 0)
        goto fail;
    mbedtls_ssl_set_bio(&st->ssl, (void *)(intptr_t)c->fd, srv_bio_send,
                        srv_bio_recv, NULL);
    int rc;
    do {
        rc = mbedtls_ssl_handshake(&st->ssl);
    } while (rc == MBEDTLS_ERR_SSL_WANT_READ ||
             rc == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (rc != 0)
        goto fail;
    c->tls = st;
    return 0;
fail:
    srv_tls_free(st);
    return -1;
#else
    (void)c;
    return -1;
#endif
}

static void teardown_tls(struct srv_conn *c)
{
#ifdef AIRDROP_USE_MBEDTLS
    if (c->tls) {
        struct srv_tls *st = c->tls;
        (void)mbedtls_ssl_close_notify(&st->ssl);
        srv_tls_free(st);
        c->tls = NULL;
    }
#else
    (void)c;
#endif
}

int opendrop_server_start(struct opendrop_server *s,
                          const struct opendrop_server_config *cfg)
{
    if (!s || !cfg)
        return -1;
#if !defined(AIRDROP_USE_MBEDTLS)
    if (cfg->enable_tls)
        return -1;
#endif
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    s->cfg = *cfg;
    s->port = cfg->port;
#ifndef _WIN32
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    int v6only = 0;
    if (fd >= 0) {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only));
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct sockaddr_in6 a6;
        memset(&a6, 0, sizeof(a6));
        a6.sin6_family = AF_INET6;
        a6.sin6_addr = in6addr_any;
        a6.sin6_port = htons(cfg->port);
        if (bind(fd, (struct sockaddr *)&a6, sizeof(a6)) == 0 &&
            listen(fd, 4) == 0) {
            socklen_t alen = sizeof(a6);
            if (getsockname(fd, (struct sockaddr *)&a6, &alen) == 0)
                s->port = ntohs(a6.sin6_port);
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            s->fd = fd;
            return 0;
        }
        close(fd);
    }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in a4;
    memset(&a4, 0, sizeof(a4));
    a4.sin_family = AF_INET;
    a4.sin_addr.s_addr = htonl(INADDR_ANY);
    a4.sin_port = htons(cfg->port);
    if (bind(fd, (struct sockaddr *)&a4, sizeof(a4)) != 0 ||
        listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    socklen_t alen = sizeof(a4);
    if (getsockname(fd, (struct sockaddr *)&a4, &alen) == 0)
        s->port = ntohs(a4.sin_port);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    s->fd = fd;
    return 0;
#else
    return -1;
#endif
}

int opendrop_server_poll(struct opendrop_server *s)
{
    if (!s || s->fd < 0)
        return 0;
#ifndef _WIN32
    int fd = accept(s->fd, NULL, NULL);
    if (fd < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct srv_conn c = { .fd = fd, .tls = NULL };
    if (setup_tls(s, &c) != 0) {
        close(fd);
        return -1;
    }
    int rc = handle_conn(s, &c);
    teardown_tls(&c);
    close(fd);
    return rc;
#else
    return -1;
#endif
}

uint16_t opendrop_server_port(const struct opendrop_server *s)
{
    return s ? s->port : 0;
}

void opendrop_server_stop(struct opendrop_server *s)
{
    if (s && s->fd >= 0) {
#ifndef _WIN32
        close(s->fd);
#endif
        s->fd = -1;
    }
}
