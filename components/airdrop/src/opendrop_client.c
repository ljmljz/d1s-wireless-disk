#include "opendrop_client.h"
#include "airdrop_archive.h"
#include "airdrop_crypto.h"
#include "airdrop_icon.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#endif

#define BP_MAX_OBJ 128

struct bp {
    uint8_t *out;
    size_t cap;
    size_t len;
    size_t offs[BP_MAX_OBJ];
    int nobj;
};

static void put_be64(uint8_t *p, uint64_t v)
{
    for (int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

static int bp_reserve(struct bp *b, size_t n)
{
    if (n > b->cap - b->len)
        return -1;
    return 0;
}

static int bp_append(struct bp *b, const void *data, size_t n)
{
    if (bp_reserve(b, n) != 0)
        return -1;
    if (n)
        memcpy(b->out + b->len, data, n);
    b->len += n;
    return 0;
}

static int bp_int_marker(struct bp *b, uint64_t v)
{
    uint8_t buf[9];
    if (v <= 0xff) {
        buf[0] = 0x10;
        buf[1] = (uint8_t)v;
        return bp_append(b, buf, 2);
    }
    if (v <= 0xffff) {
        buf[0] = 0x11;
        buf[1] = (uint8_t)(v >> 8);
        buf[2] = (uint8_t)v;
        return bp_append(b, buf, 3);
    }
    if (v <= 0xffffffffu) {
        buf[0] = 0x12;
        buf[1] = (uint8_t)(v >> 24);
        buf[2] = (uint8_t)(v >> 16);
        buf[3] = (uint8_t)(v >> 8);
        buf[4] = (uint8_t)v;
        return bp_append(b, buf, 5);
    }
    buf[0] = 0x13;
    put_be64(&buf[1], v);
    return bp_append(b, buf, 9);
}

static int bp_begin(struct bp *b, size_t *off)
{
    if (b->nobj >= BP_MAX_OBJ)
        return -1;
    *off = b->len;
    return 0;
}

static int bp_end(struct bp *b, size_t off)
{
    b->offs[b->nobj] = off;
    return b->nobj++;
}

static int bp_add_string(struct bp *b, const char *s)
{
    size_t n = s ? strlen(s) : 0;
    size_t off;
    if (bp_begin(b, &off) != 0)
        return -1;
    if (n < 15) {
        uint8_t m = (uint8_t)(0x50 | n);
        if (bp_append(b, &m, 1) != 0)
            return -1;
    } else {
        uint8_t m = 0x5f;
        if (bp_append(b, &m, 1) != 0 || bp_int_marker(b, n) != 0)
            return -1;
    }
    if (bp_append(b, s, n) != 0)
        return -1;
    return bp_end(b, off);
}

static int bp_add_data(struct bp *b, const void *data, size_t n)
{
    size_t off;
    if (bp_begin(b, &off) != 0)
        return -1;
    if (n < 15) {
        uint8_t m = (uint8_t)(0x40 | n);
        if (bp_append(b, &m, 1) != 0)
            return -1;
    } else {
        uint8_t m = 0x4f;
        if (bp_append(b, &m, 1) != 0 || bp_int_marker(b, n) != 0)
            return -1;
    }
    if (n && bp_append(b, data, n) != 0)
        return -1;
    return bp_end(b, off);
}

static int bp_add_bool(struct bp *b, int v)
{
    size_t off;
    if (bp_begin(b, &off) != 0)
        return -1;
    uint8_t m = v ? 0x09 : 0x08;
    if (bp_append(b, &m, 1) != 0)
        return -1;
    return bp_end(b, off);
}

static int bp_add_array(struct bp *b, const int *refs, int count)
{
    size_t off;
    if (bp_begin(b, &off) != 0 || count > 250)
        return -1;
    if (count < 15) {
        uint8_t m = (uint8_t)(0xa0 | count);
        if (bp_append(b, &m, 1) != 0)
            return -1;
    } else {
        uint8_t m = 0xaf;
        if (bp_append(b, &m, 1) != 0 || bp_int_marker(b, (uint64_t)count) != 0)
            return -1;
    }
    for (int i = 0; i < count; i++) {
        uint8_t r = (uint8_t)refs[i];
        if (bp_append(b, &r, 1) != 0)
            return -1;
    }
    return bp_end(b, off);
}

static int bp_add_dict(struct bp *b, const int *keys, const int *vals,
                       int count)
{
    size_t off;
    if (bp_begin(b, &off) != 0 || count > 250)
        return -1;
    if (count < 15) {
        uint8_t m = (uint8_t)(0xd0 | count);
        if (bp_append(b, &m, 1) != 0)
            return -1;
    } else {
        uint8_t m = 0xdf;
        if (bp_append(b, &m, 1) != 0 || bp_int_marker(b, (uint64_t)count) != 0)
            return -1;
    }
    for (int i = 0; i < count; i++) {
        uint8_t r = (uint8_t)keys[i];
        if (bp_append(b, &r, 1) != 0)
            return -1;
    }
    for (int i = 0; i < count; i++) {
        uint8_t r = (uint8_t)vals[i];
        if (bp_append(b, &r, 1) != 0)
            return -1;
    }
    return bp_end(b, off);
}

static int bp_finalize(struct bp *b, uint8_t *file, size_t cap, int top,
                       size_t *out_len)
{
    if (!b || !file || !out_len || b->nobj <= 0 || b->nobj > 255)
        return -1;
    size_t off_table = 8 + b->len;
    uint8_t osz = off_table <= 0xff ? 1 : off_table <= 0xffff ? 2 : 4;
    if (osz == 4 && off_table > 0xffffffffu)
        return -1;
    size_t total = off_table + (size_t)b->nobj * osz + 32;
    if (total > cap)
        return -1;
    memcpy(file, "bplist00", 8);
    size_t p = off_table;
    for (int i = 0; i < b->nobj; i++) {
        uint64_t v = 8 + b->offs[i];
        if (osz == 1) {
            file[p++] = (uint8_t)v;
        } else if (osz == 2) {
            file[p++] = (uint8_t)(v >> 8);
            file[p++] = (uint8_t)v;
        } else {
            file[p++] = (uint8_t)(v >> 24);
            file[p++] = (uint8_t)(v >> 16);
            file[p++] = (uint8_t)(v >> 8);
            file[p++] = (uint8_t)v;
        }
    }
    uint8_t *tr = file + total - 32;
    memset(tr, 0, 32);
    tr[6] = osz;
    tr[7] = 1;
    put_be64(&tr[8], (uint64_t)b->nobj);
    put_be64(&tr[16], (uint64_t)top);
    put_be64(&tr[24], (uint64_t)off_table);
    *out_len = total;
    return 0;
}

static int ci_equal(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char x = (unsigned char)*a++;
        unsigned char y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z')
            x = (unsigned char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = (unsigned char)(y - 'A' + 'a');
        if (x != y)
            return 0;
    }
    return *a == 0 && *b == 0;
}

static const char *uniform_type(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return "public.data";
    if (ci_equal(dot, ".jpg") || ci_equal(dot, ".jpeg"))
        return "public.jpeg";
    if (ci_equal(dot, ".png")) return "public.png";
    if (ci_equal(dot, ".heic")) return "public.heic";
    if (ci_equal(dot, ".gif")) return "com.compuserve.gif";
    if (ci_equal(dot, ".mov")) return "com.apple.quicktime-movie";
    if (ci_equal(dot, ".mp4")) return "public.mpeg-4";
    if (ci_equal(dot, ".m4v")) return "com.apple.m4v-video";
    if (ci_equal(dot, ".mp3")) return "public.mp3";
    if (ci_equal(dot, ".pdf")) return "com.adobe.pdf";
    if (ci_equal(dot, ".txt")) return "public.plain-text";
    if (ci_equal(dot, ".zip")) return "public.zip-archive";
    return "public.data";
}

static void make_transfer_id(char out[37])
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t r[16] = { 0 };
    (void)airdrop_crypto_random(r, sizeof(r));
    r[6] = (uint8_t)((r[6] & 0x0f) | 0x40);
    r[8] = (uint8_t)((r[8] & 0x3f) | 0x80);
    int p = 0;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            out[p++] = '-';
        out[p++] = hex[r[i] >> 4];
        out[p++] = hex[r[i] & 0x0f];
    }
    out[p] = 0;
}

