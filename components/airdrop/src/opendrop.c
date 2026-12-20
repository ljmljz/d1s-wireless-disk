#include "opendrop.h"
#include "storage.h"
#include "airdrop_archive.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPENDROP_PATH_MAX 256
#define OPENDROP_BODY_MAX 4096
#if defined(RTL8852CU_DRIVER)
#define AIRDROP_DEFAULT_DEVICE_NAME "RTL8852CU-Drop"
#else
#define AIRDROP_DEFAULT_DEVICE_NAME "RTL8822CU-Drop"
#endif

static struct {
    struct opendrop_config cfg;
    struct opendrop_callbacks cb;
    bool running;
} g_opendrop;

static void put_be64(uint8_t *p, uint64_t v)
{
    for (int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

static size_t bp_string(uint8_t *obj, size_t cap, size_t pos, const char *s)
{
    size_t n = strlen(s);
    if (pos + n + 4 > cap)
        return 0;
    if (n < 15) {
        obj[pos++] = (uint8_t)(0x50 | n);
    } else if (n < 256) {
        obj[pos++] = 0x5f;
        obj[pos++] = 0x10;
        obj[pos++] = (uint8_t)n;
    } else {
        obj[pos++] = 0x5f;
        obj[pos++] = 0x11;
        obj[pos++] = (uint8_t)(n >> 8);
        obj[pos++] = (uint8_t)n;
    }
    memcpy(&obj[pos], s, n);
    return pos + n;
}

static size_t bp_data(uint8_t *obj, size_t cap, size_t pos,
                      const void *data, size_t n)
{
    if (pos + n + 4 > cap)
        return 0;
    if (n < 15) {
        obj[pos++] = (uint8_t)(0x40 | n);
    } else if (n < 256) {
        obj[pos++] = 0x4f;
        obj[pos++] = 0x10;
        obj[pos++] = (uint8_t)n;
    } else {
        obj[pos++] = 0x4f;
        obj[pos++] = 0x11;
        obj[pos++] = (uint8_t)(n >> 8);
        obj[pos++] = (uint8_t)n;
    }
    memcpy(&obj[pos], data, n);
    return pos + n;
}

static size_t bp_int(uint8_t *obj, size_t cap, size_t pos, uint64_t v)
{
    if (v < 0x100) {
        if (pos + 2 > cap)
            return 0;
        obj[pos++] = 0x10;
        obj[pos++] = (uint8_t)v;
        return pos;
    }
    if (v < 0x10000) {
        if (pos + 3 > cap)
            return 0;
        obj[pos++] = 0x11;
        obj[pos++] = (uint8_t)(v >> 8);
        obj[pos++] = (uint8_t)v;
        return pos;
    }
    if (pos + 5 > cap)
        return 0;
    obj[pos++] = 0x12;
    obj[pos++] = (uint8_t)(v >> 24);
    obj[pos++] = (uint8_t)(v >> 16);
    obj[pos++] = (uint8_t)(v >> 8);
    obj[pos++] = (uint8_t)v;
    return pos;
}

static int bp_finalize(uint8_t *buf, size_t cap, const uint8_t *obj,
                       size_t objlen, const size_t *off, size_t nobj,
                       size_t *out_len)
{
    size_t off_size = 1;
    for (size_t i = 0; i < nobj; i++) {
        if (off[i] + 8 >= 256) {
            off_size = 2;
            break;
        }
    }
    if (objlen + 8 >= 65536)
        return -1;
    size_t total = 8 + objlen + nobj * off_size + 32;
    if (total > cap)
        return -1;
    memcpy(buf, "bplist00", 8);
    memcpy(&buf[8], obj, objlen);
    size_t offtab = 8 + objlen;
    size_t ot = offtab;
    for (size_t i = 0; i < nobj; i++) {
        size_t v = 8 + off[i];
        if (off_size == 1) {
            buf[ot++] = (uint8_t)v;
        } else {
            buf[ot++] = (uint8_t)(v >> 8);
            buf[ot++] = (uint8_t)v;
        }
    }
    size_t tr = ot;
    memset(&buf[tr], 0, 32);
    buf[tr + 6] = (uint8_t)off_size;
    buf[tr + 7] = 1; /* objectRefSize */
    put_be64(&buf[tr + 8], nobj);
    put_be64(&buf[tr + 16], 0);
    put_be64(&buf[tr + 24], offtab);
    *out_len = total;
    return 0;
}

static const char k_media_caps[] =
    "{\"SupportsAdjustmentBaseResources\":true,\"Version\":3,\"Codecs\":{\"hvc1\":{\"Profiles\":{\"VTIsHDRAllowedOnDevice\":true,\"VTSupportedProfiles\":[1,2,3,4],\"VTDoViSupportedLevels\":[\"01\",\"02\",\"03\",\"04\",\"05\",\"06\",\"07\",\"08\",\"09\",\"10\"],\"VTPerProfileSupport\":{\"1\":{\"VTMaxPlaybackLevel\":186},\"2\":{\"VTMaxPlaybackLevel\":186},\"3\":{\"VTMaxPlaybackLevel\":186},\"4\":{\"VTMaxPlaybackLevel\":186}},\"VTDoViSupportedProfiles\":[\"05\",\"08\"]}},\"CodecSupport\":{\"VTIsHDRAllowedOnDevice\":true,\"VTCodecSupportDict\":{\"apcs\":{\"VTIsHardwareAccelerated\":true},\"hvc1\":{\"VTPerProfileSupport\":{\"1\":{\"VTMaxPlaybackLevel\":186},\"2\":{\"VTMaxPlaybackLevel\":186},\"3\":{\"VTMaxPlaybackLevel\":186},\"4\":{\"VTMaxPlaybackLevel\":186}},\"VTSupportedProfiles\":[1,2,3,4]},\"apcn\":{\"VTIsHardwareAccelerated\":true},\"apch\":{\"VTIsHardwareAccelerated\":true},\"apco\":{\"VTIsHardwareAccelerated\":true},\"ap4x\":{\"VTIsHardwareAccelerated\":true},\"ap4h\":{\"VTIsHardwareAccelerated\":true}}}},\"ContainerFormats\":{\"public.heif-standard\":{\"HeifSubtypes\":[\"public.avci\",\"public.heic\",\"public.heics\",\"public.heif\"]}},\"Vendor\":{\"com.apple\":{\"LivePhotoFormatVersion\":\"1\",\"AssetBundleFormatVersion\":\"1\"}}}";

int opendrop_build_discover(uint8_t *buf, size_t cap, size_t *out_len)
{
    if (!buf || !out_len || cap < 128)
        return -1;
    uint8_t obj[2048];
    size_t off[9];
    size_t p = 0;

    /* dict with 4 pairs: ReceiverComputerName, ReceiverModelName,
     * ReceiverMediaCapabilities (binary data JSON), StatusCode (int 100) */
    off[0] = p;
    obj[p++] = 0xd4;
    obj[p++] = 1; obj[p++] = 2; obj[p++] = 3; obj[p++] = 4;
    obj[p++] = 5; obj[p++] = 6; obj[p++] = 7; obj[p++] = 8;

    const char *keys[4] = {
        "ReceiverComputerName", "ReceiverModelName",
        "ReceiverMediaCapabilities", "StatusCode"
    };
    for (int i = 0; i < 4; i++) {
        off[1 + i] = p;
        p = bp_string(obj, sizeof(obj), p, keys[i]);
        if (!p) return -1;
    }
    off[5] = p;
    p = bp_string(obj, sizeof(obj), p,
                  g_opendrop.cfg.device_name ? g_opendrop.cfg.device_name
                                             : AIRDROP_DEFAULT_DEVICE_NAME);
    if (!p) return -1;
    off[6] = p;
    p = bp_string(obj, sizeof(obj), p, "MacBookPro");
    if (!p) return -1;
    off[7] = p;
    p = bp_data(obj, sizeof(obj), p, k_media_caps, sizeof(k_media_caps) - 1);
    if (!p) return -1;
    off[8] = p;
    p = bp_int(obj, sizeof(obj), p, 100);
    if (!p) return -1;
    return bp_finalize(buf, cap, obj, p, off, 9, out_len);
}

static int opendrop_build_ask_answer(uint8_t *buf, size_t cap,
                                     size_t *out_len)
{
    if (!buf || !out_len || cap < 64)
        return -1;
    uint8_t obj[512];
    size_t off[5];
    size_t p = 0;
    off[0] = p;
    obj[p++] = 0xd2;
    obj[p++] = 1; obj[p++] = 2; obj[p++] = 3; obj[p++] = 4;
    off[1] = p;
    p = bp_string(obj, sizeof(obj), p, "ReceiverModelName");
    if (!p) return -1;
    off[2] = p;
    p = bp_string(obj, sizeof(obj), p, "ReceiverComputerName");
    if (!p) return -1;
    off[3] = p;
    p = bp_string(obj, sizeof(obj), p, "MacBookPro");
    if (!p) return -1;
    off[4] = p;
    p = bp_string(obj, sizeof(obj), p,
                  g_opendrop.cfg.device_name ? g_opendrop.cfg.device_name
                                             : AIRDROP_DEFAULT_DEVICE_NAME);
    if (!p) return -1;
    return bp_finalize(buf, cap, obj, p, off, 5, out_len);
}

static uint64_t cpio_oct(const uint8_t *p, size_t n);
static uint64_t cpio_hex(const uint8_t *p, size_t n);

enum upload_stream_state {
    US_HDR = 0,
    US_NAME,
    US_PAD_NAME,
    US_DATA,
    US_PAD_DATA,
    US_DONE,
    US_FAIL,
};

struct opendrop_upload_stream {
    uint8_t peer[6];
    struct airdrop_dvzip_reader dv;
    bool dv_inited;
    int state;
    uint8_t hdr[110];
    size_t hdr_have;
    size_t hdr_len;
    bool align4;
    uint32_t mode;
    uint64_t filesize;
    uint64_t remaining;
    size_t namesize;
    size_t name_have;
    char name[1024];
    int pad_left;
    bool write_file;
    char clean[256];
    bool have_file;
    storage_writer *w;
    int files;
    bool failed;
};

static void us_fail_file(struct opendrop_upload_stream *u, int status)
{
    if (u->w) {
        (void)storage_close(u->w, false);
        u->w = NULL;
    }
    if (u->have_file) {
        if (g_opendrop.cb.on_done)
            g_opendrop.cb.on_done(u->peer, u->clean, status);
        u->have_file = false;
    }
    u->write_file = false;
}

static int us_start_file(struct opendrop_upload_stream *u)
{
    u->write_file = false;
    u->have_file = false;
    if (u->namesize < 2 || u->namesize > sizeof(u->name))
        return 0;
    uint32_t type = u->mode & 0170000u;
    if (type != 0100000u && type != 0)
        return 0;
    char nbuf[sizeof(u->name)];
    size_t nl = u->namesize;
    memcpy(nbuf, u->name, nl);
    nbuf[nl - 1] = 0;
    if (storage_sanitize_name(nbuf, u->clean, sizeof(u->clean)) != 0)
        return 0;
    uint64_t max = (uint64_t)(g_opendrop.cfg.max_file_mb
                                  ? g_opendrop.cfg.max_file_mb : 0) *
                   1024u * 1024u;
    if (max && u->filesize > max)
        return -1;
    if (storage_open(u->clean, false, &u->w) != 0)
        return -1;
    u->write_file = true;
    u->have_file = true;
    u->files++;
    if (g_opendrop.cb.on_upload) {
        uint32_t announced = u->filesize > 0xffffffffull
                                 ? 0xffffffffu : (uint32_t)u->filesize;
        g_opendrop.cb.on_upload((const uint8_t *)"", u->clean, NULL,
                                announced);
    }
    return 0;
}

static int us_finish_file(struct opendrop_upload_stream *u)
{
    int rc = 0;
    if (u->w)
        rc = storage_close(u->w, true);
    u->w = NULL;
    if (u->have_file) {
        if (g_opendrop.cb.on_done)
            g_opendrop.cb.on_done((const uint8_t *)"", u->clean, rc);
        u->have_file = false;
    }
    u->write_file = false;
    return rc;
}

static int us_cpio_feed(struct opendrop_upload_stream *u, const void *data,
                         size_t len)
{
    const uint8_t *p = data;
    size_t left = len;
    while (left > 0 && !u->failed) {
        if (u->state == US_DONE) {
            return 0;
        }
        if (u->state == US_HDR || u->state == US_NAME ||
            u->state == US_PAD_NAME || u->state == US_DATA ||
            u->state == US_PAD_DATA)
            break;
        return -1;
    }
    while (left > 0 && !u->failed) {
        if (u->state == US_HDR) {
            size_t want = u->hdr_have < 6 ? 6 : u->hdr_len;
            size_t take = want - u->hdr_have;
            if (take > left)
                take = left;
            memcpy(u->hdr + u->hdr_have, p, take);
            u->hdr_have += take;
            p += take;
            left -= take;
            if (u->hdr_have == 6) {
                if (memcmp(u->hdr, "070707", 6) == 0) {
                    u->hdr_len = 76;
                    u->align4 = false;
                } else if (memcmp(u->hdr, "070701", 6) == 0 ||
                           memcmp(u->hdr, "070702", 6) == 0) {
                    u->hdr_len = 110;
                    u->align4 = true;
                } else {
                    u->failed = true;
                    u->state = US_FAIL;
                    break;
                }
            }
            if (u->hdr_have < u->hdr_len)
                continue;
            if (u->align4) {
                u->mode = (uint32_t)cpio_hex(&u->hdr[14], 8);
                u->filesize = cpio_hex(&u->hdr[54], 8);
                u->namesize = (size_t)cpio_hex(&u->hdr[94], 8);
            } else {
                u->mode = (uint32_t)cpio_oct(&u->hdr[18], 6);
                u->namesize = (size_t)cpio_oct(&u->hdr[59], 6);
                u->filesize = cpio_oct(&u->hdr[65], 11);
            }
            if (u->namesize == 0 || u->namesize > sizeof(u->name) ||
                u->filesize > (uint64_t)SIZE_MAX) {
                u->failed = true;
                u->state = US_FAIL;
                break;
            }
            u->name_have = 0;
            u->state = US_NAME;
            continue;
        }
        if (u->state == US_NAME) {
            size_t take = u->namesize - u->name_have;
            if (take > left)
                take = left;
            memcpy(u->name + u->name_have, p, take);
            u->name_have += take;
            p += take;
            left -= take;
            if (u->name_have < u->namesize)
                continue;
            if (u->namesize >= 11 &&
                memcmp(u->name, "TRAILER!!!", 10) == 0) {
                u->state = US_DONE;
                return 0;
            }
            if (us_start_file(u) != 0) {
                u->failed = true;
                u->state = US_FAIL;
                break;
            }
            u->remaining = u->filesize;
            u->pad_left = u->align4
                              ? (int)((4u - ((u->hdr_len + u->namesize) & 3u)) & 3u)
                              : 0;
            u->state = u->pad_left ? US_PAD_NAME : US_DATA;
            if (!u->pad_left && u->remaining == 0) {
                if (us_finish_file(u) != 0) {
                    u->failed = true;
                    u->state = US_FAIL;
                    break;
                }
                u->state = US_HDR;
                u->hdr_have = 0;
            }
            continue;
        }
        if (u->state == US_PAD_NAME) {
            size_t take = (size_t)u->pad_left;
            if (take > left)
                take = left;
            u->pad_left -= (int)take;
            p += take;
            left -= take;
            if (u->pad_left == 0) {
                u->state = US_DATA;
                if (u->remaining == 0) {
                    if (us_finish_file(u) != 0) {
                        u->failed = true;
                        u->state = US_FAIL;
                        break;
                    }
                    u->state = US_HDR;
                    u->hdr_have = 0;
                }
            }
            continue;
        }
        if (u->state == US_DATA) {
            size_t take = (size_t)(u->remaining < left ? u->remaining : left);
            if (u->write_file) {
                if (storage_write(u->w, p, take) != 0) {
                    us_fail_file(u, -1);
                    u->failed = true;
                    u->state = US_FAIL;
                    break;
                }
            }
            p += take;
            left -= take;
            u->remaining -= take;
            if (u->remaining == 0) {
                if (u->write_file && us_finish_file(u) != 0) {
                    u->failed = true;
                    u->state = US_FAIL;
                    break;
                }
                if (!u->write_file) {
                    us_finish_file(u);
                }
                u->pad_left = u->align4
                                  ? (int)((4u - (u->filesize & 3u)) & 3u)
                                  : 0;
                if (u->pad_left) {
                    u->state = US_PAD_DATA;
                } else {
                    u->state = US_HDR;
                    u->hdr_have = 0;
                }
            }
            continue;
        }
        if (u->state == US_PAD_DATA) {
            size_t take = (size_t)u->pad_left;
            if (take > left)
                take = left;
            u->pad_left -= (int)take;
            p += take;
            left -= take;
            if (u->pad_left == 0) {
                u->state = US_HDR;
                u->hdr_have = 0;
            }
            continue;
        }
        return -1;
    }
    return u->failed ? -1 : 0;
}

static int us_dv_sink(void *ctx, const void *data, size_t len)
{
    return us_cpio_feed((struct opendrop_upload_stream *)ctx, data, len);
}

struct opendrop_upload_stream *opendrop_upload_stream_begin(void)
{
    struct opendrop_upload_stream *u = calloc(1, sizeof(*u));
    if (!u)
        return NULL;
    struct airdrop_byte_sink sink = { .write = us_dv_sink, .ctx = u };
    if (airdrop_dvzip_reader_init(&u->dv, &sink) != 0) {
        free(u);
        return NULL;
    }
    u->dv_inited = true;
    u->state = US_HDR;
    return u;
}

int opendrop_upload_stream_write(struct opendrop_upload_stream *u,
                                 const void *data, size_t len)
{
    if (!u || u->failed || (!data && len))
        return -1;
    if (airdrop_dvzip_reader_write(&u->dv, data, len) != 0) {
        u->failed = true;
        return -1;
    }
    return u->failed ? -1 : 0;
}

bool opendrop_upload_stream_complete(const struct opendrop_upload_stream *u)
{
    if (!u || u->failed)
        return false;
    if (u->state == US_DONE)
        return true;
    /* The archive trailer is optional on some Apple builds; after the last
     * completed file an empty header state means all announced entries have
     * been extracted. */
    return u->state == US_HDR && u->hdr_have == 0 && u->files > 0;
}

int opendrop_upload_stream_end(struct opendrop_upload_stream *u, int status)
{
    if (!u)
        return -1;
    int ok = status == 0 && !u->failed;
    if (ok && airdrop_dvzip_reader_finish(&u->dv) != 0)
        ok = 0;
    if (ok) {
        if (u->state == US_NAME || u->state == US_PAD_NAME ||
            u->state == US_DATA || u->state == US_PAD_DATA) {
            /* Truncated final file. */
            if (u->state == US_DATA && u->remaining == 0) {
                u->state = US_HDR;
            } else {
                ok = 0;
            }
        }
        if (u->state != US_DONE &&
            !(u->state == US_HDR && u->hdr_have == 0 && u->files > 0))
            ok = 0;
        if (u->files <= 0)
            ok = 0;
    }
    if (!ok) {
        us_fail_file(u, -1);
        if (u->state != US_DONE)
            u->state = US_FAIL;
    }
    if (u->dv_inited)
        airdrop_dvzip_reader_free(&u->dv);
    free(u);
    return ok ? 0 : -1;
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

static const char *find_header(const char *req, size_t len, const char *name)
{
    size_t nl = strlen(name);
    for (size_t i = 0; i + nl + 1 < len; i++) {
        if ((i == 0 || req[i - 1] == '\n') &&
            ci_prefix(&req[i], name, nl) && req[i + nl] == ':') {
            const char *v = &req[i + nl + 1];
            while (*v == ' ' || *v == '\t')
                v++;
            return v;
        }
    }
    return NULL;
}

static uint64_t find_content_length(const char *req, size_t len)
{
    const char *v = find_header(req, len, "Content-Length");
    if (!v)
        return 0;
    return strtoull(v, NULL, 10);
}

static size_t http_response(uint8_t *resp, size_t cap, int status,
                            const char *ctype, const void *body, size_t blen)
{
    const char *reason = status == 200 ? "OK" :
                         status == 400 ? "Bad Request" :
                         status == 404 ? "Not Found" :
                         status == 411 ? "Length Required" : "Error";
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                     status, reason, ctype, blen);
    if (n < 0 || (size_t)n + blen > cap)
        return 0;
    memcpy(resp, head, (size_t)n);
    if (blen)
        memcpy(resp + n, body, blen);
    return (size_t)n + blen;
}

static uint64_t cpio_oct(const uint8_t *p, size_t n)
{
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '7')
            break;
        v = (v << 3) | (uint64_t)(p[i] - '0');
    }
    return v;
}

