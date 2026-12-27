#ifndef RTL8822CU_USB_MELIS_H
#define RTL8822CU_USB_MELIS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rtl_melis_usb_info {
    uint16_t vid, pid;
    uint32_t speed;
    uint8_t iface;
    uint8_t ep_in;
    uint8_t ep_out;
    uint8_t ep_intr;
    uint8_t bulk_out[4];
    int n_bulk_out;
};

int rtl8822cu_usb_melis_init(void);
int rtl8822cu_usb_melis_wifi_present(void);
int rtl8822cu_usb_melis_bt_present(void);
int rtl8822cu_usb_melis_get_wifi(struct rtl_melis_usb_info *out);
int rtl8822cu_usb_melis_get_bt(struct rtl_melis_usb_info *out);

int rtl8822cu_usb_wifi_control(uint8_t req_type, uint8_t request,
                               uint16_t value, uint16_t index,
                               void *data, uint16_t len, uint32_t timeout_ms);
int rtl8822cu_usb_wifi_bulk_out(uint8_t ep, const void *data, uint32_t len,
                                uint32_t timeout_ms, uint32_t *actual);
/* Asynchronous bulk-OUT ring: reuses preallocated URBs/buffers and reaps
 * completions on each call, avoiding a usb_bulk_msg() URB/semaphore alloc and
 * wait per AWDL ACK frame. Returns 0 when submitted, negative otherwise. */
int rtl8822cu_usb_wifi_bulk_out_async(uint8_t ep, const void *data,
                                      uint32_t len, uint32_t timeout_ms);
void rtl8822cu_usb_wifi_tx_ring_stats(uint32_t *inflight,
                                      uint64_t *failed_completions,
                                      int *last_rc);
int rtl8822cu_usb_wifi_bulk_in(uint8_t ep, void *data, uint32_t len,
                               uint32_t timeout_ms, uint32_t *actual);
/* Async bulk-IN URB ring: keeps n_urbs buffers permanently in flight on the
 * Wi-Fi bulk-IN endpoint, invokes cb() in the caller thread for each completed
 * transfer, and stops cleanly when should_stop(stop_ctx) returns nonzero.
 * Avoids Melis synchronous usb_bulk_msg() per-read URB/semaphore allocation
 * and the timeout/unlink path. */
typedef void (*rtl8822cu_usb_rx_cb)(const uint8_t *data, uint32_t len,
                                     void *ctx);
int rtl8822cu_usb_wifi_rx_loop(uint32_t buf_size, int n_urbs,
                               rtl8822cu_usb_rx_cb cb, void *ctx,
                               int (*should_stop)(void *), void *stop_ctx);
int rtl8822cu_usb_wifi_clear_halt(uint8_t ep);
int rtl8822cu_usb_bt_control(uint8_t req_type, uint8_t request,
                             uint16_t value, uint16_t index,
                             void *data, uint16_t len, uint32_t timeout_ms);
int rtl8822cu_usb_bt_bulk_out(uint8_t ep, const void *data, uint32_t len,
                              uint32_t timeout_ms, uint32_t *actual);
int rtl8822cu_usb_bt_bulk_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual);
int rtl8822cu_usb_bt_intr_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual);

#ifdef __cplusplus
}
#endif

#endif
