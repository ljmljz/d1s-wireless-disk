#ifndef AIRDROP_OPENDROP_H
#define AIRDROP_OPENDROP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct opendrop_config {
    const char *device_name;
    const char *save_dir;
    uint32_t max_file_mb;
};

struct opendrop_callbacks {
    int (*on_discover)(const uint8_t *peer, const char *name);
    int (*on_ask)(const uint8_t *peer, const char *filename, uint64_t size);
    int (*on_upload)(const uint8_t *peer, const char *filename, const void *data, uint32_t len);
    void (*on_done)(const uint8_t *peer, const char *filename, int status);
};

int opendrop_init(const struct opendrop_config *cfg, const struct opendrop_callbacks *cb);
int opendrop_start(void);
int opendrop_stop(void);
int opendrop_poll(void);

#ifdef __cplusplus
}
#endif

#endif