static int build_ask_tid(uint8_t *out, size_t cap, size_t *out_len,
                         const char *sender_name, const char *filename,
                         uint64_t size, const char *tid)
{
    (void)size; /* FCM363/Apple sender omits FileSize; /Upload carries TotalBytes. */
    if (!out || !out_len || !filename || !tid || cap < 128)
        return -1;
    char sid[13];
    uint8_t rnd[6] = { 0 };
    (void)airdrop_crypto_random(rnd, sizeof(rnd));
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 6; i++) {
        sid[i * 2] = hex[rnd[i] >> 4];
        sid[i * 2 + 1] = hex[rnd[i] & 0x0f];
    }
    sid[12] = 0;
    const char *sender = sender_name && sender_name[0] ? sender_name : "WirelessDisk";

    struct bp b;
    memset(&b, 0, sizeof(b));
    b.out = out + 8;
    b.cap = cap - 8;

    int k = bp_add_string(&b, "id");
    int v = bp_add_string(&b, tid);
    int tid_dict = bp_add_dict(&b, &k, &v, 1);

    int kft = bp_add_string(&b, "files");
    int vft = bp_add_dict(&b, NULL, NULL, 0);
    int tt_dict = bp_add_dict(&b, &kft, &vft, 1);

    int fk[5], fv[5];
    fk[0] = bp_add_string(&b, "FileName");
    fv[0] = bp_add_string(&b, filename);
    fk[1] = bp_add_string(&b, "FileType");
    fv[1] = bp_add_string(&b, uniform_type(filename));
    char bom[520];
    snprintf(bom, sizeof(bom), "./%s", filename);
    fk[2] = bp_add_string(&b, "FileBomPath");
    fv[2] = bp_add_string(&b, bom);
    fk[3] = bp_add_string(&b, "FileIsDirectory");
    fv[3] = bp_add_bool(&b, 0);
    fk[4] = bp_add_string(&b, "ConvertMediaFormats");
    fv[4] = bp_add_bool(&b, 0);
    int file_dict = bp_add_dict(&b, fk, fv, 5);
    int files_arr = bp_add_array(&b, &file_dict, 1);

    int tk[9], tv[9];
    tk[0] = bp_add_string(&b, "TransferID");
    tv[0] = tid_dict;
    tk[1] = bp_add_string(&b, "TransferType");
    tv[1] = tt_dict;
    tk[2] = bp_add_string(&b, "SenderID");
    tv[2] = bp_add_string(&b, sid);
    tk[3] = bp_add_string(&b, "SenderModelName");
    tv[3] = bp_add_string(&b, "WirelessDisk");
    tk[4] = bp_add_string(&b, "BundleID");
    tv[4] = bp_add_string(&b, "com.apple.finder");
    tk[5] = bp_add_string(&b, "ConvertMediaFormats");
    tv[5] = bp_add_bool(&b, 0);
    tk[6] = bp_add_string(&b, "SenderComputerName");
    tv[6] = bp_add_string(&b, sender);
    tk[7] = bp_add_string(&b, "Files");
    tv[7] = files_arr;
    tk[8] = bp_add_string(&b, "FileIcon");
    tv[8] = bp_add_data(&b, airdrop_generic_icon, sizeof(airdrop_generic_icon));
    for (int i = 0; i < 9; i++)
        if (tk[i] < 0 || tv[i] < 0)
            return -1;
    int top = bp_add_dict(&b, tk, tv, 9);
    if (top < 0)
        return -1;
    return bp_finalize(&b, out, cap, top, out_len);
}

