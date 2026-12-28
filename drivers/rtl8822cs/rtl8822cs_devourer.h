#ifndef RTL8822CS_DEVOURER_H
#define RTL8822CS_DEVOURER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rtl8822cs_dev;

struct rtl8822cs_dev_config {
    uint16_t vid;               /* 0 = 0x0bda */
    uint16_t pid;               /* 0 = 0xc82c */
    uint8_t channel;            /* default 6 (AWDL probe channel) */
    uint8_t width_mhz;          /* 20 / 40 / 80 (default 20) */
    const char *tx_mode;        /* devourer TxMode spec, default "6M" */
    int retry_limit;            /* 0 -> default 7 */
    bool skip_reset;            /* skip libusb_reset_device on open */
    bool enable_rx;             /* start bulk-IN RX loop (default true) */
    int rx_urbs;                /* concurrent bulk-IN workers (0/1..64, default 16) */
    int rx_agg_size;            /* USB RX-DMA agg size 1..5 (0=default 3) */
    int rx_agg_timeout;         /* USB RX-DMA agg timeout 1..32 (0=default 32) */
    int tx_report;              /* TX CCX report sampling divisor (0=off) */
    bool rx_keep_corrupted;     /* accept CRC/ICV-marked RX (MAC loopback test) */
    bool data_rate_set;         /* override unicast-data TX MCS below */
    uint8_t data_mcs;           /* 0..9 (VHT1SS, 80 MHz on 5 GHz) */
    int log_level;              /* 0 trace .. 5 silent; -1 = default Warn */
    const char *lock_dir;       /* exclusive adapter lock directory, NULL=/tmp */
    void (*rx_notify)(void);    /* optional wake after parsing a USB batch */
};

struct rtl8822cs_dev_info {
    char chip_name[32];
    char marketing_names[64];
    uint8_t mac[6];
    bool has_mac;
    uint8_t channel;
    uint8_t width_mhz;
    bool rx_running;
};

typedef void (*rtl8822cs_rx_cb)(const void *frame, uint32_t len,
                                int8_t rssi, uint32_t tsfl,
                                uint16_t rate, uint8_t bw, bool ampdu,
                                void *ctx);

/* Open the RTL8822CS through libusb, detach the kernel rtw88/btusb drivers,
 * bring up the Realtek Jaguar3 8822C backend and start monitor RX. */
struct rtl8822cs_dev *rtl8822cs_dev_open(const struct rtl8822cs_dev_config *cfg,
                                         char *err, size_t err_cap);
void rtl8822cs_dev_close(struct rtl8822cs_dev *dev);

/* Bind the device to the generic rtw_raw_backend so that
 * rtl8822cs_awdl_radio_ops() (drivers/rtl8822cs/port/rtl8822cs_awdl.c) drives
 * this adapter. Must be called after open. */
int rtl8822cs_dev_bind_raw(struct rtl8822cs_dev *dev);

/* Drain queued RX frames on the caller's thread and dispatch rx callback. */
int rtl8822cs_dev_poll(struct rtl8822cs_dev *dev);
void rtl8822cs_dev_set_rx(struct rtl8822cs_dev *dev, rtl8822cs_rx_cb cb,
                          void *ctx);
uint32_t rtl8822cs_dev_rx_dropped(struct rtl8822cs_dev *dev);

int rtl8822cs_dev_get_info(struct rtl8822cs_dev *dev,
                           struct rtl8822cs_dev_info *out);
int rtl8822cs_dev_get_mac(struct rtl8822cs_dev *dev, uint8_t out[6]);
int rtl8822cs_dev_get_tsf(struct rtl8822cs_dev *dev, uint64_t *tsf_us);
int rtl8822cs_dev_set_channel(struct rtl8822cs_dev *dev, uint8_t channel,
                              uint8_t width_mhz);
int rtl8822cs_dev_tx_frame(struct rtl8822cs_dev *dev, const void *frame,
                           uint32_t len);
int rtl8822cs_dev_tx_frames(struct rtl8822cs_dev *dev,
                            const void *const *frames,
                            const uint32_t *lens, int count);
int rtl8822cs_dev_tx_inflight(struct rtl8822cs_dev *dev, uint32_t *out);
int rtl8822cs_dev_tx_stats(struct rtl8822cs_dev *dev,
                           uint64_t *submitted, uint64_t *failed,
                           uint32_t *inflight);
