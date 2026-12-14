#include "opendrop_client.h"
#include "airdrop_archive.h"
#include "airdrop_crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int bp_add_int64(struct bp *b, uint64_t v)
{
    size_t off;
    if (bp_begin(b, &off) != 0)
        return -1;
    uint8_t buf[9];
    buf[0] = 0x13;
    put_be64(&buf[1], v);
    if (bp_append(b, buf, sizeof(buf)) != 0)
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
    const char *sender = sender_name && sender_name[0] ? sender_name : "D1s";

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

    int fk[6], fv[6];
    fk[0] = bp_add_string(&b, "FileName");
    fv[0] = bp_add_string(&b, filename);
    fk[1] = bp_add_string(&b, "FileType");
    fv[1] = bp_add_string(&b, uniform_type(filename));
    fk[2] = bp_add_string(&b, "FileSize");
    fv[2] = bp_add_int64(&b, size);
    char bom[520];
    snprintf(bom, sizeof(bom), "./%s", filename);
    fk[3] = bp_add_string(&b, "FileBomPath");
    fv[3] = bp_add_string(&b, bom);
    fk[4] = bp_add_string(&b, "FileIsDirectory");
    fv[4] = bp_add_bool(&b, 0);
    fk[5] = bp_add_string(&b, "ShouldConvertMediaFormats");
    fv[5] = bp_add_bool(&b, 0);
    int file_dict = bp_add_dict(&b, fk, fv, 6);
    int files_arr = bp_add_array(&b, &file_dict, 1);
    int items_arr = bp_add_array(&b, NULL, 0);

    int tk[9], tv[9];
    tk[0] = bp_add_string(&b, "TransferID");
    tv[0] = tid_dict;
    tk[1] = bp_add_string(&b, "TransferType");
    tv[1] = tt_dict;
    tk[2] = bp_add_string(&b, "SenderID");
    tv[2] = bp_add_string(&b, sid);
    tk[3] = bp_add_string(&b, "BundleID");
    tv[3] = bp_add_string(&b, "com.apple.finder");
    tk[4] = bp_add_string(&b, "SenderComputerName");
    tv[4] = bp_add_string(&b, sender);
    tk[5] = bp_add_string(&b, "SenderModelName");
    tv[5] = bp_add_string(&b, "MacBookPro18,3");
    tk[6] = bp_add_string(&b, "Items");
    tv[6] = items_arr;
    tk[7] = bp_add_string(&b, "Files");
    tv[7] = files_arr;
    tk[8] = bp_add_string(&b, "ConvertMediaFormats");
    tv[8] = bp_add_bool(&b, 0);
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

static int http_read_response(const struct opendrop_transport_ops *t,
                              int *status)
{
    char buf[4096];
    size_t len = 0;
    const char *end = NULL;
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
    *status = parse_status(buf, len);
    if (*status < 0)
        return -1;
    size_t hdr_len = (size_t)(end - buf);
    size_t clen = 0;
    if (find_header_value(buf, hdr_len, "Content-Length", &clen) != 0)
        return 0;
    size_t have = len - hdr_len;
    while (have < clen) {
        size_t got = 0;
        char scratch[1024];
        size_t want = clen - have;
        if (want > sizeof(scratch))
            want = sizeof(scratch);
        if (t->recv(t->priv, scratch, want, &got) != 0 || got == 0)
            break;
        have += got;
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
                     "POST /Discover HTTP/1.1\r\nHost: airdrop.local\r\n"
                     "User-Agent: AirDrop/1.0\r\n"
                     "Content-Type: application/octet-stream\r\n"
                     "Content-Length: %zu\r\n\r\n", total);
    int rc = send_all(t, head, (size_t)n) || send_all(t, body, total) ? -1 : 0;
    int status = 0;
    if (rc == 0 && http_read_response(t, &status) != 0)
        rc = -1;
    t->close(t->priv);
    if (rc != 0)
        return -1;
    return status == 200 ? 0 : -1;
}

struct chunk_sink {
    const struct opendrop_transport_ops *t;
    uint8_t buf[65536];
    size_t used;
    bool failed;
};

static int chunk_flush(struct chunk_sink *c)
{
    if (c->failed)
        return -1;
    if (c->used == 0)
        return 0;
    char line[32];
    int l = snprintf(line, sizeof(line), "%zx\r\n", c->used);
    if (send_all(c->t, line, (size_t)l) != 0 ||
        send_all(c->t, c->buf, c->used) != 0 ||
        send_all(c->t, "\r\n", 2) != 0) {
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
        size_t room = sizeof(c->buf) - c->used;
        size_t take = len < room ? len : room;
        memcpy(c->buf + c->used, p, take);
        c->used += take;
        p += take;
        len -= take;
        if (c->used == sizeof(c->buf) && chunk_flush(c) != 0)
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
    uint8_t ask[2048];
    size_t ask_len = 0;
    char ask_tid[37];
    make_transfer_id(ask_tid);
    if (build_ask_tid(ask, sizeof(ask), &ask_len, sender_name, filename,
                      file_size, ask_tid) != 0)
        return -1;
    if (t->connect(t->priv, peer, port) != 0)
        return -1;

    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    char head[384];
    int n = snprintf(head, sizeof(head),
                     "POST /Ask HTTP/1.1\r\nHost: airdrop.local\r\n"
                     "User-Agent: AirDrop/1.0\r\nConnection: keep-alive\r\n"
                     "Content-Type: application/octet-stream\r\n"
                     "Content-Length: %zu\r\n\r\n", ask_len);
    int status = 0;
    if (n >= 0 && send_all(t, head, (size_t)n) == 0 &&
        send_all(t, ask, ask_len) == 0 &&
        http_read_response(t, &status) == 0) {
        if (status != 200) {
            res = OPENDROP_SEND_DECLINED;
        } else {
            n = snprintf(head, sizeof(head),
                         "POST /Upload HTTP/1.1\r\nHost: airdrop.local\r\n"
                         "User-Agent: AirDrop/1.0\r\nConnection: keep-alive\r\n"
                         "TotalBytes: %llu\r\n"
                         "Content-Type: application/x-dvzip\r\n"
                         "TransferID: %s\r\n"
                         "Transfer-Encoding: chunked\r\n\r\n",
                         (unsigned long long)file_size, ask_tid);
            struct chunk_sink *chunks = NULL;
            struct airdrop_dvzip_writer *dv = NULL;
            if (n >= 0 && send_all(t, head, (size_t)n) == 0) {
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
                    int ok = airdrop_dvzip_writer_init(dv, &dv_sink) == 0 &&
                             airdrop_cpio_begin(&cpio_sink, filename,
                                                file_size, &written) == 0;
                    uint8_t buf[65536];
                    while (ok && remaining) {
                        size_t want = remaining > sizeof(buf)
                                          ? sizeof(buf)
                                          : (size_t)remaining;
                        size_t got = 0;
                        if (reader->read(reader->ctx, buf, want, &got) != 0 ||
                            got == 0 || got > want) {
                            ok = 0;
                            break;
                        }
                        if (airdrop_cpio_write(&cpio_sink, &written, buf,
                                               got) != 0) {
                            ok = 0;
                            break;
                        }
                        remaining -= got;
                    }
                    if (ok && airdrop_cpio_end(&cpio_sink, &written) != 0)
                        ok = 0;
                    if (ok && airdrop_dvzip_writer_finish(dv) != 0)
                        ok = 0;
                    if (ok && chunk_finish(chunks) != 0)
                        ok = 0;
                    if (ok && http_read_response(t, &status) == 0 &&
                        status == 200)
                        res = OPENDROP_SEND_OK;
                }
            }
            free(chunks);
            free(dv);
        }
    }
    t->close(t->priv);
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

struct file_reader_ctx {
    FILE *f;
};

static int file_reader_read(void *ctx, void *buf, size_t cap, size_t *out_len)
{
    struct file_reader_ctx *f = ctx;
    size_t n = fread(buf, 1, cap, f->f);
    *out_len = n;
    return ferror(f->f) ? -1 : 0;
}

int opendrop_client_send_path(const uint8_t peer[6], uint16_t port,
                              const char *sender_name, const char *filename,
                              const char *path, uint64_t file_size,
                              const struct opendrop_transport_ops *t,
                              enum opendrop_send_result *result)
{
    if (!peer || !filename || !path || !t)
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct file_reader_ctx fc = { .f = f };
    struct opendrop_reader r = {
        .ctx = &fc,
        .read = file_reader_read,
    };
    int rc = send_file_stream(peer, port, sender_name, filename, file_size,
                              &r, t, result);
    fclose(f);
    return rc;
}