int opendrop_build_ask(uint8_t *out, size_t cap, size_t *out_len,
                       const char *sender_name, const char *filename,
                       uint64_t size)
{
    char tid[37];
    make_transfer_id(tid);
    return build_ask_tid(out, cap, out_len, sender_name, filename, size, tid);
}

static int send_all(const struct opendrop_transport_ops *t, const void *data,
                    size_t len)
{
    if (!t || !t->send)
        return -1;
    if (len == 0)
        return 0;
    return t->send(t->priv, data, len) == 0 ? 0 : -1;
}

static int parse_status(const char *resp, size_t len)
{
    if (len < 12 || memcmp(resp, "HTTP/", 5) != 0)
        return -1;
    const char *sp = memchr(resp, ' ', len);
    if (!sp)
        return -1;
    return atoi(sp + 1);
}

static int ci_prefix(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i];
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

static int find_header_value(const char *head, size_t len, const char *name,
                             size_t *out)
{
    size_t nl = strlen(name);
    for (size_t i = 0; i + nl + 1 <= len; i++) {
        if ((i == 0 || head[i - 1] == '\n') &&
            ci_prefix(&head[i], name, nl) &&
            head[i + nl] == ':') {
            const char *v = &head[i + nl + 1];
            while (*v == ' ' || *v == '\t')
                v++;
            *out = (size_t)strtoull(v, NULL, 10);
            return 0;
        }
    }
    return -1;
}

static bool contains_bytes(const void *hay, size_t hay_len,
                           const void *needle, size_t needle_len)
{
    if (!needle_len || needle_len > hay_len)
        return false;
    const uint8_t *h = hay;
    const uint8_t *n = needle;
    for (size_t i = 0; i + needle_len <= hay_len; i++)
        if (memcmp(h + i, n, needle_len) == 0)
            return true;
    return false;
}

struct http_resp_info {
    int status;
    bool close;
    bool chunked;
    bool has_length;
    size_t content_length;
    bool connection_close;
};

static bool header_has_token(const char *head, size_t len, const char *name,
                             const char *token)
{
    size_t nl = strlen(name);
    size_t tl = strlen(token);
    for (size_t i = 0; i + nl + 1 <= len; i++) {
        if ((i == 0 || head[i - 1] == '\n') &&
            ci_prefix(&head[i], name, nl) && head[i + nl] == ':') {
            const char *v = &head[i + nl + 1];
            size_t left = len - (size_t)(v - head);
            for (size_t j = 0; j + tl <= left; j++) {
                if (ci_prefix(&v[j], token, tl)) {
                    bool left_ok = (j == 0) ||
                                   !isalnum((unsigned char)v[j - 1]);
                    bool right_ok = (j + tl >= left) ||
                                    !isalnum((unsigned char)v[j + tl]);
                    if (left_ok && right_ok)
                        return true;
                }
            }
            return false;
        }
    }
    return false;
}

