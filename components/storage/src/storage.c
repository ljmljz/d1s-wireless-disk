#include "storage.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/statvfs.h>
#endif

#define STORAGE_PATH_MAX 512

struct storage_writer {
    FILE *fp;
    char final_path[STORAGE_PATH_MAX];
    char temp_path[STORAGE_PATH_MAX];
    bool append;
    bool failed;
};

static struct {
    char mount[STORAGE_PATH_MAX];
    uint32_t reserve_mb;
    bool inited;
} g_storage;

static void make_dirs(const char *path)
{
    char tmp[STORAGE_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        (void)mkdir(tmp, 0755);
        *p = '/';
    }
    (void)mkdir(tmp, 0755);
}

int storage_sanitize_name(const char *in, char *out, size_t cap)
{
    if (!in || !out || cap < 2)
        return -1;
    while (*in == '/')
        in++;
    const char *base = strrchr(in, '/');
    if (base)
        in = base + 1;
    if (!*in || strcmp(in, ".") == 0 || strcmp(in, "..") == 0)
        return -1;
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == '/' || c == '\\')
            out[o++] = '_';
        else
            out[o++] = (char)c;
    }
    out[o] = 0;
    return o ? 0 : -1;
}

static int build_path(const char *name, char *out, size_t cap)
{
    char clean[256];
    if (storage_sanitize_name(name, clean, sizeof(clean)) != 0)
        return -1;
    int n = snprintf(out, cap, "%s/%s", g_storage.mount, clean);
    if (n < 0 || (size_t)n >= cap)
        return -1;
    return 0;
}

int storage_init(const struct storage_config *cfg)
{
    if (!cfg || !cfg->mount_point)
        return -1;
    snprintf(g_storage.mount, sizeof(g_storage.mount), "%s", cfg->mount_point);
    g_storage.reserve_mb = cfg->reserve_mb;
    g_storage.inited = true;
    make_dirs(g_storage.mount);
    return 0;
}

int storage_open(const char *name, bool append, storage_writer **out)
{
    if (!out || !g_storage.inited)
        return -1;
    *out = NULL;
    struct storage_writer *w = calloc(1, sizeof(*w));
    if (!w)
        return -1;
    if (build_path(name, w->final_path, sizeof(w->final_path)) != 0) {
        free(w);
        return -1;
    }
    w->append = append;
    if (append) {
        snprintf(w->temp_path, sizeof(w->temp_path), "%s", w->final_path);
        w->fp = fopen(w->final_path, "ab");
    } else {
        size_t n = strlen(w->final_path);
        if (n + sizeof(".part") > sizeof(w->temp_path)) {
            free(w);
            return -1;
        }
        memcpy(w->temp_path, w->final_path, n);
        memcpy(&w->temp_path[n], ".part", sizeof(".part"));
        w->fp = fopen(w->temp_path, "wb");
    }
    if (!w->fp) {
        free(w);
        return -1;
    }
    *out = w;
    return 0;
}

int storage_write(storage_writer *w, const void *data, size_t len)
{
    if (!w || !w->fp || w->failed)
        return -1;
    if (len == 0)
        return 0;
    if (fwrite(data, 1, len, w->fp) != len) {
        w->failed = true;
        return -1;
    }
    return 0;
}

int storage_close(storage_writer *w, bool commit)
{
    if (!w)
        return -1;
    int rc = 0;
    if (w->fp && fclose(w->fp) != 0)
        rc = -1;
    w->fp = NULL;
    if (!w->append) {
        if (commit && !w->failed)
            rc |= rename(w->temp_path, w->final_path) == 0 ? 0 : -1;
        else
            (void)remove(w->temp_path);
    }
    free(w);
    return rc;
}

int storage_write_file(const char *name, const void *data, size_t len)
{
    storage_writer *w = NULL;
    if (storage_open(name, false, &w) != 0)
        return -1;
    if (storage_write(w, data, len) != 0) {
        (void)storage_close(w, false);
        return -1;
    }
    return storage_close(w, true);
}

int storage_append_file(const char *name, const void *data, size_t len)
{
    storage_writer *w = NULL;
    if (storage_open(name, true, &w) != 0)
        return -1;
    if (storage_write(w, data, len) != 0) {
        (void)storage_close(w, false);
        return -1;
    }
    return storage_close(w, true);
}

uint64_t storage_free_bytes(void)
{
#ifdef __linux__
    struct statvfs st;
    if (statvfs(g_storage.mount, &st) != 0)
        return 0;
    uint64_t total = (uint64_t)st.f_bavail * st.f_frsize;
    uint64_t reserve = (uint64_t)g_storage.reserve_mb * 1024u * 1024u;
    return total > reserve ? total - reserve : 0;
#else
    return 0;
#endif
}

const char *storage_mount_point(void)
{
    return g_storage.mount;
}
