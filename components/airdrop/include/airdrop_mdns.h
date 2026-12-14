#ifndef AIRDROP_MDNS_H
#define AIRDROP_MDNS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRDROP_MDNS_INSTANCE_MAX 64
#define AIRDROP_MDNS_TXT_MAX 128
#define AIRDROP_MDNS_PEERS_MAX 8

struct airdrop_mdns_info {
    char instance[AIRDROP_MDNS_INSTANCE_MAX];
    char service[AIRDROP_MDNS_INSTANCE_MAX];
    char txt[AIRDROP_MDNS_TXT_MAX];
    uint16_t port;
    uint8_t ipv4[4];
    bool has_ipv4;
};

struct airdrop_mdns_peer {
    uint8_t addr[6];
    char instance[AIRDROP_MDNS_INSTANCE_MAX];
    uint16_t port;
};

int airdrop_mdns_init(const char *instance_name, uint16_t port);
int airdrop_mdns_start(void);
int airdrop_mdns_stop(void);
int airdrop_mdns_poll(void);
int airdrop_mdns_note_peer(const uint8_t addr[6], const char *instance,
                           uint16_t port);
int airdrop_mdns_get_peers(struct airdrop_mdns_peer *out, int max);
size_t airdrop_mdns_build_announce(uint8_t *buf, size_t cap,
                                   const char *instance, uint16_t port);
size_t airdrop_mdns_build_query(uint8_t *buf, size_t cap, const char *service);
int airdrop_mdns_parse(const void *packet, size_t len,
                       struct airdrop_mdns_info *info);
int airdrop_mdns_handle_packet(const void *packet, size_t len,
                               void *resp, size_t cap, size_t *resp_len);

#ifdef __cplusplus
}
#endif

#endif