static int http_read_response_ex(const struct opendrop_transport_ops *t,
                                 struct http_resp_info *info,
                                 const char *tag)
{
    char buf[4096];
    size_t len = 0;
    const char *end = NULL;
    memset(info, 0, sizeof(*info));
    info->status = -1;
    while (len < sizeof(buf)) {
        size_t got = 0;
        if (!t->recv || t->recv(t->priv, buf + len, sizeof(buf) - len,
                                &got) != 0)
            return -1;
        if (got == 0)
            return -1;
        len += got;
        for (size_t i = 0; i + 4 <= len; i++) {
            if (memcmp(&buf[i], "\r\n\r\n", 4) == 0) {
                end = &buf[i + 4];
                break;
            }
        }
        if (end)
            break;
    }
    if (!end)
        return -1;
    info->status = parse_status(buf, len);
    if (info->status < 0)
        return -1;
    size_t hdr_len = (size_t)(end - buf);
    size_t clen = 0;
    info->has_length = find_header_value(buf, hdr_len, "Content-Length", &clen) == 0;
    info->content_length = info->has_length ? clen : 0;
    info->chunked = header_has_token(buf, hdr_len, "Transfer-Encoding", "chunked");
    info->connection_close = header_has_token(buf, hdr_len, "Connection", "close");
    info->close = info->connection_close || (!info->chunked && !info->has_length);
    {
        /* Log status line and framing without dumping a long plist body. */
        size_t line = 0;
        while (line < hdr_len && buf[line] != '\r' && buf[line] != '\n')
            line++;
        if (line > 80)
            line = 80;
        fprintf(stderr,
                "[opendrop] send %s status=%d close=%d conn_close=%d "
                "chunked=%d clen=%zu line=\"%.*s\"\n",
                tag, info->status, info->close ? 1 : 0,
                info->connection_close ? 1 : 0, info->chunked ? 1 : 0,
                info->content_length, (int)line, buf);
    }
    size_t have = len - hdr_len;
    if (info->chunked) {
        /* Replies here are tiny plists. Read until the terminating chunk. */
        while (len < sizeof(buf)) {
            bool done = false;
            if (contains_bytes(buf + hdr_len, len - hdr_len, "\r\n0\r\n\r\n", 7) ||
                (len - hdr_len >= 5 &&
                 memcmp(buf + hdr_len, "0\r\n\r\n", 5) == 0)) {
                done = true;
            }
            if (done)
                break;
            size_t got = 0;
            if (t->recv(t->priv, buf + len, sizeof(buf) - len, &got) != 0 ||
                got == 0)
                break;
            len += got;
        }
    } else if (info->has_length) {
        while (have < info->content_length) {
            size_t got = 0;
            char scratch[1024];
            size_t want = info->content_length - have;
            if (want > sizeof(scratch))
                want = sizeof(scratch);
            if (t->recv(t->priv, scratch, want, &got) != 0 || got == 0)
                break;
            have += got;
        }
    }
    return 0;
}

int opendrop_client_discover(const uint8_t peer[6], uint16_t port,
                             const struct opendrop_transport_ops *t)
{
    if (!peer || !t || !t->connect || !t->close)
        return -1;
    if (t->connect(t->priv, peer, port) != 0)
        return -1;
    uint8_t body[64];
    memset(body, 0, sizeof(body));
    memcpy(body, "bplist00", 8);
    body[8] = 0xd0;
    /* 1 object at offset 8, 1-byte offset table, top object 0. */
    size_t total = 8 + 1 + 1 + 32;
    memset(body + 9, 0, sizeof(body) - 9);
    body[9] = 8;
    uint8_t *tr = body + 10;
    tr[6] = 1;
    tr[7] = 1;
    put_be64(&tr[8], 1);
    put_be64(&tr[16], 0);
    put_be64(&tr[24], 9);
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "POST /Discover HTTP/1.1\r\n"
                     "User-Agent: AirDrop/1.0\r\n"
                     "Connection: close\r\n"
                     "Content-Length: %zu\r\n\r\n", total);
    int rc = send_all(t, head, (size_t)n) || send_all(t, body, total) ? -1 : 0;
    struct http_resp_info info;
    if (rc == 0 && http_read_response_ex(t, &info, "/Discover") != 0)
        rc = -1;
    t->close(t->priv);
    if (rc != 0)
        return -1;
    return (info.status >= 200 && info.status < 300) ? 0 : -1;
}

/* Keep chunk header + payload + CRLF inside one TLS record.  The chunk size
 * is chosen so the record payload is 16320 bytes: a multiple of 64 bytes, so
 * every 4 KiB CE AES-CTR chunk (including the final 4032-byte one) can write
 * directly into the 64-byte aligned TLS out_msg buffer without a bounce copy
 * or software tail.  "3fb8\r\n" + 16312 + "\r\n" = 16320. */
#define OPENDROP_UPLOAD_CHUNK 16312u
#define OPENDROP_CHUNK_PREFIX 8u

struct chunk_sink {
    const struct opendrop_transport_ops *t;
    uint8_t wire[OPENDROP_CHUNK_PREFIX + OPENDROP_UPLOAD_CHUNK + 2];
    size_t used;
    bool failed;
};

static uint8_t *chunk_payload(struct chunk_sink *c)
{
    return c->wire + OPENDROP_CHUNK_PREFIX;
}

