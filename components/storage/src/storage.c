#include "storage.h"

static struct {
    struct storage_config cfg;
    uint64_t free_bytes;
} g_storage;

int storage_init(const struct storage_config *cfg)
{
    if (!cfg || !cfg->mount_point)
        return -1;
    g_storage.cfg = *cfg;
    g_storage.free_bytes = 0;
    return 0;
}

int storage_write_file(const char *name, const void *data, size_t len)
{
    (void)name;
    (void)data;
    (void)len;
    return -1;
}

int storage_append_file(const char *name, const void *data, size_t len)
{
    (void)name;
    (void)data;
    (void)len;
    return -1;
}

uint64_t storage_free_bytes(void)
{
    return g_storage.free_bytes;
}

const char *storage_mount_point(void)
{
    return g_storage.cfg.mount_point;
}
