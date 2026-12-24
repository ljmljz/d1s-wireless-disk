#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mdns_responder.h"
#include "airdrop_mdns.h"
#include "awdl_bridge.h"

#ifndef IPV6_MULTICAST_IF
#define IPV6_MULTICAST_IF 17
#endif
#ifndef IPV6_MULTICAST_LOOP
#define IPV6_MULTICAST_LOOP 19
#endif
#ifndef IPV6_JOIN_GROUP
#define IPV6_JOIN_GROUP 20
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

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

struct mdns_responder {
    int fd;
    int ifindex;
    uint16_t port;
    uint8_t ipv6[16];
    char instance[AIRDROP_MDNS_INSTANCE_MAX];
    char display_name[128];
    mdns_peer_cb on_peer;
    void *ctx;
    uint64_t next_announce_ms;
    uint64_t next_query_ms;
};

static void *mem_find(const void *hay, size_t hlen, const void *needle, size_t nlen)
{
    if (!nlen || nlen > hlen)
        return NULL;
    const uint8_t *h = hay;
    for (size_t i = 0; i + nlen <= hlen; i++)
        if (memcmp(h + i, needle, nlen) == 0)
            return (void *)(h + i);
    return NULL;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg ? msg : "error");
}

static int send_mcast(struct mdns_responder *r, const void *data, size_t len)
{
    struct sockaddr_in6 dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin6_family = AF_INET6;
    dst.sin6_port = htons(5353);
    inet_pton(AF_INET6, "ff02::fb", &dst.sin6_addr);
    dst.sin6_scope_id = (uint32_t)r->ifindex;
    return sendto(r->fd, data, len, 0, (struct sockaddr *)&dst, sizeof(dst)) < 0
               ? -1
               : 0;
}

struct mdns_responder *mdns_responder_start(int ifindex, uint16_t port,
                                            const uint8_t ipv6[16],
                                            const char *instance,
                                            const char *display_name,
                                            mdns_peer_cb on_peer, void *ctx,
                                            char *err, size_t err_cap)
{
    if (ifindex <= 0 || !ipv6)
        return NULL;
    struct mdns_responder *r = calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->fd = -1;
    r->ifindex = ifindex;
    r->port = port;
    memcpy(r->ipv6, ipv6, 16);
#if defined(RTL8852CU_DRIVER)
#define AIRDROP_DEFAULT_INSTANCE_NAME "RTL8852CU-Drop"
#else
#define AIRDROP_DEFAULT_INSTANCE_NAME "RTL8822CU-Drop"
#endif

    snprintf(r->instance, sizeof(r->instance), "%s",
             (instance && *instance) ? instance : AIRDROP_DEFAULT_INSTANCE_NAME);
    snprintf(r->display_name, sizeof(r->display_name), "%s",
             (display_name && *display_name) ? display_name
                                             : AIRDROP_DEFAULT_INSTANCE_NAME);
    r->on_peer = on_peer;
    r->ctx = ctx;

    int fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (fd < 0) {
        set_err(err, err_cap, "mDNS socket failed");
        free(r);
        return NULL;
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes));
#endif
    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &yes, sizeof(yes));
    setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &ifindex, sizeof(ifindex));
    unsigned char loop0 = 0;
    setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &loop0, sizeof(loop0));

    struct sockaddr_in6 bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin6_family = AF_INET6;
    bind_addr.sin6_port = htons(5353);
    bind_addr.sin6_addr = in6addr_any;
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "mDNS bind :5353 failed: %s",
                 strerror(errno));
        set_err(err, err_cap, msg);
        APP_SOCK_CLOSE(fd);
        free(r);
        return NULL;
    }
    struct ipv6_mreq mreq;
    memset(&mreq, 0, sizeof(mreq));
    inet_pton(AF_INET6, "ff02::fb", &mreq.ipv6mr_multiaddr);
    mreq.ipv6mr_interface = (unsigned int)ifindex;
    if (setsockopt(fd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq, sizeof(mreq)) < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "mDNS join ff02::fb failed: %s",
                 strerror(errno));
        set_err(err, err_cap, msg);
        APP_SOCK_CLOSE(fd);
        free(r);
        return NULL;
    }
    APP_SOCK_NONBLOCK(fd);
    r->fd = fd;
    (void)airdrop_mdns_set_ipv6(ipv6);
    r->next_announce_ms = now_ms(); /* announce immediately */
    r->next_query_ms = now_ms() + 500; /* browse peers actively */
    return r;
}

void mdns_responder_stop(struct mdns_responder *r)
{
    if (!r)
        return;
    if (r->fd >= 0)
        APP_SOCK_CLOSE(r->fd);
    free(r);
}

