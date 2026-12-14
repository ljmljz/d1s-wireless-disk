#ifndef STORAGE_H
#define STORAGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct storage_config {
    const char *mount_point;
    uint32_t reserve_mb;
};

typedef struct storage_writer storage_writer;

int storage_init(const struct storage_config *cfg);
int storage_open(const char *name, bool append, storage_writer **out);
int storage_write(storage_writer *w, const void *data, size_t len);
int storage_close(storage_writer *w, bool commit);
int storage_write_file(const char *name, const void *data, size_t len);
int storage_append_file(const char *name, const void *data, size_t len);
int storage_sanitize_name(const char *in, char *out, size_t cap);
uint64_t storage_free_bytes(void);
const char *storage_mount_point(void);

#ifdef __cplusplus
}
#endif

#endif
