#ifndef AIRDROP_OPENDROP_SERVER_H
#define AIRDROP_OPENDROP_SERVER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct opendrop_server_config {
    uint16_t port;
    bool enable_tls;
    const uint8_t *cert;
    size_t cert_len;
    const uint8_t *key;
    size_t key_len;
    size_t max_request; /* 0 = 32 MiB */
};

struct opendrop_server {
    int fd;
    uint16_t port;
    struct opendrop_server_config cfg;
};

int opendrop_server_start(struct opendrop_server *s,
                          const struct opendrop_server_config *cfg);
int opendrop_server_poll(struct opendrop_server *s);
uint16_t opendrop_server_port(const struct opendrop_server *s);
void opendrop_server_stop(struct opendrop_server *s);
void opendrop_server_set_verbose(int on);
int opendrop_server_upload_active(void);

#ifdef __cplusplus
}
#endif

#endif
