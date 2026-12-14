#ifndef STORAGE_H
#define STORAGE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct storage_config {
    const char *mount_point;
    uint32_t reserve_mb;
};

int storage_init(const struct storage_config *cfg);
int storage_write_file(const char *name, const void *data, size_t len);
int storage_append_file(const char *name, const void *data, size_t len);
uint64_t storage_free_bytes(void);
const char *storage_mount_point(void);

#ifdef __cplusplus
}
#endif

#endif
