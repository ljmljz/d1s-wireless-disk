#ifndef AIRDROP_PLATFORM_H
#define AIRDROP_PLATFORM_H

#include "opendrop_client.h"
#include "opendrop_server.h"

void platform_sleep_ms(unsigned int ms);
unsigned long long platform_uptime_ms(void);
const struct opendrop_transport_ops *platform_airdrop_transport(void);
void platform_airdrop_server_config(struct opendrop_server_config *cfg);

#endif