static int chunk_flush(struct chunk_sink *c)
{
    if (c->failed)
        return -1;
    if (c->used == 0)
        return 0;
    char line[16];
    int l = snprintf(line, sizeof(line), "%zx\r\n", c->used);
    if (l <= 0 || (size_t)l > OPENDROP_CHUNK_PREFIX) {
        c->failed = true;
        return -1;
    }
    uint8_t *payload = chunk_payload(c);
    uint8_t *start = payload - (size_t)l;
    memcpy(start, line, (size_t)l);
    payload[c->used] = '\r';
    payload[c->used + 1] = '\n';
    if (send_all(c->t, start, (size_t)l + c->used + 2) != 0) {
        c->failed = true;
        return -1;
    }
    c->used = 0;
    return 0;
}

static int chunk_write(void *ctx, const void *data, size_t len)
{
    struct chunk_sink *c = ctx;
    const uint8_t *p = data;
    if (c->failed)
        return -1;
    while (len) {
        size_t room = OPENDROP_UPLOAD_CHUNK - c->used;
        size_t take = len < room ? len : room;
        memcpy(chunk_payload(c) + c->used, p, take);
        c->used += take;
        p += take;
        len -= take;
        if (c->used == OPENDROP_UPLOAD_CHUNK && chunk_flush(c) != 0)
            return -1;
    }
    return 0;
}

static int chunk_finish(struct chunk_sink *c)
{
    if (chunk_flush(c) != 0)
        return -1;
    if (send_all(c->t, "0\r\n\r\n", 5) != 0) {
        c->failed = true;
        return -1;
    }
    return 0;
}

static int dvzip_sink_write(void *ctx, const void *data, size_t len)
{
    return airdrop_dvzip_writer_write((struct airdrop_dvzip_writer *)ctx,
                                      data, len);
}

static void make_sender_credentials(char pseudonym[32], char push[65])
{
    uint8_t r[48];
    static const char b64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    (void)airdrop_crypto_random(r, sizeof(r));
    char *p = pseudonym;
    memcpy(p, "pseud:", 6);
    p += 6;
    for (int i = 0; i < 16; i += 3) {
        uint32_t v = (uint32_t)r[i] << 16;
        if (i + 1 < 16)
            v |= (uint32_t)r[i + 1] << 8;
        if (i + 2 < 16)
            v |= (uint32_t)r[i + 2];
        *p++ = b64[(v >> 18) & 63];
        *p++ = b64[(v >> 12) & 63];
        if (i + 1 < 16)
            *p++ = b64[(v >> 6) & 63];
        if (i + 2 < 16)
            *p++ = b64[v & 63];
    }
    while (p > pseudonym + 6 && p[-1] == '=')
        p--;
    *p = 0;
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 32; i++) {
        push[i * 2] = hex[r[16 + i] >> 4];
        push[i * 2 + 1] = hex[r[16 + i] & 0x0f];
    }
    push[64] = 0;
}

static int send_file_stream(const uint8_t peer[6], uint16_t port,
                            const char *sender_name, const char *filename,
                            uint64_t file_size,
                            const struct opendrop_reader *reader,
                            const struct opendrop_transport_ops *t,
                            enum opendrop_send_result *result)
{
    if (result)
        *result = OPENDROP_SEND_FAILED;
    if (!peer || !filename || !reader || !reader->read || !t ||
        !t->connect || !t->close)
        return -1;
    fprintf(stderr,
            "[opendrop] send start peer=%02x:%02x:%02x:%02x:%02x:%02x "
            "port=%u file=\"%s\" size=%llu\n",
            peer[0], peer[1], peer[2], peer[3], peer[4], peer[5],
            (unsigned)port, filename, (unsigned long long)file_size);
    uint64_t archive_len = airdrop_cpio_total_len(filename, file_size);
    if (!archive_len) {
        fprintf(stderr, "[opendrop] send invalid archive size\n");
        return -1;
    }
    uint64_t wire_len = airdrop_dvzip_body_len(archive_len);
    char ask_tid[37];
    make_transfer_id(ask_tid);
    const size_t ask_cap = 16384;
    uint8_t *ask = malloc(ask_cap);
    if (!ask) {
        fprintf(stderr, "[opendrop] send ask alloc failed\n");
        return -1;
    }
    size_t ask_len = 0;
    if (build_ask_tid(ask, ask_cap, &ask_len, sender_name, filename,
                      file_size, ask_tid) != 0) {
        fprintf(stderr, "[opendrop] send build /Ask failed\n");
        free(ask);
        return -1;
    }
    char pseudonym[32], push[65];
    make_sender_credentials(pseudonym, push);

    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    struct http_resp_info ask_info, up_info;
    memset(&ask_info, 0, sizeof(ask_info));
    memset(&up_info, 0, sizeof(up_info));
    up_info.status = -1;

    /* Apple's sender performs /Discover first, then opens a fresh connection
     * for /Ask and reuses that accepted connection for /Upload. */
    int drc = opendrop_client_discover(peer, port, t);
    fprintf(stderr, "[opendrop] send /Discover rc=%d\n", drc);

    if (t->connect(t->priv, peer, port) != 0) {
        fprintf(stderr, "[opendrop] send connect failed\n");
        free(ask);
        return -1;
    }
    fprintf(stderr, "[opendrop] send connect ok tid=%s ask_len=%zu "
            "archive=%llu wire=%llu\n", ask_tid, ask_len,
            (unsigned long long)archive_len, (unsigned long long)wire_len);

