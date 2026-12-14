#ifndef AIRDROP_OPENDROP_TLS_H
#define AIRDROP_OPENDROP_TLS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/socket.h>

#include "opendrop_client.h"

#ifdef __cplusplus
extern "C" {
#endif

struct opendrop_tls_config {
    const char *hostname;       /* TLS SNI, default "airdrop.local" */
    const char *iface_name;     /* interface for IPv6 link-local scope */
    uint32_t scope_id;          /* overrides iface_name lookup if non-zero */
    bool enable_tls;            /* false = plain TCP (host tooling/tests) */
    int authmode;               /* 0 none, 1 optional, 2 required */
    const uint8_t *ca_cert;     /* optional PEM/DER */
    size_t ca_len;
    const uint8_t *client_cert; /* optional own identity */
    size_t client_cert_len;
    const uint8_t *client_key;
    size_t client_key_len;
    int (*resolve)(void *ctx, const uint8_t peer[6], uint16_t port,
                   struct sockaddr_storage *addr, socklen_t *len);
    void *resolve_ctx;
};

struct opendrop_tls_transport {
    struct opendrop_transport_ops ops;
    struct opendrop_tls_config cfg;
    int fd;
    void *tls_state;
};

int opendrop_tls_transport_init(struct opendrop_tls_transport *t,
                                const struct opendrop_tls_config *cfg);
void opendrop_tls_transport_deinit(struct opendrop_tls_transport *t);

#ifdef __cplusplus
}
#endif

#endif
