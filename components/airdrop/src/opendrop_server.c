#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "opendrop_server.h"
#include "opendrop.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifndef SO_RCVBUFFORCE
#define SO_RCVBUFFORCE 32
#endif
#ifndef SO_SNDBUFFORCE
#define SO_SNDBUFFORCE 33
#endif
#if defined(__linux__)
#define APP_SOCK_NONBLOCK(fd) \
    fcntl((fd), F_SETFL, fcntl((fd), F_GETFL, 0) | O_NONBLOCK)
#define APP_SOCK_CLOSE(fd) close(fd)
#else
extern int lwip_fcntl(int s, int cmd, int val);
extern int lwip_close(int s);
#define APP_SOCK_NONBLOCK(fd) lwip_fcntl((fd), F_SETFL, 1)
#define APP_SOCK_CLOSE(fd) lwip_close(fd)
#endif
#endif

#ifdef AIRDROP_USE_MBEDTLS
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#endif

struct srv_conn {
    int fd;
    void *tls;
    bool upload_replied;
    uint64_t recv_us;
};

static int g_srv_verbose;
void opendrop_server_set_verbose(int on) { g_srv_verbose = on; }
static int g_upload_active;
int opendrop_server_upload_active(void) {
    return __atomic_load_n(&g_upload_active, __ATOMIC_RELAXED);
}

static uint64_t srv_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull +
           (uint64_t)ts.tv_nsec / 1000ull;
}

static int header_has_continue(const uint8_t *buf, size_t hdr_len)
{
    const char *h = (const char *)buf;
    for (size_t i = 0; i + 7 <= hdr_len; i++) {
        if ((i == 0 || h[i - 1] == '\n') &&
            (h[i] == 'E' || h[i] == 'e')) {
            static const char ex[] = "expect:";
            int ok = 1;
            for (size_t k = 0; k < sizeof(ex) - 1; k++) {
                char c = h[i + k];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (c != ex[k]) { ok = 0; break; }
            }
            if (ok) {
                for (size_t j = i; j + 14 <= hdr_len; j++) {
                    if (h[j] == '\r' || h[j] == '\n')
                        break;
                    static const char c100[] = "100-continue";
                    if (j + sizeof(c100) - 1 <= hdr_len) {
                        int m = 1;
                        for (size_t k = 0; k < sizeof(c100) - 1; k++) {
                            char c = h[j + k];
                            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                            if (c != c100[k]) { m = 0; break; }
                        }
                        if (m) return 1;
                    }
                }
            }
        }
    }
    return 0;
}

#ifndef _WIN32
static int socket_read(struct srv_conn *c, void *buf, size_t cap)
{
    uint64_t start = srv_now_us();
    ssize_t n = recv(c->fd, buf, cap, 0);
    c->recv_us += srv_now_us() - start;
    return (int)n;
}
#endif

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
    return socket_read(c, buf, cap);
#else
    (void)c;
    (void)buf;
    (void)cap;
    return -1;
#endif
}

#ifdef AIRDROP_USE_MBEDTLS
/* TLS zero-copy read: the returned pointer stays valid until the next read on
 * this connection.  Avoids copying every decrypted record out of in_buf. */