    char head[512];
    int n = snprintf(head, sizeof(head),
                     "POST /Ask HTTP/1.1\r\n"
                     "User-Agent: AirDrop/1.0\r\n"
                     "Connection: keep-alive\r\n"
                     "Content-Length: %zu\r\n\r\n", ask_len);
    int ask_sent = n >= 0 && send_all(t, head, (size_t)n) == 0 &&
                   send_all(t, ask, ask_len) == 0;
    int ask_resp = ask_sent &&
                   http_read_response_ex(t, &ask_info, "/Ask") == 0;
    fprintf(stderr, "[opendrop] send /Ask sent=%d resp=%d status=%d close=%d\n",
            ask_sent, ask_resp, ask_resp ? ask_info.status : -1,
            ask_resp ? (ask_info.close ? 1 : 0) : -1);
    if (ask_resp) {
        if (ask_info.status != 200) {
            res = OPENDROP_SEND_DECLINED;
        } else {
            if (ask_info.close) {
                fprintf(stderr, "[opendrop] send ask connection closed; reconnect upload\n");
                t->close(t->priv);
                if (t->connect(t->priv, peer, port) != 0) {
                    fprintf(stderr, "[opendrop] send upload reconnect failed\n");
                    goto done;
                }
            }
            n = snprintf(head, sizeof(head),
                         "POST /Upload HTTP/1.1\r\n"
                         "User-Agent: AirDrop/1.0\r\n"
                         "TotalBytes: %llu\r\n"
                         "Content-Type: application/x-dvzip\r\n"
                         "SenderPseudonym: %s\r\n"
                         "SenderPushToken: %s\r\n"
                         "TransferID: %s\r\n"
                         "Connection: close\r\n"
                         "Transfer-Encoding: chunked\r\n\r\n",
                         (unsigned long long)wire_len, pseudonym, push,
                         ask_tid);
            struct chunk_sink *chunks = NULL;
            struct airdrop_dvzip_writer *dv = NULL;
            int up_hdr = n >= 0 && send_all(t, head, (size_t)n) == 0;
            fprintf(stderr, "[opendrop] send /Upload header=%d totalbytes=%llu\n",
                    up_hdr, (unsigned long long)wire_len);
            if (up_hdr) {
                chunks = calloc(1, sizeof(*chunks));
                dv = calloc(1, sizeof(*dv));
                if (chunks && dv) {
                    chunks->t = t;
                    struct airdrop_byte_sink dv_sink = {
                        .write = chunk_write,
                        .ctx = chunks,
                    };
                    struct airdrop_byte_sink cpio_sink = {
                        .write = dvzip_sink_write,
                        .ctx = dv,
                    };
                    uint64_t written = 0;
                    uint64_t remaining = file_size;
                    const char *stage = "init";
                    int ok = airdrop_dvzip_writer_init(dv, &dv_sink) == 0 &&
                             airdrop_cpio_begin(&cpio_sink, filename,
                                                file_size, &written) == 0;
                    if (!ok)
                        stage = "archive-init";
                    /* 256 KiB, 64-byte aligned: keeps the FAT read path on
                     * the batched DRAM fast path and the SD host on IDMA
                     * (no 512-byte single-sector reads, no bounce copy). */
                    static uint8_t send_io_buf[256 * 1024]
                        __attribute__((aligned(64)));
                    uint8_t *buf = send_io_buf;
                    const size_t buf_size = sizeof(send_io_buf);
                    uint64_t next_progress = 1024ull * 1024ull;
                    extern uint64_t txdiag_now_us(void);
                    extern uint64_t g_tls_write_us, g_tls_wait_us, g_tls_bytes;
                    extern uint64_t g_tls_bio_us;
                    extern uint32_t g_tls_calls, g_tls_bio_calls;
                    uint64_t up_read_us = 0, up_enc_us = 0;
                    uint64_t tls_wr0 = g_tls_write_us, tls_wait0 = g_tls_wait_us;
                    uint64_t tls_bytes0 = g_tls_bytes, tls_bio0 = g_tls_bio_us;
                    uint32_t tls_calls0 = g_tls_calls;
                    extern volatile uint64_t gcm_diag_ghash_ns, gcm_diag_ce_ns,
                        gcm_diag_sw_ns, gcm_diag_ce_bytes;
                    uint64_t g_hash0 = gcm_diag_ghash_ns, g_ce0 = gcm_diag_ce_ns;
                    uint64_t g_sw0 = gcm_diag_sw_ns, g_bytes0 = gcm_diag_ce_bytes;
                    while (ok && remaining) {
                        size_t want = remaining > buf_size
                                          ? buf_size
                                          : (size_t)remaining;
                        size_t got = 0;
                        uint64_t t1 = txdiag_now_us();
                        if (reader->read(reader->ctx, buf, want, &got) != 0 ||
                            got == 0 || got > want) {
                            stage = "read";
                            ok = 0;
                            break;
                        }
                        uint64_t t2 = txdiag_now_us();
                        up_read_us += t2 - t1;
                        if (airdrop_cpio_write(&cpio_sink, &written, buf,
                                               got) != 0) {
                            stage = "encode";
                            ok = 0;
                            break;
                        }
                        up_enc_us += txdiag_now_us() - t2;
                        remaining -= got;
                        uint64_t sent = file_size - remaining;
                        if (sent >= next_progress) {
                            fprintf(stderr,
                                    "[opendrop] send progress %llu/%llu\n",
                                    (unsigned long long)sent,
                                    (unsigned long long)file_size);
                            do {
                                next_progress += 1024ull * 1024ull;
                            } while (next_progress <= sent);
                        }
                    }
                    if (ok && airdrop_cpio_end(&cpio_sink, &written) != 0) {
                        stage = "cpio-end";
                        ok = 0;
                    }
                    if (ok && airdrop_dvzip_writer_finish(dv) != 0) {
                        stage = "dvzip-finish";
                        ok = 0;
                    }
                    if (ok && chunk_finish(chunks) != 0) {
                        stage = "chunk-finish";
                        ok = 0;
                    }
                    int up_resp = ok &&
                                  http_read_response_ex(t, &up_info, "/Upload") == 0;
                    if (!ok)
                        fprintf(stderr,
                                "[opendrop] send upload failed stage=%s "
                                "remaining=%llu chunk_failed=%d\n",
                                stage, (unsigned long long)remaining,
                                chunks->failed ? 1 : 0);
                    else if (!up_resp)
                        fprintf(stderr,
                                "[opendrop] send upload response read failed\n");
                    else if (up_info.status < 200 || up_info.status >= 300)
                        fprintf(stderr,
                                "[opendrop] send upload status=%d\n",
                                up_info.status);
                    else
                        res = OPENDROP_SEND_OK;
                    fprintf(stderr,
                            "[opendrop] send upload end ok=%d resp=%d "
                            "status=%d remaining=%llu read_ms=%llu enc_ms=%llu "
                            "tls_wr_ms=%llu tls_wait_ms=%llu tls_bio_ms=%llu "
                            "tls_calls=%u tls_kb=%llu ce_ms=%llu ghash_ms=%llu "
                            "sw_ms=%llu ce_kb=%llu\n",
                            ok, up_resp, up_resp ? up_info.status : -1,
                            (unsigned long long)remaining,
                            (unsigned long long)(up_read_us / 1000ull),
                            (unsigned long long)(up_enc_us / 1000ull),
                            (unsigned long long)((g_tls_write_us - tls_wr0) / 1000ull),
                            (unsigned long long)((g_tls_wait_us - tls_wait0) / 1000ull),
                            (unsigned long long)((g_tls_bio_us - tls_bio0) / 1000ull),
                            (unsigned)(g_tls_calls - tls_calls0),
                            (unsigned long long)((g_tls_bytes - tls_bytes0) / 1024ull),
                            (unsigned long long)((gcm_diag_ce_ns - g_ce0) / 1000000ull),
                            (unsigned long long)((gcm_diag_ghash_ns - g_hash0) / 1000000ull),
                            (unsigned long long)((gcm_diag_sw_ns - g_sw0) / 1000000ull),
                            (unsigned long long)((gcm_diag_ce_bytes - g_bytes0) / 1024ull));
                } else {
                    fprintf(stderr, "[opendrop] send alloc failed\n");
                }
            }
            free(chunks);
            free(dv);
        }
    }
done:
    t->close(t->priv);
    free(ask);
    fprintf(stderr, "[opendrop] send done res=%d\n", (int)res);
    if (result)
        *result = res;
    return res == OPENDROP_SEND_OK ? 0 : -1;
}

