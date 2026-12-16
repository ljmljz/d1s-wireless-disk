#ifndef MDNS_RESPONDER_H
#define MDNS_RESPONDER_H

#include <stdint.h>
#include <stddef.h>

struct mdns_responder;

typedef void (*mdns_peer_cb)(const uint8_t mac[6], const char *instance,
                             uint16_t port, void *ctx);

struct mdns_responder *mdns_responder_start(int ifindex, uint16_t port,
                                            const uint8_t ipv6[16],
                                            const char *instance,
                                            const char *display_name,
                                            mdns_peer_cb on_peer, void *ctx,
                                            char *err, size_t err_cap);
void mdns_responder_stop(struct mdns_responder *r);
int mdns_responder_poll(struct mdns_responder *r);

#endif
