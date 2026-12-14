#ifndef AIRDROP_MDNS_H
#define AIRDROP_MDNS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int airdrop_mdns_init(const char *instance_name, uint16_t port);
int airdrop_mdns_start(void);
int airdrop_mdns_stop(void);
int airdrop_mdns_poll(void);

#ifdef __cplusplus
}
#endif

#endif
