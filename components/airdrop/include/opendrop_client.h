#ifndef AIRDROP_OPENDROP_CLIENT_H
#define AIRDROP_OPENDROP_CLIENT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum opendrop_send_result {
    OPENDROP_SEND_OK = 0,
    OPENDROP_SEND_DECLINED,
    OPENDROP_SEND_FAILED,
};

struct opendrop_transport_ops {
    void *priv;
    int (*connect)(void *priv, const uint8_t peer[6], uint16_t port);
    int (*send)(void *priv, const void *data, size_t len);
    int (*recv)(void *priv, void *buf, size_t cap, size_t *out_len);
    void (*close)(void *priv);
};

int opendrop_client_discover(const uint8_t peer[6], uint16_t port,
                             const struct opendrop_transport_ops *transport);
struct opendrop_reader {
    void *ctx;
    int (*read)(void *ctx, void *buf, size_t cap, size_t *out_len);
};

int opendrop_client_send_file(const uint8_t peer[6], uint16_t port,
                              const char *sender_name, const char *filename,
                              const void *data, size_t len,
                              const struct opendrop_transport_ops *transport,
                              enum opendrop_send_result *result);
int opendrop_client_send_reader(const uint8_t peer[6], uint16_t port,
                                const char *sender_name, const char *filename,
                                uint64_t file_size,
                                const struct opendrop_reader *reader,
                                const struct opendrop_transport_ops *transport,
                                enum opendrop_send_result *result);
int opendrop_client_send_path(const uint8_t peer[6], uint16_t port,
                              const char *sender_name, const char *filename,
                              const char *path, uint64_t file_size,
                              const struct opendrop_transport_ops *transport,
                              enum opendrop_send_result *result);
int opendrop_build_ask(uint8_t *out, size_t cap, size_t *out_len,
                       const char *sender_name, const char *filename,
                       uint64_t size);

#ifdef __cplusplus
}
#endif

#endif