static int conn_read_tls_ptr(struct srv_conn *c, const uint8_t **data,
                             size_t cap)
{
    mbedtls_ssl_context *ssl = c->tls;
    if (!ssl || !data)
        return -1;
    for (;;) {
        const unsigned char *p = NULL;
        int n = mbedtls_ssl_read_ptr(ssl, &p, cap);
        if (n == MBEDTLS_ERR_SSL_WANT_READ ||
            n == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (n > 0)
            *data = p;
        return n;
    }
}
#endif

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
    int fd = ((struct srv_conn *)ctx)->fd;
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
    struct srv_conn *conn = ctx;
#ifndef _WIN32
    int n = socket_read(conn, buf, len);
    return n < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : n;
#else
    (void)conn; (void)buf; (void)len;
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

static int ci_eq_n(const uint8_t *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char x = a[i];
        unsigned char y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z')
            x = (unsigned char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = (unsigned char)(y - 'A' + 'a');
        if (x != y)
            return 0;
    }
    return 1;
}

static const char *srv_find_header(const uint8_t *buf, size_t hdr_len,
                                   const char *name)
{
    size_t nl = strlen(name);
    for (size_t i = 0; i + nl + 1 < hdr_len; i++) {
        if ((i == 0 || buf[i - 1] == '\n') &&
            ci_eq_n(buf + i, name, nl) && buf[i + nl] == ':') {
            const char *v = (const char *)(buf + i + nl + 1);
            while (*v == ' ' || *v == '\t')
                v++;
            return v;
        }
    }
    return NULL;
}

static bool srv_is_upload_request(const uint8_t *buf, size_t hdr_len)
{
    if (hdr_len < 12 || memcmp(buf, "POST /Upload", 12) != 0)
        return false;
    if (hdr_len == 12)
        return true;
    return buf[12] == ' ' || buf[12] == '?';
}

struct upload_body {
    struct opendrop_upload_stream *up;
    bool chunked;
    bool done;
    bool failed;
    uint64_t remaining;
    uint64_t raw_seen;
    uint64_t raw_limit;
    int state; /* 0 size line, 1 data, 2 data CRLF, 3 trailer */
    uint64_t chunk_left;
    uint8_t line[160];
    size_t line_len;
};

static int ub_feed(struct upload_body *b, const uint8_t *p, size_t len)
{
    if (b->failed || b->done)
        return b->failed ? -1 : 0;
    if (b->raw_limit && (len > b->raw_limit - b->raw_seen)) {
        b->failed = true;
        return -1;
    }
    b->raw_seen += len;
    if (!b->chunked) {
        size_t take = len;
        if (take > b->remaining)
            take = (size_t)b->remaining;
        if (take && opendrop_upload_stream_write(b->up, p, take) != 0) {
            b->failed = true;
            return -1;
        }
        b->remaining -= take;
        if (b->remaining == 0)
            b->done = true;
        return 0;
    }
    while (len > 0 && !b->failed && !b->done) {
        if (b->state == 0) {
            uint8_t c = *p++;
            len--;
            if (c == '\n') {
                if (b->line_len == 0 || b->line[b->line_len - 1] != '\r') {
                    b->failed = true;
                    break;
                }
                size_t n = b->line_len - 1;
                uint64_t sz = 0;
                size_t digits = 0;
                for (size_t i = 0; i < n; i++) {
                    uint8_t h = b->line[i];
                    if (h == ';' || h == ' ' || h == '\t')
                        break;
                    unsigned v;
                    if (h >= '0' && h <= '9') v = (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') v = (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v = (unsigned)(h - 'A' + 10);
                    else { b->failed = true; break; }
                    if (sz > (UINT64_MAX >> 4)) {
                        b->failed = true;
                        break;
                    }
                    sz = (sz << 4) | v;
                    digits++;
                }
                b->line_len = 0;
                if (b->failed)
                    break;
                if (!digits) {
                    b->failed = true;
                    break;
                }
                if (sz == 0) {
                    b->state = 3;
                    /* Some Apple clients end the chunked body at the zero
                     * chunk without the trailing CRLF/trailers. If the
                     * archive is already complete, accept it here. */
                    if (opendrop_upload_stream_complete(b->up))
                        b->done = true;
                } else {
                    b->chunk_left = sz;
                    b->state = 1;
                }
            } else if (b->line_len + 1 >= sizeof(b->line)) {
                b->failed = true;
                break;
            } else {
                b->line[b->line_len++] = c;
            }
            continue;
        }
        if (b->state == 1) {
            size_t take = len < b->chunk_left ? len : (size_t)b->chunk_left;
            if (take && opendrop_upload_stream_write(b->up, p, take) != 0) {
                b->failed = true;
                break;
            }
            p += take;
            len -= take;
            b->chunk_left -= take;
            if (b->chunk_left == 0) {
                b->state = 2;
                b->line_len = 0;
            }
            continue;
        }
        if (b->state == 2) {
            uint8_t c = *p++;
            len--;
            if (b->line_len == 0) {
                if (c != '\r') { b->failed = true; break; }
                b->line[b->line_len++] = c;
            } else {
                if (c != '\n') { b->failed = true; break; }
                b->line_len = 0;
                b->state = 0;
            }
            continue;
        }
        if (b->state == 3) {
            uint8_t c = *p++;
            len--;
            if (c == '\n') {
                if (b->line_len == 0 || b->line[b->line_len - 1] != '\r') {
                    b->failed = true;
                    break;
                }
                size_t n = b->line_len - 1;
                b->line_len = 0;
                if (n == 0)
                    b->done = true;
            } else if (b->line_len + 1 >= sizeof(b->line)) {
                b->failed = true;
                break;
            } else {
                b->line[b->line_len++] = c;
            }
            continue;
        }
        b->failed = true;
        break;
    }
    return b->failed ? -1 : 0;
}

#define HTTP_READ_SIZE 16384u

static int srv_stream_upload(struct opendrop_server *s, struct srv_conn *c,
                             uint8_t *buf, size_t len, size_t hdr_len,
                             uint64_t *first_us, uint64_t *total_read,
                             bool sent_continue)
{
    int rc = 0;
    if (!sent_continue && header_has_continue((const uint8_t *)buf, hdr_len)) {
        static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (conn_write_all(c, cont, sizeof(cont) - 1) != 0) {
            free(buf);
            return -1;
        }
    }
    bool chunked = false;
    const char *te = srv_find_header(buf, hdr_len, "Transfer-Encoding");
    if (te && ci_eq_n((const uint8_t *)te, "chunked", 7))
        chunked = true;
    uint64_t clen = 0;
    const char *cl = srv_find_header(buf, hdr_len, "Content-Length");
    if (cl)
        clen = strtoull(cl, NULL, 10);
    if (!chunked && !cl) {
        static const char resp400[] =
            "HTTP/1.1 411 Length Required\r\nContent-Type: text/plain\r\n"
            "Content-Length: 0\r\nConnection: close\r\n\r\n";
        (void)conn_write_all(c, resp400, sizeof(resp400) - 1);
        free(buf);
        return -1;
    }
    struct opendrop_upload_stream *up = opendrop_upload_stream_begin();
    if (!up) {
        static const char resp500[] =
            "HTTP/1.1 500 Error\r\nContent-Type: text/plain\r\n"
            "Content-Length: 0\r\nConnection: close\r\n\r\n";
        (void)conn_write_all(c, resp500, sizeof(resp500) - 1);
        free(buf);
        return -1;
    }
    struct upload_body body;
    memset(&body, 0, sizeof(body));
    body.up = up;
    body.chunked = chunked;
    body.remaining = chunked ? 0 : clen;
    body.raw_limit = s->cfg.max_request;
    if (g_srv_verbose)
        fprintf(stderr,
                "[opendrop] upload framing chunked=%d clen=%llu hdr=%zu "
                "initial=%zu\n",
                chunked ? 1 : 0, (unsigned long long)clen, hdr_len, len);
    size_t leftover = len > hdr_len ? len - hdr_len : 0;
    uint64_t read_us = 0, feed_us = 0, max_wait = 0, next_log = 4 * 1024 * 1024;
    __atomic_store_n(&g_upload_active, 1, __ATOMIC_RELAXED);
    if (leftover) {
        uint64_t start = srv_now_us();
        rc = ub_feed(&body, buf + hdr_len, leftover);
        feed_us += srv_now_us() - start;
    }
    /* socket_ms is the recv subset of body_read_ms, excluding handshake
     * and header reads, including when TLS buffers multiple records. */
    uint64_t recv_start = c->recv_us;
    while (rc == 0 && !body.done && !body.failed) {
        /* Headers and the initial body have been consumed; reuse their buffer. */
        const uint8_t *chunk = buf;
        uint64_t before = srv_now_us();
        int n;
#ifdef AIRDROP_USE_MBEDTLS
        if (c->tls) {
            const uint8_t *p = NULL;
            n = conn_read_tls_ptr(c, &p, HTTP_READ_SIZE);
            chunk = p;
        } else
#endif
        {
            n = conn_read(c, buf, HTTP_READ_SIZE);
        }
        uint64_t after = srv_now_us();
        read_us += after - before;
        if (after - before > max_wait)
            max_wait = after - before;
        if (n > 0) {
            if (!*first_us)
                *first_us = srv_now_us();
            *total_read += (uint64_t)n;
            rc = ub_feed(&body, chunk, (size_t)n);
            feed_us += srv_now_us() - after;
            if (rc != 0)
                break;
            if (body.raw_seen >= next_log) {
                fprintf(stderr, "[opendrop] upload body=%llu read_ms=%llu decode_io_ms=%llu max_read_ms=%llu\n",
                        (unsigned long long)body.raw_seen, (unsigned long long)(read_us / 1000),
                        (unsigned long long)(feed_us / 1000), (unsigned long long)(max_wait / 1000));
                next_log += 4 * 1024 * 1024;
            }
        } else {
            const bool complete = opendrop_upload_stream_complete(up);
            if (g_srv_verbose)
                fprintf(stderr,
                        "[opendrop] stream conn_read -> %d (read=%llu "
                        "chunked=%d state=%d rem=%llu chunk_left=%llu "
                        "raw=%llu complete=%d)\n",
                        n, (unsigned long long)*total_read,
                        body.chunked ? 1 : 0, body.state,
                        (unsigned long long)body.remaining,
                        (unsigned long long)body.chunk_left,
                        (unsigned long long)body.raw_seen,
                        complete ? 1 : 0);
            if (complete) {
                /* All files are complete; iPad sometimes keeps the HTTP
                 * stream open without the final framing bytes. */
                body.done = true;
                break;
            }
            rc = -1;
            break;
        }
    }
    fprintf(stderr, "[opendrop] body_read_ms=%llu socket_ms=%llu feed_ms=%llu\n",
            (unsigned long long)(read_us / 1000),
            (unsigned long long)((c->recv_us - recv_start) / 1000),
            (unsigned long long)(feed_us / 1000));
    /* Finalization propagates storage_close errors and owns cancellation. */
    bool commit = rc == 0 && body.done && !body.failed;
    int end_rc = opendrop_upload_stream_end(up, commit ? 0 : 1);
    bool ok = commit && end_rc == 0;
    static const char resp200[] =
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
        "Content-Length: 0\r\nConnection: close\r\n\r\n";
    static const char resp400[] =
        "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\n"
        "Content-Length: 0\r\nConnection: close\r\n\r\n";
    const char *resp = ok ? resp200 : resp400;
    size_t rlen = ok ? sizeof(resp200) - 1 : sizeof(resp400) - 1;
    int write_rc = conn_write_all(c, resp, rlen);
    c->upload_replied = ok && write_rc == 0;
    uint64_t t_end = srv_now_us();
    fprintf(stderr, "[opendrop] /Upload -> %.12s read=%llu elapsed_ms=%llu write_rc=%d\n",
            resp, (unsigned long long)*total_read,
            (unsigned long long)(*first_us && t_end > *first_us ?
                                 (t_end - *first_us) / 1000 : 0), write_rc);
    __atomic_store_n(&g_upload_active, 0, __ATOMIC_RELAXED);
    free(buf);
    return c->upload_replied ? 0 : -1;
}

static int handle_conn(struct opendrop_server *s, struct srv_conn *c)
{
    size_t cap = HTTP_READ_SIZE;
    size_t max = s->cfg.max_request ? s->cfg.max_request : 32u * 1024u * 1024u;
    uint8_t *buf = malloc(cap);
    if (!buf)
        return -1;
    size_t len = 0;
    int rc = 0;
    bool sent_continue = false;
    uint64_t t_first = 0, total_read = 0;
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
        if (n > 0) {
            struct timeval active_tv = { .tv_sec = 5, .tv_usec = 0 };
            setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &active_tv,
                       sizeof(active_tv));
            if (!t_first)
                t_first = srv_now_us();
            total_read += (uint64_t)n;
        }
        if (n <= 0) {
            if (g_srv_verbose)
                fprintf(stderr, "[opendrop] conn_read -> %d (len=%zu)\n", n, len);
            break;
        }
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
            if (srv_is_upload_request(buf, hdr_end)) {
                fprintf(stderr, "[opendrop] POST /Upload expect_continue=%d\n",
                        header_has_continue(buf, hdr_end));
                int urc = srv_stream_upload(s, c, buf, len, hdr_end, &t_first,
                                            &total_read, sent_continue);
                return urc;
            }
            if (!sent_continue && header_has_continue(buf, hdr_end)) {
                static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
                if (conn_write_all(c, cont, sizeof(cont) - 1) != 0) {
                    rc = -1;
                    break;
                }
            }
            sent_continue = true;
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
            if (g_srv_verbose) {
                char line[160] = {0};
                size_t k = 0;
                while (k < end && k < sizeof(line) - 1 && buf[k] != '\r' && buf[k] != '\n') {
                    line[k] = (char)buf[k];
                    k++;
                }
                fprintf(stderr, "[opendrop] HTTP request: %s\n", line);
            }
            if (opendrop_handle_http(buf, end, resp, sizeof(resp),
                                     &rlen) != 0) {
                rc = -1;
                break;
            }
            if (conn_write_all(c, resp, rlen) != 0) {
                rc = -1;
                break;
            }
            const char *stage = end >= 10 && !memcmp(buf, "POST /Ask ", 10) ? "/Ask" :
                (end >= 15 && !memcmp(buf, "POST /Discover ", 15)) ||
                (end >= 14 && !memcmp(buf, "GET /Discover ", 14)) ? "/Discover" : "HTTP";
            fprintf(stderr, "[opendrop] %s -> %.12s (%zu bytes)\n",
                    stage, (const char *)resp, rlen);
            memmove(buf, buf + end, len - end);
            len -= end;
            sent_continue = false;
            /* Every response says Connection: close. Wait only briefly for an
             * optional pipelined next request (our loopback client uses one
             * connection), then close so the sender sees FIN immediately
             * instead of blocking this single-connection server for 5s. */
            struct timeval idle_tv = { .tv_sec = 0, .tv_usec = 50000 };
            setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &idle_tv,
                       sizeof(idle_tv));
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
    const char *stage = "drbg";
    int rc = mbedtls_ctr_drbg_seed(&st->drbg, mbedtls_entropy_func,
                                   &st->entropy,
                                   (const unsigned char *)pers,
                                   strlen(pers));
    if (rc == 0) {
        stage = "config_defaults";
        rc = mbedtls_ssl_config_defaults(&st->conf, MBEDTLS_SSL_IS_SERVER,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (rc == 0) {
        mbedtls_ssl_conf_rng(&st->conf, mbedtls_ctr_drbg_random, &st->drbg);
        /* AirDrop receivers accept anonymous self-signed certificates. */
        mbedtls_ssl_conf_authmode(&st->conf, MBEDTLS_SSL_VERIFY_NONE);
        stage = "cert_parse";
        rc = mbedtls_x509_crt_parse(&st->cert, s->cfg.cert, s->cfg.cert_len);
    }
    if (rc == 0) {
        stage = "key_parse";
        rc = mbedtls_pk_parse_key(&st->key, s->cfg.key, s->cfg.key_len,
                                  NULL, 0);
    }
    if (rc == 0) {
        stage = "own_cert";
        rc = mbedtls_ssl_conf_own_cert(&st->conf, &st->cert, &st->key);
    }
    if (rc == 0) {
        stage = "ssl_setup";
        rc = mbedtls_ssl_setup(&st->ssl, &st->conf);
    }
    if (rc == 0) {
        mbedtls_ssl_set_bio(&st->ssl, c, srv_bio_send,
                            srv_bio_recv, NULL);
        stage = "handshake";
        do {
            rc = mbedtls_ssl_handshake(&st->ssl);
        } while (rc == MBEDTLS_ERR_SSL_WANT_READ ||
                 rc == MBEDTLS_ERR_SSL_WANT_WRITE);
    }
    if (rc != 0) {
        if (g_srv_verbose) {
            char errbuf[256];
            mbedtls_strerror(rc, errbuf, sizeof(errbuf));
            fprintf(stderr, "[opendrop] TLS %s failed: -0x%04x (%s)\n",
                    stage, rc < 0 ? -rc : rc, errbuf);
        }
        goto fail;
    }
    fprintf(stderr, "[opendrop] TLS handshake ok: %s / %s\n",
            mbedtls_ssl_get_version(&st->ssl),
            mbedtls_ssl_get_ciphersuite(&st->ssl));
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
        int notify = mbedtls_ssl_close_notify(&st->ssl);
#ifndef _WIN32
        /* Allow the peer to finish TLS shutdown before closing the TCP PCB.
         * A successful local write alone does not imply a peer acknowledgement. */
        if (c->upload_replied && notify == 0) {
            struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
            if (setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0) {
                unsigned char last[64];
                int peer = mbedtls_ssl_read(&st->ssl, last, sizeof(last));
                fprintf(stderr, "[opendrop] upload TLS shutdown: %s rc=%d\n",
                        peer == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? "peer close_notify" :
                        peer == 0 ? "EOF" : peer > 0 ? "trailing data" : "read error", peer);
            }
        } else if (c->upload_replied) {
            fprintf(stderr, "[opendrop] TLS close_notify failed rc=%d\n", notify);
        }
#endif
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
            APP_SOCK_NONBLOCK(fd);
            s->fd = fd;
            return 0;
        }
        APP_SOCK_CLOSE(fd);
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
        APP_SOCK_CLOSE(fd);
        return -1;
    }
    socklen_t alen = sizeof(a4);
    if (getsockname(fd, (struct sockaddr *)&a4, &alen) == 0)
        s->port = ntohs(a4.sin_port);
    APP_SOCK_NONBLOCK(fd);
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
    struct sockaddr_storage peer;
    socklen_t plen = sizeof(peer);
    int fd = accept(s->fd, (struct sockaddr *)&peer, &plen);
    if (fd < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    if (g_srv_verbose && peer.ss_family == AF_INET6) {
        char ip[64] = "?";
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&peer;
        inet_ntop(AF_INET6, &a->sin6_addr, ip, sizeof(ip));
        fprintf(stderr, "[opendrop] connection from [%s]:%u on :%u\n", ip,
                ntohs(a->sin6_port), s->port);
    }
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    /* NekoDrop's MT7922 RX finding: default TCP buffers cap throughput over
     * AWDL's slot-hop RTT. The kernel silently clamps SO_RCVBUF to
     * net.core.rmem_max (212992 here -> 425984 effective), so use the
     * FORCE variants (CAP_NET_ADMIN is held by the launcher) and log the
     * actual values. */
    int sockbuf = 4 * 1024 * 1024;
    bool rcv_forced = false, snd_forced = false;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &sockbuf,
                   sizeof(sockbuf)) == 0)
        rcv_forced = true;
    else
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sockbuf, sizeof(sockbuf));
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUFFORCE, &sockbuf,
                   sizeof(sockbuf)) == 0)
        snd_forced = true;
    else
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sockbuf, sizeof(sockbuf));
    if (g_srv_verbose) {
        int rcv = 0, snd = 0;
        socklen_t sl = sizeof(rcv);
        (void)getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv, &sl);
        sl = sizeof(snd);
        (void)getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &snd, &sl);
        fprintf(stderr,
                "[opendrop] socket buffers rcv=%d snd=%d (force=%d/%d)\n",
                rcv, snd, rcv_forced ? 1 : 0, snd_forced ? 1 : 0);
    }
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    struct srv_conn c = { .fd = fd, .tls = NULL };
    if (setup_tls(s, &c) != 0) {
        fprintf(stderr, "[opendrop] TLS handshake/setup failed\n");
        APP_SOCK_CLOSE(fd);
        return -1;
    }
    int rc = handle_conn(s, &c);
    if (g_srv_verbose)
        fprintf(stderr, "[opendrop] connection closed rc=%d\n", rc);
    teardown_tls(&c);
    APP_SOCK_CLOSE(fd);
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
        APP_SOCK_CLOSE(s->fd);
#endif
        s->fd = -1;
    }
}