int mdns_responder_poll(struct mdns_responder *r)
{
    if (!r || r->fd < 0)
        return 0;
    int handled = 0;
    uint8_t self_mac[6];
    (void)awdl_bridge_linklocal_to_mac(r->ipv6, self_mac);
    for (int i = 0; i < 8; i++) {
        uint8_t pkt[2048];
        struct sockaddr_in6 src;
        socklen_t slen = sizeof(src);
        ssize_t n = recvfrom(r->fd, pkt, sizeof(pkt), 0,
                             (struct sockaddr *)&src, &slen);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            break;
        }
        if (n < 12)
            continue;
        if (memcmp(&src.sin6_addr, r->ipv6, 16) == 0)
            continue;
        uint16_t qd = (uint16_t)((pkt[4] << 8) | pkt[5]);
        uint16_t an = (uint16_t)((pkt[6] << 8) | pkt[7]);
        if (qd == 0 && an == 0)
            continue;
        struct airdrop_mdns_info info;
        bool is_query = (pkt[2] & 0x80) == 0;
        if (airdrop_mdns_parse(pkt, (size_t)n, &info) == 0) {
            if (!is_query && info.instance[0] && r->on_peer) {
                uint8_t mac[6];
                bool have_mac = false;
                if (info.has_ipv6 &&
                    awdl_bridge_linklocal_to_mac(info.ipv6, mac))
                    have_mac = true;
                else if (awdl_bridge_linklocal_to_mac(src.sin6_addr.s6_addr,
                                                      mac))
                    have_mac = true;
                if (have_mac && memcmp(mac, self_mac, 6) != 0) {
                    fprintf(stderr,
                            "[airdropd] mDNS peer %02x:%02x:%02x:%02x:%02x:%02x \"%s\" port=%u raw_port=%u v6=%d an=%u ar=%u\n",
                            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                            info.instance, info.port ? info.port : r->port,
                            (unsigned)info.port, info.has_ipv6 ? 1 : 0,
                            (unsigned)((pkt[6] << 8) | pkt[7]),
                            (unsigned)((pkt[10] << 8) | pkt[11]));
                    r->on_peer(mac, info.instance, info.port, r->ctx);
                }
            }
        }
        if (!is_query)
            continue;
        /* Does the query mention _airdrop or our service_id? */
        bool relevant = false;
        if (info.service[0] &&
            strcmp(info.service, "_airdrop._tcp.local") == 0)
            relevant = true;
        if (mem_find(pkt, (size_t)n, "_airdrop", 8) != NULL ||
            mem_find(pkt, (size_t)n, r->instance, strlen(r->instance)) != NULL)
            relevant = true;
        if (!relevant)
            continue;
        fprintf(stderr, "[airdropd] mDNS query from %s (service=%s)\n",
                inet_ntop(AF_INET6, &src.sin6_addr, (char[64]){0}, 64),
                info.service[0] ? info.service : "?");
        uint8_t resp[1024];
        size_t rlen = airdrop_mdns_build_service_response(
            resp, sizeof(resp), r->instance, r->port, r->ipv6, 1019,
            r->display_name);
        if (rlen) {
            r->next_announce_ms = now_ms() + 2000;
            (void)send_mcast(r, resp, rlen);
            /* Honor QU (unicast-response) bit and also reply directly to the
             * querier's source; Apple sends with QU on shared media. */
            struct sockaddr_in6 dst = src;
            if (dst.sin6_port == 0)
                dst.sin6_port = htons(5353);
            dst.sin6_scope_id = (uint32_t)r->ifindex;
            (void)sendto(r->fd, resp, rlen, 0, (struct sockaddr *)&dst,
                         sizeof(dst));
            handled++;
        }
    }
    uint64_t now = now_ms();
    if (now >= r->next_query_ms) {
        r->next_query_ms = now + 2000;
        uint8_t q[128];
        size_t qlen = airdrop_mdns_build_query(q, sizeof(q),
                                               "_airdrop._tcp.local");
        if (qlen) {
            int rc = send_mcast(r, q, qlen);
            static unsigned qn;
            if (++qn <= 4 || rc)
                fprintf(stderr, "[mdns] query #%u len=%u rc=%d errno=%d\n",
                        qn, (unsigned)qlen, rc, rc ? errno : 0);
        }
    }
    if (now >= r->next_announce_ms) {
        r->next_announce_ms = now + 2000;
        uint8_t ann[1024];
        size_t alen = airdrop_mdns_build_service_response(
            ann, sizeof(ann), r->instance, r->port, r->ipv6, 1019,
            r->display_name);
        if (alen) {
            int rc = send_mcast(r, ann, alen);
            static unsigned attempts;
            if (++attempts <= 6 || rc || attempts % 10 == 0)
                fprintf(stderr, "[mdns] announce #%u len=%u rc=%d errno=%d\n",
                        attempts, (unsigned)alen, rc, rc ? errno : 0);
        }
    }
    return handled;
}
