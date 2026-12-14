#ifndef AWDL_FRAME_H
#define AWDL_FRAME_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_ACTION_HDR_LEN 40
#define AWDL_FRAME_MAX 512
#define AWDL_INSTANCE_MAX 17
#define AWDL_MAC_LEN 6

#define AWDL_SUBTYPE_PSF 0
#define AWDL_SUBTYPE_MIF 3

enum awdl_tlv_tag {
    AWDL_TLV_SERVICE_RESPONSE = 0x02,
    AWDL_TLV_SYNC_PARAMS = 0x04,
    AWDL_TLV_ELECTION_PARAMS = 0x05,
    AWDL_TLV_SERVICE_PARAMS = 0x06,
    AWDL_TLV_HT_CAPABILITIES = 0x07,
    AWDL_TLV_DATA_PATH_STATE = 0x0c,
    AWDL_TLV_ARPA = 0x10,
    AWDL_TLV_CHAN_SEQ = 0x12,
    AWDL_TLV_VERSION = 0x15,
    AWDL_TLV_ELECTION_V2 = 0x18
};

struct awdl_mif_params {
    const uint8_t *src;
    const uint8_t *master;
    const char *instance;
    uint32_t metric;
    uint32_t counter;
    uint32_t tsf_us;
    uint16_t aw_seq;
    uint8_t channel;
    bool have_window;
    uint32_t rx_now_us;
    uint32_t phase_us;
};

struct awdl_frame_info {
    uint8_t src[AWDL_MAC_LEN];
    uint8_t dst[AWDL_MAC_LEN];
    uint8_t bssid[AWDL_MAC_LEN];
    uint8_t subtype;
    uint32_t phy_tx;
    uint32_t target_tx;
    bool has_master;
    uint8_t master[AWDL_MAC_LEN];
    uint32_t metric;
    uint32_t counter;
    bool has_aw_seq;
    uint16_t aw_seq;
    bool has_chanseq;
    uint8_t chan_seq[16];
    uint8_t channel;
    uint16_t ch6_mask;
    bool has_service;
    char instance[AWDL_INSTANCE_MAX];
    bool is_data;
    bool is_qos;
    uint16_t seq;
    const uint8_t *payload;
    uint32_t payload_len;
};

size_t awdl_frame_build_mif(uint8_t *buf, size_t cap,
                            const struct awdl_mif_params *params);
bool awdl_frame_parse(const uint8_t *frame, size_t len,
                      struct awdl_frame_info *info);
size_t awdl_frame_build_data(uint8_t *buf, size_t cap,
                             const uint8_t src[AWDL_MAC_LEN],
                             const uint8_t dst[AWDL_MAC_LEN],
                             const uint8_t bssid[AWDL_MAC_LEN],
                             const void *payload, size_t payload_len);
uint16_t awdl_chanseq_ch6_mask(const uint8_t slot[16]);

#ifdef __cplusplus
}
#endif

#endif
