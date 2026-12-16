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
    int (*tx_ampdu)(const void *ampdu, uint32_t len);
};

struct awdl_tx_stats {
    uint32_t data_frames;
    uint32_t ampdu_frames;
    uint32_t ampdu_submitted;
    uint32_t addba_requests;
    uint32_t addba_active;
    uint32_t fallback_frames;
    uint32_t rx_ampdu;
    uint32_t rx_reordered;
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
int awdl_on_rx_frame(const void *frame, uint32_t len, int8_t rssi);
int awdl_set_local_addr(const uint8_t addr[AWDL_ETH_ALEN]);
int awdl_set_service_id(const char *service_id);
int awdl_set_peer_ops(const struct awdl_peer_ops *peers);
int awdl_get_master(uint8_t out[AWDL_ETH_ALEN]);
bool awdl_is_synced(void);
awdl_channel_t awdl_current_channel(void);
uint16_t awdl_current_channel_mask(void);
uint64_t awdl_tsf_us(void);
int awdl_send_data(const uint8_t dst[6], const void *payload, uint32_t len);
int awdl_on_rx_ampdu(const void *ampdu, uint32_t len, int8_t rssi);
void awdl_get_tx_stats(struct awdl_tx_stats *out);

#ifdef __cplusplus
}
#endif

#endif