struct rtl8822cs_dev_tx_report_stats {
    uint64_t reports;
    uint64_t ok;
    uint64_t drop;
    uint64_t ok_bridge;
    uint64_t drop_bridge;
    uint64_t ok_single;
    uint64_t drop_single;
    uint64_t retries_sum;
    uint64_t retries_max;
    uint64_t final_rate_hist[128];
    uint64_t ok_rate_hist[128];
    uint64_t drop_rate_hist[128];
    uint64_t lat_count;
    uint64_t lat_sum_us;
    uint64_t lat_max_us;
    uint64_t lat_hist[5];
};
int rtl8822cs_dev_tx_report_stats(struct rtl8822cs_dev *dev,
                                  struct rtl8822cs_dev_tx_report_stats *out);
int rtl8822cs_dev_rx_agg_stats(struct rtl8822cs_dev *dev,
                               uint64_t *frames, uint64_t *paggr,
                               uint64_t *ppdus, uint32_t *max_run);

struct rtl8822cs_dev_rx_timing {
    uint64_t data_frames;
    uint64_t data_bytes;
    uint64_t gap_hist[8];   /* <=100us,250,500,1ms,2ms,5ms,10ms,>10ms */
    uint64_t gap_total_us;
    uint64_t gap_max_us;
    uint64_t gap_count;
    uint64_t tsf_gap_hist[8];
    uint64_t tsf_gap_total_us;
    uint64_t tsf_gap_max_us;
    uint64_t tsf_gap_count;
    uint64_t poll_frames;
    uint64_t poll_delay_sum_us;
    uint64_t poll_delay_max_us;
    uint64_t q_drops;
    uint32_t q_max_depth;
    uint64_t usb_rx_ok;
    uint64_t usb_rx_bytes;
    uint64_t usb_rx_timeouts;
    uint64_t usb_rx_errs;
    uint32_t usb_rx_max_len;
    uint64_t crc_errs;
    uint64_t icv_errs;
    uint64_t crc_data;
    uint64_t crc_self;
    uint64_t crc_long;
    uint64_t tsf_regress;
    /* Data-PPDU aggregation histogram: index 0 = 1 MPDU, .. 7 = 8+ MPDUs. */
    uint64_t data_ppdu_hist[8];
    /* Raw RX PHY-status averages (rssi[0]>0 / valid type1 snr samples). */
    uint64_t signal_count;
    uint64_t rssi_sum;
    uint64_t snr_count;
    int64_t snr_sum;
    uint32_t rssi_min;
    uint32_t rssi_max;
    int32_t snr_min;
    int32_t snr_max;
};
int rtl8822cs_dev_rx_timing_stats(struct rtl8822cs_dev *dev,
                                  struct rtl8822cs_dev_rx_timing *out);
void rtl8822cs_dev_set_rx_data_filter(struct rtl8822cs_dev *dev,
                                      const uint8_t mac[6]);
int rtl8822cs_dev_get_cca(struct rtl8822cs_dev *dev, bool *primary_disabled,
                          bool *edcca_disabled);
int rtl8822cs_dev_set_cca(struct rtl8822cs_dev *dev, bool primary_disabled,
                          bool edcca_disabled);
int rtl8822cs_dev_set_tx_power_offset(struct rtl8822cs_dev *dev, int qdb);
int rtl8822cs_dev_set_ack_responder(struct rtl8822cs_dev *dev,
                                    const uint8_t mac[6]);
/* Jaguar3's hardware ACK responder is also its hardware BlockAck responder
 * (MACID + net_type gate, no per-peer BA CAM entry). Verify that gate is
 * armed for `own` before the host accepts a peer's ADDBA request. */
int rtl8822cs_dev_accept_block_ack(struct rtl8822cs_dev *dev,
                                   const uint8_t own[6], const uint8_t peer[6],
                                   uint8_t tid, uint16_t ssn, uint16_t win);
int rtl8822cs_dev_set_ampdu_mode(struct rtl8822cs_dev *dev, bool enabled,
                                 uint8_t max_num, bool no_ack);
int rtl8822cs_dev_set_mac_loopback(struct rtl8822cs_dev *dev, bool enable);
int rtl8822cs_dev_read_reg32(struct rtl8822cs_dev *dev, uint16_t reg,
                             uint32_t *out);
struct rtl8822cs_dev_rx_err_stats {
    uint16_t cck_ok, ofdm_ok, ht_ok, vht_ok;
    uint16_t cck_err, ofdm_err, ht_err, vht_err;
    uint16_t cck_fa, ofdm_fa, ht_fa, drop;
};
int rtl8822cs_dev_rx_err_stats(struct rtl8822cs_dev *dev,
                               struct rtl8822cs_dev_rx_err_stats *out,
                               bool reset);

#ifdef __cplusplus
}
#endif

#endif
