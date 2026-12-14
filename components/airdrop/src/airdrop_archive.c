#include "airdrop_archive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

struct dynbuf {
    uint8_t *p;
    size_t len;
    size_t cap;
};

static int db_reserve(struct dynbuf *b, size_t add)
{
    if (add > SIZE_MAX - b->len)
        return -1;
    size_t need = b->len + add;
    if (need <= b->cap)
        return 0;
    size_t cap = b->cap ? b->cap : 1024;
    while (cap < need) {
        if (cap > SIZE_MAX / 2)
            return -1;
        cap *= 2;
    }
    uint8_t *np = realloc(b->p, cap);
    if (!np)
        return -1;
    b->p = np;
    b->cap = cap;
    return 0;
}

static int db_append(struct dynbuf *b, const void *data, size_t len)
{
    if (db_reserve(b, len) != 0)
        return -1;
    if (len)
        memcpy(b->p + b->len, data, len);
    b->len += len;
    return 0;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void octal_field(uint8_t *p, size_t width, uint64_t value)
{
    for (size_t i = width; i > 0; i--) {
        p[i - 1] = (uint8_t)('0' + (value & 7u));
        value >>= 3;
    }
}

static int cpio_member(struct dynbuf *b, const char *name, uint32_t mode,
                       const uint8_t *data, uint64_t size, uint64_t mtime)
{
    size_t name_len = strlen(name);
    uint8_t hdr[76];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "070707", 6);
    octal_field(&hdr[18], 6, mode);       /* mode */
    octal_field(&hdr[36], 6, 1);          /* nlink */
    octal_field(&hdr[48], 11, mtime);     /* mtime */
    octal_field(&hdr[59], 6, name_len + 1);
    octal_field(&hdr[65], 11, size);
    if (db_append(b, hdr, sizeof(hdr)) != 0 ||
        db_append(b, name, name_len + 1) != 0)
        return -1;
    if (data && size && db_append(b, data, (size_t)size) != 0)
        return -1;
    return 0;
}

int airdrop_archive_build_cpio(const char *filename, const void *data,
                               size_t len, uint8_t **out, size_t *out_len)
{
    if (!filename || !out || !out_len || (!data && len))
        return -1;
    *out = NULL;
    *out_len = 0;
    if (len > (8u * 1024u * 1024u * 1024u - 1u))
        return -1;
    struct dynbuf b = { 0 };
    if (cpio_member(&b, ".", 0040755, NULL, 0, 0) != 0)
        goto fail;
    const char *base = filename;
    const char *slash = strrchr(filename, '/');
    if (slash && slash[1])
        base = slash + 1;
    char path[600];
    if (strlen(base) + 3 > sizeof(path))
        goto fail;
    snprintf(path, sizeof(path), "./%s", base);
    if (cpio_member(&b, path, 0100644, data, len, 0) != 0)
        goto fail;
    if (cpio_member(&b, "TRAILER!!!", 0, NULL, 0, 0) != 0)
        goto fail;
    size_t pad = (512 - (b.len % 512)) % 512;
    if (pad) {
        static const uint8_t zero[512];
        if (db_append(&b, zero, pad) != 0)
            goto fail;
    }
    *out = b.p;
    *out_len = b.len;
    return 0;
fail:
    free(b.p);
    return -1;
}

int airdrop_archive_dvzip_encode(const uint8_t *plain, size_t len,
                                 uint8_t **out, size_t *out_len)
{
    if (!out || !out_len || (!plain && len))
        return -1;
    *out = NULL;
    *out_len = 0;
    struct dynbuf b = { 0 };
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > 65536)
            n = 65536;
        uLongf bound = compressBound((uLong)n);
        uint8_t *z = malloc(bound);
        if (!z)
            goto fail;
        uLongf zlen = bound;
        int rc = compress2(z, &zlen, plain + off, (uLong)n, 1);
        if (rc == Z_OK && zlen < n) {
            uint8_t hdr[4];
            put_be32(hdr, (uint32_t)zlen);
            if (db_append(&b, hdr, 4) != 0 ||
                db_append(&b, z, (size_t)zlen) != 0) {
                free(z);
                goto fail;
            }
        } else {
            uint8_t hdr[4];
            put_be32(hdr, 0x80000000u | (uint32_t)n);
            if (db_append(&b, hdr, 4) != 0 ||
                db_append(&b, plain + off, n) != 0) {
                free(z);
                goto fail;
            }
        }
        free(z);
        off += n;
    }
    *out = b.p;
    *out_len = b.len;
    return 0;
