#ifndef AIRDROP_PLATFORM_H
#define AIRDROP_PLATFORM_H

#include <stdint.h>
#include "opendrop_client.h"
#include "opendrop_server.h"

void platform_sleep_ms(unsigned int ms);
unsigned long long platform_uptime_ms(void);
const struct opendrop_transport_ops *platform_airdrop_transport(void);
void platform_airdrop_server_config(struct opendrop_server_config *cfg);
void platform_set_paths(const char *save_dir, const char *iface);
void platform_set_identity(const char *cert_path, const char *key_path);
void platform_set_airdrop_port(uint16_t port);
uint16_t platform_airdrop_port(void);
void platform_set_ifindex(uint32_t ifindex);
uint32_t platform_get_ifindex(void);

#endif
