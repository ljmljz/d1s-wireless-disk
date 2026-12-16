#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "webui.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define WEBUI_MAX_REQUEST (4u * 1024u * 1024u)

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

static int send_all_fd(int fd, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int handle_client(int cfd)
{
    size_t cap = 8192;
    uint8_t *req = malloc(cap);
    if (!req)
        return -1;
    size_t len = 0;
    size_t hdr_end = 0;
    size_t body_len = 0;
    int have_len = 0;
    while (len < WEBUI_MAX_REQUEST) {
        if (len == cap) {
            size_t ncap = cap * 2;
            if (ncap > WEBUI_MAX_REQUEST)
                ncap = WEBUI_MAX_REQUEST;
            uint8_t *nr = realloc(req, ncap);
            if (!nr)
                break;
            req = nr;
            cap = ncap;
        }
        ssize_t n = recv(cfd, req + len, cap - len, 0);
        if (n <= 0)
            break;
        len += (size_t)n;
        if (!hdr_end) {
            for (size_t i = 0; i + 4 <= len; i++) {
                if (memcmp(&req[i], "\r\n\r\n", 4) == 0) {
                    hdr_end = i + 4;
                    break;
                }
            }
            if (hdr_end) {
                for (size_t i = 0; i + 15 <= hdr_end; i++) {
                    if ((i == 0 || req[i - 1] == '\n') &&
                        strncasecmp((const char *)&req[i], "Content-Length:", 15) == 0) {
                        body_len = (size_t)strtoull((const char *)&req[i + 15], NULL, 10);
                        have_len = 1;
                        break;
                    }
                }
            }
        }
        if (hdr_end && (!have_len || len >= hdr_end + body_len))
            break;
        if (hdr_end && have_len && body_len > 256u * 1024u) {
            char method[8] = { 0 }, target[512] = { 0 };
            if (sscanf((const char *)req, "%7s %511s", method, target) == 2 &&
                strcmp(method, "POST") == 0 &&
                strncmp(target, "/api/send", 9) == 0 &&
                webui_has_send_path())
                break;
        }
    }
    uint8_t resp[16384];
    size_t rlen = 0;
    int rc = -1;
    if (hdr_end && have_len && body_len > 256u * 1024u) {
        char method[8] = { 0 }, target[512] = { 0 };
        if (sscanf((const char *)req, "%7s %511s", method, target) == 2 &&
            strcmp(method, "POST") == 0 &&
            strncmp(target, "/api/send", 9) == 0 &&
            webui_has_send_path()) {
            char tmpl[] = "/tmp/airdrop-web-XXXXXX";
            int tfd = mkstemp(tmpl);
            size_t have = len - hdr_end;
            if (have > body_len)
                have = body_len;
            size_t got = 0;
            if (tfd >= 0 &&
                write(tfd, req + hdr_end, have) == (ssize_t)have) {
                got = have;
                while (got < body_len) {
                    uint8_t buf[16384];
                    size_t want = body_len - got;
                    if (want > sizeof(buf))
                        want = sizeof(buf);
                    ssize_t n = recv(cfd, buf, want, 0);
                    if (n <= 0)
                        break;
                    if (write(tfd, buf, (size_t)n) != n)
                        break;
                    got += (size_t)n;
                }
            }
            if (tfd >= 0)
                close(tfd);
            if (got == body_len &&
                webui_dispatch_send_path(target, tmpl, body_len) == 0)
                rc = 0;
            unlink(tmpl);
            if (rc == 0)
                rlen = snprintf((char *)resp, sizeof(resp),
                                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                "Content-Length: 11\r\nConnection: close\r\n\r\n"
                                "{\"ok\":true}");
            else
                rlen = snprintf((char *)resp, sizeof(resp),
                                "HTTP/1.1 500 Internal Server Error\r\n"
                                "Content-Type: application/json\r\n"
                                "Content-Length: 12\r\nConnection: close\r\n\r\n"
                                "{\"ok\":false}");
            if ((int)rlen < 0)
                rlen = 0;
            (void)send_all_fd(cfd, resp, rlen);
            free(req);
            return rc == 0 ? 0 : -1;
        }
    }
    if (len > 0)
        rc = webui_handle_http(req, len, resp, sizeof(resp), &rlen);
    if (rc != 0) {
        const char *msg = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        rlen = strlen(msg);
        memcpy(resp, msg, rlen);
    }
    (void)send_all_fd(cfd, resp, rlen);
    free(req);
    return 0;
}

int webui_server_start(struct webui_server *s, uint16_t port)
{
    if (!s)
        return -1;
    s->fd = -1;
    s->port = port;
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
        a6.sin6_port = htons(port);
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
    a4.sin_port = htons(port);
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
}

int webui_server_poll(struct webui_server *s)
{
    if (!s || s->fd < 0)
        return 0;
    int fd = accept(s->fd, NULL, NULL);
    if (fd < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int rc = handle_client(fd);
    APP_SOCK_CLOSE(fd);
    return rc;
}

uint16_t webui_server_port(const struct webui_server *s)
{
    return s ? s->port : 0;
}

void webui_server_stop(struct webui_server *s)
{
    if (s && s->fd >= 0) {
        APP_SOCK_CLOSE(s->fd);
        s->fd = -1;
    }
}
#else
int webui_server_start(struct webui_server *s, uint16_t port) { (void)s; (void)port; return -1; }
int webui_server_poll(struct webui_server *s) { (void)s; return -1; }
uint16_t webui_server_port(const struct webui_server *s) { (void)s; return 0; }
void webui_server_stop(struct webui_server *s) { (void)s; }
#endif