struct mem_reader_ctx {
    const uint8_t *data;
    size_t len;
    size_t off;
};

static int mem_reader_read(void *ctx, void *buf, size_t cap, size_t *out_len)
{
    struct mem_reader_ctx *m = ctx;
    size_t n = m->len - m->off;
    if (n > cap)
        n = cap;
    if (n)
        memcpy(buf, m->data + m->off, n);
    m->off += n;
    *out_len = n;
    return 0;
}

int opendrop_client_send_file(const uint8_t peer[6], uint16_t port,
                              const char *sender_name, const char *filename,
                              const void *data, size_t len,
                              const struct opendrop_transport_ops *t,
                              enum opendrop_send_result *result)
{
    if (!peer || !filename || (!data && len) || !t)
        return -1;
    struct mem_reader_ctx m = {
        .data = data,
        .len = len,
        .off = 0,
    };
    struct opendrop_reader r = {
        .ctx = &m,
        .read = mem_reader_read,
    };
    return send_file_stream(peer, port, sender_name, filename, (uint64_t)len,
                            &r, t, result);
}

#ifndef _WIN32
/* Read-ahead so the SD/FAT read overlaps TLS encryption/socket copies in the
 * sender thread. Two 256 KiB 64-byte-aligned slots keep the SD IDMA fast path
 * and preserve byte order. The worker gets a 256 KiB stack like the sender
 * thread: the Melis FAT/read path cannot run on a shallow pthread stack. */
