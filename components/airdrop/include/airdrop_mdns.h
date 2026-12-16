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
    uint8_t ipv6[16];
    bool has_ipv6;
};

struct airdrop_mdns_peer {
    uint8_t addr[6];
    char instance[AIRDROP_MDNS_INSTANCE_MAX];
    uint16_t port;
};

int airdrop_mdns_init(const char *instance_name, uint16_t port);
int airdrop_mdns_set_ipv6(const uint8_t addr[16]);
int airdrop_mdns_start(void);
int airdrop_mdns_stop(void);
int airdrop_mdns_poll(void);
int airdrop_mdns_note_peer(const uint8_t addr[6], const char *instance,
                           uint16_t port);
int airdrop_mdns_get_peers(struct airdrop_mdns_peer *out, int max);
size_t airdrop_mdns_build_announce(uint8_t *buf, size_t cap,
                                   const char *instance, uint16_t port);
/* Apple-compatible _airdrop._tcp response: 12-hex service_id as instance,
 * host <service_id>.local, PTR/SRV/TXT/AAAA/NSEC (no A record), cache-flush
 * classes and 4500/120 TTLs (matching nekodrop's mdns.rs Service::response). */
size_t airdrop_mdns_build_service_response(uint8_t *buf, size_t cap,
                                           const char *service_id,
                                           uint16_t port,
                                           const uint8_t ipv6[16],
                                           uint32_t flags,
                                           const char *display_name);
size_t airdrop_mdns_build_query(uint8_t *buf, size_t cap, const char *service);
int airdrop_mdns_parse(const void *packet, size_t len,
                       struct airdrop_mdns_info *info);
int airdrop_mdns_handle_packet(const void *packet, size_t len,
                               void *resp, size_t cap, size_t *resp_len);

#ifdef __cplusplus
}
#endif

#endif