fail:
    free(b.p);
    return -1;
}

static int inflate_append(const uint8_t *in, size_t in_len, int window_bits,
                          struct dynbuf *out)
{
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, window_bits) != Z_OK)
        return -1;
    z.next_in = (Bytef *)in;
    z.avail_in = (uInt)in_len;
    uint8_t chunk[16384];
    int rc = Z_OK;
    while (rc == Z_OK) {
        z.next_out = chunk;
        z.avail_out = sizeof(chunk);
        rc = inflate(&z, Z_NO_FLUSH);
        size_t made = sizeof(chunk) - z.avail_out;
        if (made && db_append(out, chunk, made) != 0) {
            inflateEnd(&z);
            return -1;
        }
        if (rc == Z_STREAM_END)
            break;
        if (rc != Z_OK || (z.avail_in == 0 && made == 0)) {
            inflateEnd(&z);
            return -1;
        }
    }
    int ok = rc == Z_STREAM_END && z.avail_in == 0;
    inflateEnd(&z);
    return ok ? 0 : -1;
}

int airdrop_archive_dvzip_decode(const uint8_t *in, size_t len,
                                 uint8_t **out, size_t *out_len)
{
    if (!out || !out_len || (!in && len))
        return -1;
    *out = NULL;
    *out_len = 0;
    if (len == 0)
        return -1;
    if (len >= 6 && (memcmp(in, "070707", 6) == 0 ||
                     memcmp(in, "070701", 6) == 0 ||
                     memcmp(in, "070702", 6) == 0)) {
        uint8_t *copy = malloc(len);
        if (!copy)
            return -1;
        memcpy(copy, in, len);
        *out = copy;
        *out_len = len;
        return 0;
    }
    struct dynbuf b = { 0 };
    if (len >= 2 && in[0] == 0x1f && in[1] == 0x8b) {
        if (inflate_append(in, len, 15 + 16, &b) != 0)
            goto fail;
        *out = b.p;
        *out_len = b.len;
        return 0;
    }
    size_t pos = 0;
    while (pos < len) {
        if (pos + 4 > len)
            goto fail;
        uint32_t v = get_be32(in + pos);
        pos += 4;
        uint32_t stored = (v & 0x80000000u) != 0;
        uint32_t blen = v & 0x7fffffffu;
        if (blen > len - pos)
            goto fail;
        if (stored) {
            if (db_append(&b, in + pos, blen) != 0)
                goto fail;
        } else {
            if (inflate_append(in + pos, blen, 15, &b) != 0)
                goto fail;
        }
        pos += blen;
    }
    if (b.len == 0)
        goto fail;
    *out = b.p;
    *out_len = b.len;
    return 0;
fail:
    free(b.p);
    return -1;
}

static int sink_write(const struct airdrop_byte_sink *sink, const void *data,
                      size_t len)
{
    if (!sink || !sink->write || (len && !data))
        return -1;
    if (len == 0)
        return 0;
    return sink->write(sink->ctx, data, len);
}

static int cpio_emit_header(const struct airdrop_byte_sink *sink,
                            uint64_t *written, const char *name, uint32_t mode,
                            uint64_t size, uint64_t mtime)
{
    size_t name_len = strlen(name);
    uint8_t hdr[76];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "070707", 6);
    octal_field(&hdr[18], 6, mode);
    octal_field(&hdr[36], 6, 1);
    octal_field(&hdr[48], 11, mtime);
    octal_field(&hdr[59], 6, name_len + 1);
    octal_field(&hdr[65], 11, size);
    if (sink_write(sink, hdr, sizeof(hdr)) != 0 ||
        sink_write(sink, name, name_len + 1) != 0)
        return -1;
    *written += sizeof(hdr) + name_len + 1;
    return 0;
}

