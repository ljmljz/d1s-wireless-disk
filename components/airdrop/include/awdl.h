#ifndef AIRDROP_AWDL_H
#define AIRDROP_AWDL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_ETH_ALEN 6
#define AWDL_CHAN_COUNT 3

typedef enum {
    AWDL_CHAN_6 = 0,
    AWDL_CHAN_44,
    AWDL_CHAN_149,
} awdl_channel_t;

struct awdl_peer {
    uint8_t addr[AWDL_ETH_ALEN];
    uint16_t election_metric;
    uint16_t election_counter;
    int8_t rssi;
};

struct awdl_radio_ops {
    int (*set_channel)(awdl_channel_t chan);
    int (*get_tsf)(uint64_t *tsf_us);
    int (*tx_frame)(const void *frame, uint32_t len);
    int (*set_monitor)(bool enable);
    int (*set_filter)(const uint8_t *bssid);
};

struct awdl_peer_ops {
    void (*on_peer_added)(const struct awdl_peer *peer);
    void (*on_peer_removed)(const uint8_t addr[AWDL_ETH_ALEN]);
    void (*on_frame)(const void *frame, uint32_t len, int8_t rssi);
};

int awdl_init(const struct awdl_radio_ops *radio, const struct awdl_peer_ops *peers);
int awdl_start(void);
int awdl_stop(void);
int awdl_poll(void);
int awdl_get_peers(struct awdl_peer *out, int max);

#ifdef __cplusplus
}
#endif

#endif