#define PF_SLOTS 2
#define PF_BUF_SIZE (256u * 1024u)
static uint8_t pf_buf[PF_SLOTS][PF_BUF_SIZE] __attribute__((aligned(64)));
struct pf_ctx {
    int fd;
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int state[PF_SLOTS]; /* 0 free, 1 filling, 2 ready, 4 error */
    size_t len[PF_SLOTS];
    int wr, rd;
    int started, stop, eof;
};
static void *pf_worker(void *arg)
{
    struct pf_ctx *p = arg;
    for (;;) {
        int i;
        pthread_mutex_lock(&p->mu);
        while (!p->stop && p->state[p->wr] != 0)
            pthread_cond_wait(&p->cv, &p->mu);
        if (p->stop) {
            pthread_mutex_unlock(&p->mu);
            break;
        }
        i = p->wr;
        p->state[i] = 1;
        pthread_mutex_unlock(&p->mu);
        ssize_t n;
        do {
            n = read(p->fd, pf_buf[i], PF_BUF_SIZE);
        } while (n < 0 && errno == EINTR);
        pthread_mutex_lock(&p->mu);
        p->len[i] = n > 0 ? (size_t)n : 0;
        p->state[i] = n >= 0 ? 2 : 4;
        if (n <= 0)
            p->eof = 1;
        else
            p->wr = (p->wr + 1) % PF_SLOTS;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
        if (n <= 0)
            break;
    }
    return NULL;
}
static int pf_start(struct pf_ctx *p, int fd)
{
    memset(p, 0, sizeof(*p));
    p->fd = fd;
    if (pthread_mutex_init(&p->mu, NULL) != 0)
        return -1;
    if (pthread_cond_init(&p->cv, NULL) != 0) {
        pthread_mutex_destroy(&p->mu);
        return -1;
    }
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        pthread_cond_destroy(&p->cv);
        pthread_mutex_destroy(&p->mu);
        return -1;
    }
    pthread_attr_setstacksize(&attr, 256 * 1024);
    int rc = pthread_create(&p->th, &attr, pf_worker, p);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_cond_destroy(&p->cv);
        pthread_mutex_destroy(&p->mu);
        return -1;
    }
    p->started = 1;
    return 0;
}
static void pf_stop(struct pf_ctx *p)
{
    if (!p->started)
        return;
    pthread_mutex_lock(&p->mu);
    p->stop = 1;
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
    pthread_join(p->th, NULL);
    pthread_cond_destroy(&p->cv);
    pthread_mutex_destroy(&p->mu);
    p->started = 0;
}
static int pf_read_cb(void *ctx, void *buf, size_t cap, size_t *out_len)
{
    struct pf_ctx *p = ctx;
    pthread_mutex_lock(&p->mu);
    while ((p->state[p->rd] == 0 || p->state[p->rd] == 1) && !p->eof)
        pthread_cond_wait(&p->cv, &p->mu);
    if (p->state[p->rd] == 0 || p->state[p->rd] == 1) {
        pthread_mutex_unlock(&p->mu);
        *out_len = 0;
        return 0;
    }
    if (p->state[p->rd] == 4) {
        p->state[p->rd] = 0;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
        return -1;
    }
    size_t n = p->len[p->rd];
    if (n > cap)
        n = cap;
    if (n)
        memcpy(buf, pf_buf[p->rd], n);
    p->state[p->rd] = 0;
    p->rd = (p->rd + 1) % PF_SLOTS;
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
    *out_len = n;
    return 0;
}
#endif

struct file_reader_ctx {
#ifdef _WIN32
    FILE *f;
#else
    int fd;
    struct pf_ctx pf;
#endif
};

static int file_reader_read(void *ctx, void *buf, size_t cap, size_t *out_len)
{
    struct file_reader_ctx *f = ctx;
#ifdef _WIN32
    size_t n = fread(buf, 1, cap, f->f);
    *out_len = n;
    return ferror(f->f) ? -1 : 0;
#else
    ssize_t n = read(f->fd, buf, cap);
    if (n < 0) {
        if (errno == EINTR)
            n = 0;
        else
            return -1;
    }
    *out_len = (size_t)n;
    return 0;
#endif
}

int opendrop_client_send_path(const uint8_t peer[6], uint16_t port,
                              const char *sender_name, const char *filename,
                              const char *path, uint64_t file_size,
                              const struct opendrop_transport_ops *t,
                              enum opendrop_send_result *result)
{
    if (!peer || !filename || !path || !t)
        return -1;
#ifdef _WIN32
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct file_reader_ctx fc = { .f = f };
#else
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    struct file_reader_ctx fc;
    memset(&fc, 0, sizeof(fc));
    fc.fd = fd;
    int pf_ok = pf_start(&fc.pf, fd) == 0;
#endif
    struct opendrop_reader r = {
#ifdef _WIN32
        .ctx = &fc,
        .read = file_reader_read,
#else
        .ctx = pf_ok ? (void *)&fc.pf : (void *)&fc,
        .read = pf_ok ? pf_read_cb : file_reader_read,
#endif
    };
    int rc = send_file_stream(peer, port, sender_name, filename, file_size,
                              &r, t, result);
#ifdef _WIN32
    fclose(f);
#else
    pf_stop(&fc.pf);
    close(fd);
#endif
    return rc;
}