static uint64_t cpio_hex(const uint8_t *p, size_t n)
{
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (c >= '0' && c <= '9')
            v = (v << 4) | (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v = (v << 4) | (uint64_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v = (v << 4) | (uint64_t)(c - 'A' + 10);
        else
            break;
    }
    return v;
}

static int cpio_file(const uint8_t peer[6], const uint8_t *name, size_t name_len,
                     const uint8_t *data, size_t len, uint32_t mode)
{
    if (name_len == 0 || name_len > 255)
        return 0;
    uint32_t type = mode & 0170000;
    if (type != 0100000 && type != 0)
        return 0;
    char clean[256];
    if (storage_sanitize_name((const char *)name, clean, sizeof(clean)) != 0)
        return 0;
    uint64_t max = (uint64_t)(g_opendrop.cfg.max_file_mb ? g_opendrop.cfg.max_file_mb : 0) *
                   1024u * 1024u;
    if (max && len > max)
        return -1;
    if (g_opendrop.cb.on_upload)
        g_opendrop.cb.on_upload(peer, clean, data, (uint32_t)len);
    storage_writer *w = NULL;
    int rc = storage_open(clean, false, &w);
    if (rc == 0)
        rc = storage_write(w, data, len);
    if (w)
        rc |= storage_close(w, rc == 0);
    if (g_opendrop.cb.on_done)
        g_opendrop.cb.on_done(peer, clean, rc);
    return rc;
}

int opendrop_upload_cpio(const uint8_t peer[6], const void *data, size_t len)
{
    if (!data || !len)
        return -1;
    const uint8_t *b = data;
    size_t pos = 0;
    int files = 0;

    while (pos + 6 <= len) {
        uint32_t hdr, namesize, filesize, mode;
        bool align4;
        if (memcmp(&b[pos], "070707", 6) == 0) {
            hdr = 76;
            align4 = false;
            if (pos + hdr > len)
                return -1;
            mode = (uint32_t)cpio_oct(&b[pos + 18], 6);
            namesize = (uint32_t)cpio_oct(&b[pos + 59], 6);
            filesize = (uint32_t)cpio_oct(&b[pos + 65], 11);
        } else if (memcmp(&b[pos], "070701", 6) == 0 ||
                   memcmp(&b[pos], "070702", 6) == 0) {
            hdr = 110;
            align4 = true;
            if (pos + hdr > len)
                return -1;
            mode = (uint32_t)cpio_hex(&b[pos + 14], 8);
            filesize = (uint32_t)cpio_hex(&b[pos + 54], 8);
            namesize = (uint32_t)cpio_hex(&b[pos + 94], 8);
        } else {
            return -1;
        }

        if (namesize == 0 || namesize > len - pos - hdr)
            return -1;
        const uint8_t *name = &b[pos + hdr];
        if (namesize >= 11 && memcmp(name, "TRAILER!!!", 10) == 0)
            break;
        size_t data_off = pos + hdr + namesize;
        if (align4)
            data_off = (data_off + 3) & ~(size_t)3;
        if (data_off > len || filesize > len - data_off)
            return -1;
        if (cpio_file(peer, name, namesize - 1, &b[data_off], filesize, mode) != 0)
            return -1;
        files++;
        size_t next = data_off + filesize;
        if (align4)
            next = (next + 3) & ~(size_t)3;
        pos = next;
    }
    return files > 0 ? 0 : -1;
}

int opendrop_upload_begin(struct opendrop_upload *u, const uint8_t peer[6],
                          const char *name, uint64_t size)
{
    if (!u || !peer || !name)
        return -1;
    memset(u, 0, sizeof(*u));
    memcpy(u->peer, peer, 6);
    snprintf(u->name, sizeof(u->name), "%s", name);
    u->size = size;
    storage_writer *w = NULL;
    if (storage_open(name, false, &w) != 0)
        return -1;
    u->writer = w;
    return 0;
}

int opendrop_upload_write(struct opendrop_upload *u, const void *data, size_t len)
{
    if (!u || !u->writer || u->failed)
        return -1;
    if (u->size && u->written + len > u->size)
        return -1;
    if (storage_write((storage_writer *)u->writer, data, len) != 0) {
        u->failed = true;
        return -1;
    }
    u->written += len;
    return 0;
}

int opendrop_upload_end(struct opendrop_upload *u, int status)
{
    if (!u || !u->writer)
        return -1;
    int rc = storage_close((storage_writer *)u->writer, status == 0);
    u->writer = NULL;
    if (g_opendrop.cb.on_done)
        g_opendrop.cb.on_done(u->peer, u->name, status);
    return rc;
}

int opendrop_handle_awdl_data(const uint8_t peer[6], const void *payload,
                              size_t len)
{
    if (!payload || !len)
        return -1;
    const char *s = payload;
    if (len >= 5 && (memcmp(s, "GET ", 4) == 0 || memcmp(s, "POST ", 5) == 0)) {
        uint8_t resp[OPENDROP_BODY_MAX];
        size_t rlen = 0;
        if (opendrop_handle_http(payload, len, resp, sizeof(resp), &rlen) != 0)
            return -1;
        (void)peer;
        return 0;
    }
    return -1;
}

static int dechunk_body(const uint8_t *in, size_t len, uint8_t **out,
                         size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    size_t cap = len + 1;
    uint8_t *buf = malloc(cap);
    if (!buf)
        return -1;
    size_t pos = 0, used = 0;
    while (pos < len) {
        size_t line_end = pos;
        while (line_end + 1 < len &&
               !(in[line_end] == '\r' && in[line_end + 1] == '\n'))
            line_end++;
        if (line_end + 1 >= len)
            goto fail;
        size_t chunk = 0;
        int digits = 0;
        for (size_t i = pos; i < line_end; i++) {
            uint8_t c = in[i];
            if (c == ';')
                break;
            unsigned v;
            if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = (unsigned)(c - 'A' + 10);
            else goto fail;
            if (chunk > (SIZE_MAX >> 4))
                goto fail;
            chunk = (chunk << 4) | v;
            digits++;
        }
        if (!digits)
            goto fail;
        pos = line_end + 2;
        if (chunk == 0) {
            *out = buf;
            *out_len = used;
            return 0;
        }
        if (chunk > len - pos || pos + chunk + 2 > len)
            goto fail;
        if (used + chunk + 1 > cap) {
            cap = (used + chunk + 1) * 2;
            uint8_t *nb = realloc(buf, cap);
            if (!nb)
                goto fail;
            buf = nb;
        }
        memcpy(buf + used, in + pos, chunk);
        used += chunk;
        pos += chunk;
        if (in[pos] != '\r' || in[pos + 1] != '\n')
            goto fail;
        pos += 2;
    }
fail:
    free(buf);
    return -1;
}

int opendrop_handle_http(const void *req, size_t len, void *resp, size_t cap,
                         size_t *resp_len)
{
    if (!req || !resp || !resp_len || len < 16 || cap < 64)
        return -1;
    const char *r = req;
    const char *end = NULL;
    for (size_t i = 0; i + 4 <= len; i++) {
        if (memcmp(&r[i], "\r\n\r\n", 4) == 0) {
            end = &r[i + 4];
            break;
        }
    }
    if (!end)
        return -1;

    char method[8] = {0};
    char path[OPENDROP_PATH_MAX] = {0};
    if (sscanf(r, "%7s %255s", method, path) != 2)
        return -1;

    size_t hdr_len = (size_t)(end - r);
    const void *body = end;
    size_t body_len = len - hdr_len;
    uint64_t clen = find_content_length(r, hdr_len);
    uint8_t *chunked = NULL;
    bool is_chunked = find_header(r, hdr_len, "Transfer-Encoding") != NULL;
    if (is_chunked) {
        if (dechunk_body((const uint8_t *)body, body_len, &chunked,
                         &body_len) != 0) {
            *resp_len = http_response(resp, cap, 400, "text/plain", NULL, 0);
            return *resp_len ? 0 : -1;
        }
        body = chunked;
    } else {
        if (clen > body_len) {
            free(chunked);
            return -1;
        }
        if (clen)
            body_len = (size_t)clen;
    }

    uint8_t plist[OPENDROP_BODY_MAX];
    size_t plen = 0;

    if ((strcmp(method, "GET") == 0 || strcmp(method, "POST") == 0) &&
        strcmp(path, "/Discover") == 0) {
        free(chunked);
        if (opendrop_build_discover(plist, sizeof(plist), &plen) != 0)
            return -1;
        if (g_opendrop.cb.on_discover)
            g_opendrop.cb.on_discover(NULL, g_opendrop.cfg.device_name);
        /* NekoDrop uses application/octet-stream for plist replies; iPhone
         * accepts it (FCM36 used application/x-apple-binary-plist). */
        *resp_len = http_response(resp, cap, 200,
                                  "application/octet-stream",
                                  plist, plen);
        return *resp_len ? 0 : -1;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/Ask") == 0) {
        free(chunked);
        if (g_opendrop.cb.on_ask)
            g_opendrop.cb.on_ask(NULL, "", body_len);
        uint8_t ask_resp[512];
        size_t ask_len = 0;
        int brc = opendrop_build_ask_answer(ask_resp, sizeof(ask_resp),
                                            &ask_len);
        *resp_len = http_response(resp, cap, 200,
                                  "application/octet-stream",
                                  brc == 0 ? ask_resp : NULL,
                                  brc == 0 ? ask_len : 0);
        return *resp_len ? 0 : -1;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/Upload") == 0) {
        uint8_t empty_peer[6] = {0};
        uint8_t *decoded = NULL;
        size_t dlen = 0;
        int rc = airdrop_archive_dvzip_decode(body, body_len, &decoded, &dlen);
        if (rc == 0)
            rc = opendrop_upload_cpio(empty_peer, decoded, dlen);
        free(decoded);
        free(chunked);
        if (rc != 0) {
            *resp_len = http_response(resp, cap, 400, "text/plain", NULL, 0);
            return *resp_len ? 0 : -1;
        }
        *resp_len = http_response(resp, cap, 200, "text/plain", NULL, 0);
        return *resp_len ? 0 : -1;
    }
    free(chunked);
    *resp_len = http_response(resp, cap, 404, "text/plain", NULL, 0);
    return *resp_len ? 0 : -1;
}

int opendrop_init(const struct opendrop_config *cfg,
                  const struct opendrop_callbacks *cb)
{
    if (!cfg || !cfg->device_name || !cfg->save_dir)
        return -1;
    g_opendrop.cfg = *cfg;
    if (cb)
        g_opendrop.cb = *cb;
    g_opendrop.running = false;
    return 0;
}

int opendrop_start(void)
{
    g_opendrop.running = true;
    return 0;
}

int opendrop_stop(void)
{
    g_opendrop.running = false;
    return 0;
}

int opendrop_poll(void)
{
    return g_opendrop.running ? 0 : -1;
}
