#ifndef AIRDROP_ARCHIVE_H
#define AIRDROP_ARCHIVE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int airdrop_archive_build_cpio(const char *filename, const void *data,
                               size_t len, uint8_t **out, size_t *out_len);
int airdrop_archive_dvzip_encode(const uint8_t *plain, size_t len,
                                 uint8_t **out, size_t *out_len);
int airdrop_archive_dvzip_decode(const uint8_t *in, size_t len,
                                 uint8_t **out, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
