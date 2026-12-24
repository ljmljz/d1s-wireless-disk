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

/* Measured Apple DvZip record grain. */
#define AIRDROP_DVZIP_GRAIN (128u * 1024u)

struct airdrop_dvzip_writer {
    struct airdrop_byte_sink sink;
    uint8_t block[AIRDROP_DVZIP_GRAIN];
    size_t used;
    bool failed;
};

/* Exact length of the CPIO archive airdrop_cpio_begin/write/end will emit. */
uint64_t airdrop_cpio_total_len(const char *filename, uint64_t size);
/* Exact wire length of the deterministic stored-zlib DvZip body. */
uint64_t airdrop_dvzip_body_len(uint64_t archive_len);

int airdrop_dvzip_writer_init(struct airdrop_dvzip_writer *w,
                              const struct airdrop_byte_sink *sink);
int airdrop_dvzip_writer_write(struct airdrop_dvzip_writer *w,
                               const void *data, size_t len);
int airdrop_dvzip_writer_finish(struct airdrop_dvzip_writer *w);

/* Incremental DVZip / gzip / raw-CPIO reader: feed HTTP body chunks and write
 * the decoded CPIO byte stream to `sink` without holding the whole upload in
 * memory. */
struct airdrop_dvzip_reader {
    void *impl;
};
int airdrop_dvzip_reader_init(struct airdrop_dvzip_reader *r,
                              const struct airdrop_byte_sink *sink);
int airdrop_dvzip_reader_write(struct airdrop_dvzip_reader *r,
                               const void *data, size_t len);
int airdrop_dvzip_reader_finish(struct airdrop_dvzip_reader *r);
void airdrop_dvzip_reader_free(struct airdrop_dvzip_reader *r);

#ifdef __cplusplus
}
#endif

#endif
