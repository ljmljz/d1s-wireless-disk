#ifndef AIRDROP_WEBUI_H
#define AIRDROP_WEBUI_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WEBUI_MAX_PEERS 16

struct webui_peer {
    uint8_t addr[6];
    char name[64];
    uint16_t port;
    int8_t rssi;
};

struct webui_callbacks {
    int (*get_peers)(struct webui_peer *out, int max);
    int (*on_send)(const uint8_t peer[6], const char *name,
                   const void *data, size_t len);
    int (*on_send_path)(const uint8_t peer[6], const char *name,
                        const char *path, uint64_t size);
};

int webui_init(const struct webui_callbacks *cb);
int webui_handle_http(const void *req, size_t len, void *resp, size_t cap,
                      size_t *resp_len);
int webui_parse_send_target(const char *target, uint8_t peer[6], char *name,
                            size_t name_cap);
int webui_has_send_path(void);
int webui_dispatch_send_path(const char *target, const char *path,
                             uint64_t size);

struct webui_server {
    int fd;
    uint16_t port;
};

int webui_server_start(struct webui_server *s, uint16_t port);
int webui_server_poll(struct webui_server *s);
uint16_t webui_server_port(const struct webui_server *s);
void webui_server_stop(struct webui_server *s);

#ifdef __cplusplus
}
#endif

#endif