int airdrop_cpio_begin(const struct airdrop_byte_sink *sink,
                       const char *filename, uint64_t size, uint64_t *written)
{
    if (!sink || !filename || !written)
        return -1;
    if (size > (8u * 1024u * 1024u * 1024u - 1u))
        return -1;
    *written = 0;
    if (cpio_emit_header(sink, written, ".", 0040755, 0, 0) != 0)
        return -1;
    const char *base = filename;
    const char *slash = strrchr(filename, '/');
    if (slash && slash[1])
        base = slash + 1;
    char path[600];
    if (strlen(base) + 3 > sizeof(path))
        return -1;
    snprintf(path, sizeof(path), "./%s", base);
    return cpio_emit_header(sink, written, path, 0100644, size, 0);
}

int airdrop_cpio_write(const struct airdrop_byte_sink *sink, uint64_t *written,
                       const void *data, size_t len)
{
    if (!sink || !written || (!data && len))
        return -1;
    if (sink_write(sink, data, len) != 0)
        return -1;
    *written += len;
    return 0;
}

int airdrop_cpio_end(const struct airdrop_byte_sink *sink, uint64_t *written)
{
    if (!sink || !written)
        return -1;
    if (cpio_emit_header(sink, written, "TRAILER!!!", 0, 0, 0) != 0)
        return -1;
    size_t pad = (512 - (*written % 512)) % 512;
    if (pad) {
        static const uint8_t zero[512];
        if (sink_write(sink, zero, pad) != 0)
            return -1;
        *written += pad;
    }
    return 0;
}

static int dvzip_flush_block(struct airdrop_dvzip_writer *w)
{
    if (w->failed)
        return -1;
    if (w->used == 0)
        return 0;
    uLongf bound = compressBound((uLong)w->used);
    uint8_t *z = malloc(bound);
    if (!z) {
        w->failed = true;
        return -1;
    }
    uLongf zlen = bound;
    int rc = compress2(z, &zlen, w->block, (uLong)w->used, 1);
    uint8_t hdr[4];
    int ok;
    if (rc == Z_OK && zlen < w->used) {
        put_be32(hdr, (uint32_t)zlen);
        ok = sink_write(&w->sink, hdr, 4) == 0 &&
             sink_write(&w->sink, z, (size_t)zlen) == 0;
    } else {
        put_be32(hdr, 0x80000000u | (uint32_t)w->used);
        ok = sink_write(&w->sink, hdr, 4) == 0 &&
             sink_write(&w->sink, w->block, w->used) == 0;
    }
    free(z);
    w->used = 0;
    if (!ok) {
        w->failed = true;
        return -1;
    }
    return 0;
}

int airdrop_dvzip_writer_init(struct airdrop_dvzip_writer *w,
                              const struct airdrop_byte_sink *sink)
{
    if (!w || !sink || !sink->write)
        return -1;
    memset(w, 0, sizeof(*w));
    w->sink = *sink;
    return 0;
}

int airdrop_dvzip_writer_write(struct airdrop_dvzip_writer *w,
                               const void *data, size_t len)
{
    if (!w || (!data && len) || w->failed)
        return -1;
    const uint8_t *p = data;
    while (len) {
        size_t room = sizeof(w->block) - w->used;
        size_t take = len < room ? len : room;
        memcpy(w->block + w->used, p, take);
        w->used += take;
        p += take;
        len -= take;
        if (w->used == sizeof(w->block) && dvzip_flush_block(w) != 0)
            return -1;
    }
    return 0;
}

int airdrop_dvzip_writer_finish(struct airdrop_dvzip_writer *w)
{
    if (!w || w->failed)
        return -1;
    return dvzip_flush_block(w);
}
