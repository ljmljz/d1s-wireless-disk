#ifndef RTL8852CU_USB_MELIS_H
#define RTL8852CU_USB_MELIS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rtl8852cu_melis_usb_info {
    uint16_t vid, pid;
    uint32_t speed;
    uint8_t iface;
    uint8_t ep_in;
    uint8_t ep_out;
    uint8_t ep_intr;
    uint8_t bulk_out[4];
    int n_bulk_out;
};

int rtl8852cu_usb_melis_init(void);
int rtl8852cu_usb_melis_wifi_present(void);
int rtl8852cu_usb_melis_bt_present(void);
int rtl8852cu_usb_melis_reset(void);
int rtl8852cu_usb_melis_get_wifi(struct rtl8852cu_melis_usb_info *out);
int rtl8852cu_usb_melis_get_bt(struct rtl8852cu_melis_usb_info *out);

int rtl8852cu_usb_wifi_control(uint8_t req_type, uint8_t request,
                               uint16_t value, uint16_t index,
                               void *data, uint16_t len, uint32_t timeout_ms);
int rtl8852cu_usb_wifi_bulk_out(uint8_t ep, const void *data, uint32_t len,
                                uint32_t timeout_ms, uint32_t *actual);
/* Asynchronous bulk-OUT ring: reuses preallocated URBs/buffers and reaps
 * completions on each call, so the single-core TX path does not pay a
 * usb_bulk_msg() URB/semaphore allocation and wait per ACK frame.  A failed
 * completion marks the endpoint wedged and the next call cancels pending URBs
 * and clear_halt()s before resubmitting.  Returns 0 when the frame was
 * submitted, negative otherwise. */
int rtl8852cu_usb_wifi_bulk_out_async(uint8_t ep, const void *data,
                                      uint32_t len, uint32_t timeout_ms);
void rtl8852cu_usb_wifi_tx_ring_stats(uint32_t *inflight,
                                      uint64_t *failed_completions,
                                      int *last_rc);
int rtl8852cu_usb_wifi_bulk_in(uint8_t ep, void *data, uint32_t len,
                               uint32_t timeout_ms, uint32_t *actual);
int rtl8852cu_usb_wifi_clear_halt(uint8_t ep);
/* Async bulk-IN URB ring: keeps n_urbs 32 KiB-class URBs in flight on the
 * Wi-Fi bulk-IN endpoint, invokes cb() in the caller thread for each completed
 * transfer, and stops cleanly when should_stop(stop_ctx) returns nonzero.
 * Avoids the Melis synchronous usb_bulk_msg timeout/unlink path entirely. */
typedef void (*rtl8852cu_usb_rx_cb)(const uint8_t *data, uint32_t len,
                                    void *ctx);
int rtl8852cu_usb_wifi_rx_loop(uint32_t buf_size, int n_urbs,
                               rtl8852cu_usb_rx_cb cb, void *ctx,
                               int (*should_stop)(void *), void *stop_ctx);
int rtl8852cu_usb_bt_control(uint8_t req_type, uint8_t request,
                             uint16_t value, uint16_t index,
                             void *data, uint16_t len, uint32_t timeout_ms);
int rtl8852cu_usb_bt_bulk_out(uint8_t ep, const void *data, uint32_t len,
                              uint32_t timeout_ms, uint32_t *actual);
int rtl8852cu_usb_bt_bulk_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual);
int rtl8852cu_usb_bt_intr_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual);
int rtl8852cu_usb_bt_clear_halt(uint8_t ep);
int rtl8852cu_usb_bt_set_alt0(void);
int rtl8852cu_usb_bt_has_alt1(void);
int rtl8852cu_usb_bt_select_alt1(uint8_t *ep_in, uint8_t *ep_out);

#ifdef __cplusplus
}
#endif

#endif
