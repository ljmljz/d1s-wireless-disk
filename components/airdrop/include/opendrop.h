#ifndef AIRDROP_OPENDROP_H
#define AIRDROP_OPENDROP_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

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
    int (*on_upload)(const uint8_t *peer, const char *filename,
                     const void *data, uint32_t len);
    void (*on_done)(const uint8_t *peer, const char *filename, int status);
};

struct opendrop_upload {
    void *writer;
    uint8_t peer[6];
    char name[256];
    uint64_t size;
    uint64_t written;
    bool failed;
};

int opendrop_init(const struct opendrop_config *cfg,
                  const struct opendrop_callbacks *cb);
int opendrop_start(void);
int opendrop_stop(void);
int opendrop_poll(void);
int opendrop_handle_http(const void *req, size_t len, void *resp, size_t cap,
                         size_t *resp_len);
int opendrop_handle_awdl_data(const uint8_t peer[6], const void *payload,
                              size_t len);
int opendrop_build_discover(uint8_t *buf, size_t cap, size_t *out_len);
int opendrop_upload_cpio(const uint8_t peer[6], const void *data, size_t len);
int opendrop_upload_begin(struct opendrop_upload *u, const uint8_t peer[6],
                          const char *name, uint64_t size);
int opendrop_upload_write(struct opendrop_upload *u, const void *data, size_t len);
int opendrop_upload_end(struct opendrop_upload *u, int status);

struct opendrop_upload_stream;
struct opendrop_upload_stream *opendrop_upload_stream_begin(void);
int opendrop_upload_stream_write(struct opendrop_upload_stream *u,
                                 const void *data, size_t len);
bool opendrop_upload_stream_complete(const struct opendrop_upload_stream *u);
int opendrop_upload_stream_end(struct opendrop_upload_stream *u, int status);

#ifdef __cplusplus
}
#endif

#endif
