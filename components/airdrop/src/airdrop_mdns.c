#include "airdrop_mdns.h"

#include <stdio.h>
#include <string.h>

#define DNS_TYPE_A 1
#define DNS_TYPE_AAAA 28
#define DNS_TYPE_PTR 12
#define DNS_TYPE_TXT 16
#define DNS_TYPE_SRV 33
#define DNS_CLASS_IN 1

static struct {
    char name[AIRDROP_MDNS_INSTANCE_MAX];
    uint16_t port;
    bool running;
    struct airdrop_mdns_peer peer[AIRDROP_MDNS_PEERS_MAX];
    int peer_count;
} g_mdns;

static uint8_t g_ipv6[16];
static bool g_has_ipv6;

int airdrop_mdns_set_ipv6(const uint8_t addr[16])
{
    if (!addr)
        return -1;
    memcpy(g_ipv6, addr, 16);
    g_has_ipv6 = true;
    return 0;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static size_t put_name(uint8_t *buf, size_t cap, size_t pos, const char *name)
{
    const char *s = name;
    while (*s) {
        const char *dot = strchr(s, '.');
        size_t n = dot ? (size_t)(dot - s) : strlen(s);
        if (n == 0) {
            s++;
            continue;
        }
        if (n > 63 || pos + 1 + n >= cap)
            return 0;
        buf[pos++] = (uint8_t)n;
        memcpy(&buf[pos], s, n);
        pos += n;
        if (!dot)
            break;
        s = dot + 1;
    }
    if (pos >= cap)
        return 0;
    buf[pos++] = 0;
    return pos;
}

static size_t put_record(uint8_t *buf, size_t cap, size_t pos, const char *name,
                         uint16_t type, uint32_t ttl, const uint8_t *rdata,
                         uint16_t rdlen)
{
    pos = put_name(buf, cap, pos, name);
    if (!pos || pos + 10 + rdlen > cap)
        return 0;
    put16(&buf[pos], type);
    put16(&buf[pos + 2], DNS_CLASS_IN);
    put32(&buf[pos + 4], ttl);
    put16(&buf[pos + 8], rdlen);
    pos += 10;
    if (rdlen) {
        memcpy(&buf[pos], rdata, rdlen);
        pos += rdlen;
    }
    return pos;
}

static bool read_name(const uint8_t *buf, size_t len, size_t *pos,
                      char *out, size_t cap)
{
    size_t p = *pos;
    size_t o = 0;
    int jumps = 0;
    size_t next = 0;
    bool jumped = false;

    while (p < len && jumps < 16) {
        uint8_t n = buf[p];
        if ((n & 0xc0) == 0xc0) {
            if (p + 1 >= len)
                return false;
            size_t ptr = (size_t)((n & 0x3f) << 8 | buf[p + 1]);
            if (!jumped)
                next = p + 2;
            jumped = true;
            p = ptr;
            jumps++;
            continue;
        }
        if (n == 0) {
            if (!jumped)
                next = p + 1;
            if (o < cap)
                out[o] = 0;
            *pos = next;
            return true;
        }
        if (p + 1 + n > len)
            return false;
        if (o + n + 1 >= cap)
            return false;
        if (o)
            out[o++] = '.';
        memcpy(&out[o], &buf[p + 1], n);
        o += n;
        p += 1 + n;
    }
    return false;
}

static void note_instance(struct airdrop_mdns_info *info, const char *name)
{
    const char *suffix = "._airdrop._tcp.local";
    size_t n = strlen(name);
    size_t sl = strlen(suffix);
    if (n > sl && strcmp(name + n - sl, suffix) == 0) {
        size_t ilen = n - sl;
        if (ilen >= sizeof(info->instance))
            ilen = sizeof(info->instance) - 1;
        memcpy(info->instance, name, ilen);
        info->instance[ilen] = 0;
    }
}

size_t airdrop_mdns_build_announce(uint8_t *buf, size_t cap,
                                   const char *instance, uint16_t port)
{
    if (!buf || !instance || !port || cap < 64)
        return 0;
    const char *service = "_airdrop._tcp.local";
    char srv[AIRDROP_MDNS_INSTANCE_MAX * 2];
    char host[AIRDROP_MDNS_INSTANCE_MAX];
    char target[AIRDROP_MDNS_INSTANCE_MAX * 2];
    if (strlen(instance) + strlen(service) + 2 > sizeof(srv))
        return 0;
    snprintf(srv, sizeof(srv), "%s.%s", instance, service);
    snprintf(host, sizeof(host), "%s.local", instance);
    snprintf(target, sizeof(target), "%s.local", instance);

    size_t pos = 12;
    size_t q = put_name(buf, cap, pos, service);
    if (!q || q + 4 > cap)
        return 0;
    put16(&buf[q], DNS_TYPE_PTR);
    put16(&buf[q + 2], DNS_CLASS_IN);
    pos = q + 4;

    uint8_t rdata[512];
    size_t rlen = put_name(rdata, sizeof(rdata), 0, srv);
    if (!rlen)
        return 0;
    pos = put_record(buf, cap, pos, service, DNS_TYPE_PTR, 120, rdata, (uint16_t)rlen);
    if (!pos)
        return 0;

    memset(rdata, 0, 6);
    put16(&rdata[4], port);
    size_t tlen = put_name(rdata, sizeof(rdata), 6, target);
    if (!tlen)
        return 0;
    pos = put_record(buf, cap, pos, srv, DNS_TYPE_SRV, 120, rdata, (uint16_t)tlen);
    if (!pos)
        return 0;

    static const uint8_t txt[] = {10, 'f', 'l', 'a', 'g', 's', '=', '1', '0', '1', '9'};
    pos = put_record(buf, cap, pos, srv, DNS_TYPE_TXT, 120, txt, sizeof(txt));
    if (!pos)
        return 0;

    static const uint8_t ip[4] = {169, 254, 1, 1};
    pos = put_record(buf, cap, pos, host, DNS_TYPE_A, 120, ip, 4);
    if (!pos)
        return 0;

    if (g_has_ipv6) {
        pos = put_record(buf, cap, pos, host, DNS_TYPE_AAAA, 120,
                         g_ipv6, 16);
        if (!pos)
            return 0;
    }

    put16(&buf[0], 0);
    put16(&buf[2], 0x8400);
    put16(&buf[4], 1);
    put16(&buf[6], g_has_ipv6 ? 5 : 4);
    put16(&buf[8], 0);
    put16(&buf[10], 0);
    return pos;
}

size_t airdrop_mdns_build_query(uint8_t *buf, size_t cap, const char *service)
{
    if (!buf || !service || cap < 32)
        return 0;
    const char *svc = service ? service : "_airdrop._tcp.local";
    put16(&buf[0], 0);
    put16(&buf[2], 0);
    put16(&buf[4], 1);
    put16(&buf[6], 0);
    put16(&buf[8], 0);
    put16(&buf[10], 0);
    size_t pos = put_name(buf, cap, 12, svc);
    if (!pos || pos + 4 > cap)
        return 0;
    put16(&buf[pos], DNS_TYPE_PTR);
    put16(&buf[pos + 2], DNS_CLASS_IN);
    return pos + 4;
}

int airdrop_mdns_parse(const void *packet, size_t len,
                       struct airdrop_mdns_info *info)
{
    if (!packet || !info || len < 12)
        return -1;
    const uint8_t *buf = packet;
    memset(info, 0, sizeof(*info));
    uint16_t qd = get16(&buf[4]);
    uint16_t an = get16(&buf[6]);
    uint16_t ns = get16(&buf[8]);
    uint16_t ar = get16(&buf[10]);
    size_t pos = 12;
    char name[AIRDROP_MDNS_INSTANCE_MAX * 2];

    for (uint16_t i = 0; i < qd; i++) {
        if (!read_name(buf, len, &pos, name, sizeof(name)) || pos + 4 > len)
            return -1;
        if (strcmp(name, "_airdrop._tcp.local") == 0)
            copy_str(info->service, sizeof(info->service), name);
        pos += 4;
    }

    /* Apple's replies commonly carry PTR in the answer section and the SRV
     * (which holds the dynamic listener port) + TXT + AAAA in additional. */
    uint32_t records = (uint32_t)an + ns + ar;
    if (records > 256)
        records = 256;
    for (uint32_t i = 0; i < records; i++) {
        if (!read_name(buf, len, &pos, name, sizeof(name)) || pos + 10 > len)
            return -1;
        uint16_t type = get16(&buf[pos]);
        uint16_t rdlen = get16(&buf[pos + 8]);
        pos += 10;
        if (pos + rdlen > len)
            return -1;
        const uint8_t *rd = &buf[pos];
        size_t rd_pos = pos;
        if (type == DNS_TYPE_PTR) {
            size_t p = rd_pos;
            char target[AIRDROP_MDNS_INSTANCE_MAX * 2];
            if (read_name(buf, len, &p, target, sizeof(target)))
                note_instance(info, target);
        } else if (type == DNS_TYPE_SRV && rdlen >= 7 &&
                   strstr(name, "_airdrop._tcp") != NULL) {
            info->port = get16(&rd[4]);
            size_t p = rd_pos + 6;
            char target[AIRDROP_MDNS_INSTANCE_MAX * 2];
            if (read_name(buf, len, &p, target, sizeof(target))) {
                char *dot = strstr(target, "._airdrop");
                if (!dot)
                    dot = strstr(target, ".local");
                if (dot)
                    *dot = 0;
                copy_str(info->instance, sizeof(info->instance), target);
            }
        } else if (type == DNS_TYPE_TXT) {
            size_t n = rdlen;
            if (n >= sizeof(info->txt))
                n = sizeof(info->txt) - 1;
            memcpy(info->txt, rd, n);
            info->txt[n] = 0;
        } else if (type == DNS_TYPE_A && rdlen == 4) {
            memcpy(info->ipv4, rd, 4);
            info->has_ipv4 = true;
        } else if (type == DNS_TYPE_AAAA && rdlen == 16) {
            memcpy(info->ipv6, rd, 16);
            info->has_ipv6 = true;
        }
        pos += rdlen;
    }
    return 0;
}

int airdrop_mdns_handle_packet(const void *packet, size_t len,
                               void *resp, size_t cap, size_t *resp_len)
{
    if (!packet || !resp || !resp_len || len < 12)
        return -1;
    const uint8_t *buf = packet;
    if (get16(&buf[2]) & 0x8000)
        return 0;
    size_t pos = 12;
    char name[AIRDROP_MDNS_INSTANCE_MAX * 2];
    uint16_t qd = get16(&buf[4]);
    bool asked = false;
    for (uint16_t i = 0; i < qd; i++) {
        if (!read_name(buf, len, &pos, name, sizeof(name)) || pos + 4 > len)
            return -1;
        if (strcmp(name, "_airdrop._tcp.local") == 0)
            asked = true;
        pos += 4;
    }
    if (!asked)
        return 0;
    size_t n = airdrop_mdns_build_announce(resp, cap, g_mdns.name, g_mdns.port);
    if (!n)
        return -1;
    *resp_len = n;
    return 1;
}

int airdrop_mdns_note_peer(const uint8_t addr[6], const char *instance,
                           uint16_t port)
{
    if (!addr || !instance)
        return -1;
    int i;
    for (i = 0; i < g_mdns.peer_count; i++)
        if (memcmp(g_mdns.peer[i].addr, addr, 6) == 0)
            break;
    if (i < g_mdns.peer_count) {
        /* Same device can emit PTR-only records (no SRV port) interleaved
         * with the real AirDrop service SRV. Never let a port-less record
         * overwrite a valid dynamic listener port. */
        if (port == 0 && g_mdns.peer[i].port != 0)
            return 0;
    } else {
        if (g_mdns.peer_count >= AIRDROP_MDNS_PEERS_MAX)
            i = 0;
        else
            g_mdns.peer_count++;
    }
    memcpy(g_mdns.peer[i].addr, addr, 6);
    if (instance[0])
        copy_str(g_mdns.peer[i].instance, sizeof(g_mdns.peer[i].instance),
                 instance);
    if (port)
        g_mdns.peer[i].port = port;
    return 0;
}

int airdrop_mdns_get_peers(struct airdrop_mdns_peer *out, int max)
{
    if (!out || max <= 0)
        return 0;
    int n = g_mdns.peer_count < max ? g_mdns.peer_count : max;
    memcpy(out, g_mdns.peer, (size_t)n * sizeof(*out));
    return n;
}

int airdrop_mdns_init(const char *instance_name, uint16_t port)
{
    if (!instance_name || !port)
        return -1;
    copy_str(g_mdns.name, sizeof(g_mdns.name), instance_name);
    g_mdns.port = port;
    g_mdns.running = false;
    g_mdns.peer_count = 0;
    return 0;
}

int airdrop_mdns_start(void)
{
    g_mdns.running = true;
    return 0;
}

int airdrop_mdns_stop(void)
{
    g_mdns.running = false;
    return 0;
}

int airdrop_mdns_poll(void)
{
    return g_mdns.running ? 0 : -1;
}


static size_t encode_name_buf(uint8_t *out, size_t cap, const char *name)
{
    size_t p = put_name(out, cap, 0, name);
    return p;
}

static size_t put_rr(uint8_t *buf, size_t cap, size_t pos, const char *name,
                     uint16_t type, uint16_t rclass, uint32_t ttl,
                     const uint8_t *rdata, uint16_t rdlen)
{
    pos = put_name(buf, cap, pos, name);
    if (!pos || pos + 10 + rdlen > cap)
        return 0;
    put16(&buf[pos], type);
    put16(&buf[pos + 2], rclass);
    put32(&buf[pos + 4], ttl);
    put16(&buf[pos + 8], rdlen);
    pos += 10;
    if (rdlen) {
        memcpy(&buf[pos], rdata, rdlen);
        pos += rdlen;
    }
    return pos;
}

size_t airdrop_mdns_build_service_response(uint8_t *buf, size_t cap,
                                           const char *service_id,
                                           uint16_t port,
                                           const uint8_t ipv6[16],
                                           uint32_t flags,
                                           const char *display_name)
{
    if (!buf || !service_id || !*service_id || !port || !ipv6 || cap < 128)
        return 0;
    const char *service = "_airdrop._tcp.local";
    char inst[98], host[64];
    snprintf(inst, sizeof(inst), "%s.%s", service_id, service);
    snprintf(host, sizeof(host), "%s.local", service_id);

    uint8_t inst_enc[128], host_enc[80];
    size_t inst_len = encode_name_buf(inst_enc, sizeof(inst_enc), inst);
    size_t host_len = encode_name_buf(host_enc, sizeof(host_enc), host);
    if (!inst_len || !host_len)
        return 0;

    if (cap < 12)
        return 0;
    put16(&buf[0], 0);
    put16(&buf[2], 0x8400);
    put16(&buf[4], 0);
    put16(&buf[6], 5);
    put16(&buf[8], 0);
    put16(&buf[10], 0);
    size_t pos = 12;
    const uint16_t unique = 0x8001; /* CLASS_IN | CACHE_FLUSH */

    pos = put_rr(buf, cap, pos, service, DNS_TYPE_PTR, DNS_CLASS_IN, 4500,
                 inst_enc, (uint16_t)inst_len);
    if (!pos)
        return 0;

    uint8_t srv[4 + 2 + 80];
    memset(srv, 0, 4);
    put16(&srv[4], port);
    memcpy(&srv[6], host_enc, host_len);
    pos = put_rr(buf, cap, pos, inst, DNS_TYPE_SRV, unique, 120, srv,
                 (uint16_t)(6 + host_len));
    if (!pos)
        return 0;

    char txt_str[32];
    int tl = snprintf(txt_str, sizeof(txt_str), "flags=%u", (unsigned)flags);
    if (tl < 0 || tl > 255)
        return 0;
    uint8_t txt[257];
    size_t txt_used = 0;
    txt[txt_used++] = (uint8_t)tl;
    memcpy(&txt[txt_used], txt_str, (size_t)tl);
    txt_used += (size_t)tl;
    if (display_name && *display_name) {
        char dnm[256];
        int dl = snprintf(dnm, sizeof(dnm), "dnm=%.*s", 251, display_name);
        if (dl < 0 || dl > 255 || txt_used + 1 + (size_t)dl > sizeof(txt))
            return 0;
        txt[txt_used++] = (uint8_t)dl;
        memcpy(&txt[txt_used], dnm, (size_t)dl);
        txt_used += (size_t)dl;
    }
    pos = put_rr(buf, cap, pos, inst, DNS_TYPE_TXT, unique, 4500, txt,
                 (uint16_t)txt_used);
    if (!pos)
        return 0;

    pos = put_rr(buf, cap, pos, host, DNS_TYPE_AAAA, unique, 120, ipv6, 16);
    if (!pos)
        return 0;

    static const uint8_t host_types[6] = {0, 4, 0, 0, 0, 0x08};
    uint8_t nsec[128];
    if (6 + host_len + sizeof(host_types) > sizeof(nsec))
        return 0;
    memcpy(nsec, host_enc, host_len);
    memcpy(nsec + host_len, host_types, sizeof(host_types));
    pos = put_rr(buf, cap, pos, host, 47 /* NSEC */, unique, 120, nsec,
                 (uint16_t)(host_len + sizeof(host_types)));
    if (!pos)
        return 0;
    return pos;
}
