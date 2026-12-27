#ifndef AWDL_BRIDGE_H
#define AWDL_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct awdl_bridge;

struct awdl_bridge_config {
    const char *ifname;        /* TAP name, default awdl0 */
    uint8_t self_mac[6];       /* AWDL MAC == TAP MAC */
    uint8_t bssid[6];          /* AWDL BSSID */
    void (*tx_notify)(void);   /* wake the AWDL loop after queueing output */
};

/* Open/configure the TAP interface (IFF_TAP, MAC = AWDL MAC, MTU 1500, UP) and
 * add our RFC4291 IPv6 link-local address. Requires CAP_NET_ADMIN / root. */
struct awdl_bridge *awdl_bridge_open(const struct awdl_bridge_config *cfg,
                                     char *err, size_t err_cap);
void awdl_bridge_close(struct awdl_bridge *b);

int awdl_bridge_fd(const struct awdl_bridge *b);
int awdl_bridge_ifindex(const struct awdl_bridge *b);
const uint8_t *awdl_bridge_self_mac(const struct awdl_bridge *b);
const uint8_t *awdl_bridge_ipv6(const struct awdl_bridge *b);

typedef int (*awdl_bridge_tx_cb)(const void *frame, uint32_t len, void *ctx);

/* Read pending Ethernet frames from the TAP and encode them as AWDL 802.11
 * data frames (LLC SNAP 00:17:f2/0800 + awdl_data head 0x0403 + ethertype). */
int awdl_bridge_poll_tap(struct awdl_bridge *b, awdl_bridge_tx_cb tx, void *ctx);
void awdl_bridge_replay_ack(struct awdl_bridge *b, awdl_bridge_tx_cb tx,
                            void *ctx);
void awdl_bridge_set_ack_interval_us(struct awdl_bridge *b, uint32_t interval_us);
void awdl_bridge_report_tx(struct awdl_bridge *b);

/* Feed one received 802.11 frame (no FCS) into the bridge. Data frames are
 * translated back to Ethernet frames and written to the TAP; returns 1 when
 * forwarded. */
int awdl_bridge_rx_80211(struct awdl_bridge *b, const uint8_t *frame,
                         uint32_t len);
void awdl_bridge_rx_flush(struct awdl_bridge *b, uint64_t now_us);

struct awdl_bridge_rx_stats {
    uint64_t rx_calls;
    uint64_t rx_forwarded;
    uint64_t eth_frames;
    uint64_t eth_bytes;
    uint64_t amsdu_frames;
    uint64_t amsdu_subframes;
    uint64_t amsdu_bad_subframes;
    uint64_t rx_retry;
    uint64_t rx_seq_dup;
    uint64_t rx_seq_gap;
    uint64_t rx_seq_ooo;
    uint64_t join_offered;
    uint64_t join_segments;
    uint64_t join_packets;
    uint64_t join_joined;
    uint64_t join_direct;
    uint64_t join_flush_closed;
    uint64_t join_flush_full;
    uint64_t join_flush_forced;
};
void awdl_bridge_reset_seq_diag(struct awdl_bridge *b);
void awdl_bridge_get_rx_stats(const struct awdl_bridge *b,
                              struct awdl_bridge_rx_stats *out);

struct awdl_bridge_tx_stats {
    uint64_t sent;
    uint64_t dropped;
    uint64_t coalesced;
    uint64_t pending;
};
void awdl_bridge_get_tx_stats(const struct awdl_bridge *b,
                              struct awdl_bridge_tx_stats *out);

/* Add a permanent IPv6 neighbor (RFC4291 link-local derived from peer MAC). */
int awdl_bridge_add_neighbor(struct awdl_bridge *b, const uint8_t peer_mac[6]);

/* Pure frame codecs (exposed for host tests). */
size_t awdl_bridge_encode_data(const uint8_t *eth, size_t eth_len,
                               const uint8_t self_mac[6],
                               const uint8_t bssid[6], uint16_t seq,
                               uint8_t *out, size_t cap);
int awdl_bridge_decode_data(const uint8_t *frame, uint32_t len,
                            uint8_t *eth, size_t eth_cap);

/* RFC4291 link-local address <-> MAC helpers. */
void awdl_bridge_mac_to_linklocal(const uint8_t mac[6], uint8_t ip6[16]);
bool awdl_bridge_linklocal_to_mac(const uint8_t ip6[16], uint8_t mac[6]);

#ifdef __cplusplus
}
#endif

#endif
