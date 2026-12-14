#ifndef AIRDROP_ARCHIVE_H
#define AIRDROP_ARCHIVE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int airdrop_archive_build_cpio(const char *filename, const void *data,
                               size_t len, uint8_t **out, size_t *out_len);
int airdrop_archive_dvzip_encode(const uint8_t *plain, size_t len,
                                 uint8_t **out, size_t *out_len);
int airdrop_archive_dvzip_decode(const uint8_t *in, size_t len,
                                 uint8_t **out, size_t *out_len);

struct airdrop_byte_sink {
    int (*write)(void *ctx, const void *data, size_t len);
    void *ctx;
};

int airdrop_cpio_begin(const struct airdrop_byte_sink *sink,
                       const char *filename, uint64_t size, uint64_t *written);
int airdrop_cpio_write(const struct airdrop_byte_sink *sink, uint64_t *written,
                       const void *data, size_t len);
int airdrop_cpio_end(const struct airdrop_byte_sink *sink, uint64_t *written);

struct airdrop_dvzip_writer {
    struct airdrop_byte_sink sink;
    uint8_t block[65536];
    size_t used;
    bool failed;
};

int airdrop_dvzip_writer_init(struct airdrop_dvzip_writer *w,
                              const struct airdrop_byte_sink *sink);
int airdrop_dvzip_writer_write(struct airdrop_dvzip_writer *w,
                               const void *data, size_t len);
int airdrop_dvzip_writer_finish(struct airdrop_dvzip_writer *w);

#ifdef __cplusplus
}
#endif

#endif
