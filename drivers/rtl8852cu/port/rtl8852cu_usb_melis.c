#include "rtl8852cu_usb_melis.h"
#include <stdint.h>
#include <string.h>
#include <rtthread.h>
#include <hal_log.h>
#include <usb_core_interface.h>
#include "mod_devicetable.h"
#include <usb.h>
#include <usb_msg.h>
#include "usb_gen_hub.h"

struct melis_usb_iface {
    struct usb_device *udev;
    uint8_t iface_num;
    uint8_t ep_in;
    uint8_t ep_out;
    uint8_t ep_intr;
    uint8_t bulk_out[4];
    int n_bulk_out;
    uint16_t vid;
    uint16_t pid;
    uint32_t speed;
    int has_alt1;
    uint8_t alt1_ep_in;
    uint8_t alt1_ep_out;
    int ready;
};

static struct melis_usb_iface g_wifi;
static struct melis_usb_iface g_bt;
static struct usb_driver g_rtl_drv;
static int g_rtl_registered;
static rt_mutex_t g_ctl_mutex;

static int parse_iface(struct usb_interface *intf, struct melis_usb_iface *out,
                       int want_bt)
{
    struct usb_host_interface *alt;
    struct usb_device *udev;
    struct usb_interface_descriptor *id;
    int i;
    uint8_t bi = 0, bo = 0, ie = 0;

    if (!intf || !intf->cur_altsetting)
        return -1;
    udev = interface_to_usbdev(intf);
    if (!udev)
        return -1;
    alt = intf->cur_altsetting;
    id = &alt->desc;

    if (!want_bt) {
        if (id->bInterfaceClass != 0xff ||
            id->bInterfaceSubClass != 0xff ||
            id->bInterfaceProtocol != 0xff)
            return -1;
    } else {
        if (id->bInterfaceClass != 0xe0 ||
            id->bInterfaceSubClass != 0x01 ||
            id->bInterfaceProtocol != 0x01)
            return -1;
    }

    for (i = 0; i < alt->desc.bNumEndpoints; i++) {
        struct usb_endpoint_descriptor *ep = &alt->endpoint[i].desc;
        int type = ep->bmAttributes & 0x03;
        int in = (ep->bEndpointAddress & 0x80) != 0;
        if (type == 2 && !in && !bo)
            bo = ep->bEndpointAddress;
        else if (type == 2 && in && !bi)
            bi = ep->bEndpointAddress;
        else if (type == 3 && in && !ie)
            ie = ep->bEndpointAddress;
    }
    if (!bi || !bo)
        return -1;
    if (want_bt && !ie)
        return -1;

    memset(out, 0, sizeof(*out));
    for (i = 0; i < alt->desc.bNumEndpoints; i++) {
        struct usb_endpoint_descriptor *ep = &alt->endpoint[i].desc;
        if ((ep->bmAttributes & 0x03) == 2 &&
            !(ep->bEndpointAddress & 0x80) && out->n_bulk_out < 4)
            out->bulk_out[out->n_bulk_out++] = ep->bEndpointAddress;
    }
    out->udev = udev;
    out->iface_num = id->bInterfaceNumber;
    out->ep_in = bi;
    out->ep_out = bo;
    out->ep_intr = ie;
    out->vid = udev->descriptor.idVendor;
    out->pid = udev->descriptor.idProduct;
    out->speed = udev->speed;
    out->ready = 1;
    return 0;
}

static int rtl_probe(struct usb_interface *intf, const struct usb_device_id *id)
{
    struct usb_host_interface *alt = intf->cur_altsetting;
    bool is_bt = alt && alt->desc.bInterfaceClass == 0xe0;
    struct melis_usb_iface tmp;
    int rc;

    if (parse_iface(intf, &tmp, is_bt ? 1 : 0) != 0)
        return -ENODEV;

    /* Log every endpoint for bring-up visibility. */
    printf("[rtl_usb] %s iface=%u vid=%04x pid=%04x speed=%u ep_in=0x%02x ep_out=0x%02x ep_intr=0x%02x\n",
           is_bt ? "BT" : "WiFi", tmp.iface_num, tmp.vid, tmp.pid, tmp.speed,
           tmp.ep_in, tmp.ep_out, tmp.ep_intr);
    if (alt && alt->desc.bNumEndpoints) {
        for (int i = 0; i < alt->desc.bNumEndpoints; i++) {
            struct usb_endpoint_descriptor *ep = &alt->endpoint[i].desc;
            printf("[rtl_usb]   ep[%d] addr=0x%02x attr=0x%02x mps=%u\n", i,
                   ep->bEndpointAddress, ep->bmAttributes,
                   ep->wMaxPacketSize & 0x7ff);
        }
    }
    if (is_bt) {
        /* Record alternate settings (bulk serialization mode = alt 1). */
        tmp.has_alt1 = 0;
        tmp.alt1_ep_in = 0;
        tmp.alt1_ep_out = 0;
        printf("[rtl_usb] BT altsettings=%u\n", intf->num_altsetting);
        for (unsigned a = 0; a < intf->num_altsetting; a++) {
            struct usb_host_interface *ha = &intf->altsetting[a];
            printf("[rtl_usb]   alt[%u] alt=%u eps=%u\n", a,
                   ha->desc.bAlternateSetting, ha->desc.bNumEndpoints);
            uint8_t ai = 0, ao = 0;
            for (int e = 0; e < ha->desc.bNumEndpoints; e++) {
                struct usb_endpoint_descriptor *ep = &ha->endpoint[e].desc;
                printf("[rtl_usb]     ep[%d] addr=0x%02x attr=0x%02x mps=%u\n",
                       e, ep->bEndpointAddress, ep->bmAttributes,
                       ep->wMaxPacketSize & 0x7ff);
                if ((ep->bmAttributes & 0x03) == 2) {
                    if (ep->bEndpointAddress & 0x80)
                        ai = ep->bEndpointAddress;
                    else
                        ao = ep->bEndpointAddress;
                }
            }
            if (ha->desc.bAlternateSetting == 1 && ai && ao) {
                tmp.has_alt1 = 1;
                tmp.alt1_ep_in = ai;
                tmp.alt1_ep_out = ao;
            }
        }
        /* Some composite Realtek parts expose two e0/01 interfaces; keep the
         * HCI interface (with interrupt endpoint), preferring the first. */
        if (!g_bt.ready ||
            (!g_bt.ep_intr && tmp.ep_intr) ||
            (tmp.ep_intr == g_bt.ep_intr && tmp.iface_num < g_bt.iface_num))
            g_bt = tmp;
    } else {
        /* A 0xff/0xff/0xff interface with the most bulk-OUT pipes is the
         * Wi-Fi HCI/wlan function; prefer it if another ff interface exists. */
        if (!g_wifi.ready || tmp.n_bulk_out > g_wifi.n_bulk_out) {
            g_wifi = tmp;
            /* Smoke-test Realtek vendor control read: REG_SYS_CFG2 (0x00FC). */
            if (g_ctl_mutex) {
                uint8_t chip = 0;
                rt_mutex_take(g_ctl_mutex, RT_WAITING_FOREVER);
                rc = usb_control_msg(tmp.udev, usb_rcvctrlpipe(tmp.udev, 0), 5,
                                     0xc0, 0x00fc, 0, &chip, 1, 500);
                rt_mutex_release(g_ctl_mutex);
                printf("[rtl_usb] control 0xC0/5 reg 0x00fc rc=%d chip_id=0x%02x\n",
                       rc, chip);
            }
        }
    }
    (void)id;
    return 0;
}

static void rtl_disconnect(struct usb_interface *intf)
{
    struct usb_device *udev = intf ? interface_to_usbdev(intf) : NULL;
    if (udev) {
        if (g_wifi.udev == udev)
            memset(&g_wifi, 0, sizeof(g_wifi));
        if (g_bt.udev == udev)
            memset(&g_bt, 0, sizeof(g_bt));
    }
}

static struct usb_device_id rtl_match_table[] = {
    { .match_flags = USB_DEVICE_ID_MATCH_INT_INFO,
      .bInterfaceClass = 0xff, .bInterfaceSubClass = 0xff,
      .bInterfaceProtocol = 0xff, .driver_info = 1 },
    { .match_flags = USB_DEVICE_ID_MATCH_INT_INFO,
      .bInterfaceClass = 0xe0, .bInterfaceSubClass = 0x01,
      .bInterfaceProtocol = 0x01, .driver_info = 2 },
    { 0 }
};

int rtl8852cu_usb_melis_reset(void)
{
    struct usb_device *udev = g_wifi.ready ? g_wifi.udev :
                              (g_bt.ready ? g_bt.udev : NULL);
    if (!udev)
        return -19;
    int rc = usb_reset_device(udev);
    printf("[rtl_usb] usb_reset_device rc=%d\n", rc);
    return rc;
}

int rtl8852cu_usb_melis_init(void)
{
    int rc;
    if (g_rtl_registered)
        return 0;
    if (!g_ctl_mutex)
        g_ctl_mutex = rt_mutex_create("rtlctl", RT_IPC_FLAG_FIFO);
    memset(&g_rtl_drv, 0, sizeof(g_rtl_drv));
    USB_INIT_LIST_HEAD(&g_rtl_drv.virt_dev_list);
    g_rtl_drv.func_drv_name = "RTL8852CU USB";
    g_rtl_drv.func_drv_auther = "airdrop";
    g_rtl_drv.probe = rtl_probe;
    g_rtl_drv.disconnect = rtl_disconnect;
    g_rtl_drv.match_table = rtl_match_table;
    rc = usb_host_func_drv_reg(&g_rtl_drv);
    printf("[rtl_usb] register driver rc=%d wifi=%d bt=%d\n", rc,
           g_wifi.ready, g_bt.ready);
    if (rc == 0)
        g_rtl_registered = 1;
    return rc;
}

int rtl8852cu_usb_melis_get_bt(struct rtl8852cu_melis_usb_info *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (!g_bt.ready)
        return -1;
    out->vid = g_bt.vid;
    out->pid = g_bt.pid;
    out->speed = g_bt.speed;
    out->iface = g_bt.iface_num;
    out->ep_in = g_bt.ep_in;
    out->ep_out = g_bt.ep_out;
    out->ep_intr = g_bt.ep_intr;
    out->n_bulk_out = g_bt.n_bulk_out;
    memcpy(out->bulk_out, g_bt.bulk_out, sizeof(out->bulk_out));
    return 0;
}

static int melis_dev_ctrl(struct usb_device *udev, uint8_t req_type,
                          uint8_t request, uint16_t value, uint16_t index,
                          void *data, uint16_t len, uint32_t timeout_ms)
{
    unsigned int pipe;
    int rc;
    if (!udev)
        return -19;
    pipe = (req_type & 0x80) ? usb_rcvctrlpipe(udev, 0)
                             : usb_sndctrlpipe(udev, 0);
    if (!g_ctl_mutex)
        g_ctl_mutex = rt_mutex_create("rtlctl", RT_IPC_FLAG_FIFO);
    if (g_ctl_mutex)
        rt_mutex_take(g_ctl_mutex, RT_WAITING_FOREVER);
    rc = usb_control_msg(udev, pipe, request, req_type, value, index, data,
                         len, timeout_ms ? (int)timeout_ms : 500);
    if (g_ctl_mutex)
        rt_mutex_release(g_ctl_mutex);
    if (rc < 0)
        printf("[rtl_usb] ctrl req_type=0x%02x req=0x%02x val=0x%04x len=%u rc=%d\n",
               req_type, request, value, (unsigned)len, rc);
    return rc;
}

static int melis_dev_bulk(struct usb_device *udev, unsigned int pipe,
                          void *data, uint32_t len, uint32_t timeout_ms,
                          uint32_t *actual, int intr)
{
    int act = 0;
    int rc;
    if (!udev)
        return -19;
    if (actual)
        *actual = 0;
    if (intr)
        pipe = (pipe & ~0x7fffffffu) | usb_rcvintpipe(udev, pipe & 0x0f);
    rc = usb_bulk_msg(udev, pipe, data, (int)len, &act,
                      timeout_ms ? (int)timeout_ms : 500);
    if (actual)
        *actual = act > 0 ? (uint32_t)act : 0;
    return rc;
}

int rtl8852cu_usb_bt_control(uint8_t req_type, uint8_t request,
                             uint16_t value, uint16_t index,
                             void *data, uint16_t len, uint32_t timeout_ms)
{
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    return melis_dev_ctrl(g_bt.udev, req_type, request, value, index, data,
                          len, timeout_ms);
}

int rtl8852cu_usb_bt_bulk_out(uint8_t ep, const void *data, uint32_t len,
                              uint32_t timeout_ms, uint32_t *actual)
{
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    return melis_dev_bulk(g_bt.udev, usb_sndbulkpipe(g_bt.udev, ep & 0x0f),
                          (void *)data, len, timeout_ms, actual, 0);
}

int rtl8852cu_usb_bt_bulk_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual)
{
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    return melis_dev_bulk(g_bt.udev, usb_rcvbulkpipe(g_bt.udev, ep & 0x0f),
                          data, len, timeout_ms, actual, 0);
}

int rtl8852cu_usb_bt_intr_in(uint8_t ep, void *data, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual)
{
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    return melis_dev_bulk(g_bt.udev, usb_rcvintpipe(g_bt.udev, ep & 0x0f),
                          data, len, timeout_ms, actual, 0);
}

int rtl8852cu_usb_bt_set_alt0(void)
{
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    int rc = usb_set_interface(g_bt.udev, g_bt.iface_num, 0);
    printf("[rtl_usb] BT set interface %u alt0 rc=%d\n", g_bt.iface_num, rc);
    return rc;
}

int rtl8852cu_usb_bt_has_alt1(void)
{
    return g_bt.ready && g_bt.has_alt1;
}

int rtl8852cu_usb_bt_select_alt1(uint8_t *ep_in, uint8_t *ep_out)
{
    if (!g_bt.ready || !g_bt.udev || !g_bt.has_alt1)
        return -19;
    int rc = usb_set_interface(g_bt.udev, g_bt.iface_num, 1);
    printf("[rtl_usb] BT set interface %u alt1 rc=%d\n", g_bt.iface_num, rc);
    if (rc != 0)
        return rc;
    g_bt.ep_in = g_bt.alt1_ep_in;
    g_bt.ep_out = g_bt.alt1_ep_out;
    g_bt.ep_intr = 0;
    if (ep_in)
        *ep_in = g_bt.ep_in;
    if (ep_out)
        *ep_out = g_bt.ep_out;
    return 0;
}

int rtl8852cu_usb_bt_clear_halt(uint8_t ep)
{
    unsigned int pipe;
    if (!g_bt.ready || !g_bt.udev)
        return -19;
    if (ep & 0x80) {
        if (g_bt.ep_intr && ep == g_bt.ep_intr)
            pipe = usb_rcvintpipe(g_bt.udev, ep & 0x0f);
        else
            pipe = usb_rcvbulkpipe(g_bt.udev, ep & 0x0f);
    } else {
        pipe = usb_sndbulkpipe(g_bt.udev, ep & 0x0f);
    }
    return usb_clear_halt(g_bt.udev, pipe);
}

int rtl8852cu_usb_melis_get_wifi(struct rtl8852cu_melis_usb_info *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (!g_wifi.ready)
        return -1;
    out->vid = g_wifi.vid;
    out->pid = g_wifi.pid;
    out->speed = g_wifi.speed;
    out->iface = g_wifi.iface_num;
    out->ep_in = g_wifi.ep_in;
    out->ep_out = g_wifi.ep_out;
    out->ep_intr = g_wifi.ep_intr;
    out->n_bulk_out = g_wifi.n_bulk_out;
    memcpy(out->bulk_out, g_wifi.bulk_out, sizeof(out->bulk_out));
    return 0;
}

int rtl8852cu_usb_wifi_control(uint8_t req_type, uint8_t request,
                               uint16_t value, uint16_t index,
                               void *data, uint16_t len, uint32_t timeout_ms)
{
    struct usb_device *udev;
    unsigned int pipe;
    int rc;
    if (!g_wifi.ready || !g_wifi.udev)
        return -19;
    udev = g_wifi.udev;
    pipe = (req_type & 0x80) ? usb_rcvctrlpipe(udev, 0)
                             : usb_sndctrlpipe(udev, 0);
    if (!g_ctl_mutex)
        g_ctl_mutex = rt_mutex_create("rtlctl", RT_IPC_FLAG_FIFO);
    if (g_ctl_mutex)
        rt_mutex_take(g_ctl_mutex, RT_WAITING_FOREVER);
    rc = usb_control_msg(udev, pipe, request, req_type, value, index, data,
                         len, timeout_ms ? (int)timeout_ms : 500);
    if (g_ctl_mutex)
        rt_mutex_release(g_ctl_mutex);
    return rc;
}

int rtl8852cu_usb_wifi_bulk_out(uint8_t ep, const void *data, uint32_t len,
                                uint32_t timeout_ms, uint32_t *actual)
{
    int act = 0;
    int rc;
    if (!g_wifi.ready || !g_wifi.udev)
        return -19;
    if (actual)
        *actual = 0;
    rc = usb_bulk_msg(g_wifi.udev, usb_sndbulkpipe(g_wifi.udev, ep),
                      (void *)data, (int)len, &act,
                      timeout_ms ? (int)timeout_ms : 500);
    if (actual)
        *actual = act > 0 ? (uint32_t)act : 0;
    return rc;
}

/* ---- asynchronous bulk-OUT ring ----------------------------------------
 * Melis usb_bulk_msg() allocates/frees a URB and a completion semaphore per
 * call and blocks the main thread until the card consumes each frame.  AWDL
 * ACKs are submitted one frame at a time (about 150/s, ~200 us each), so the
 * single core spends 0.6 s per upload just waiting; the card also never sees
 * more than one ACK descriptor at a time.  Keep a small fixed ring of URBs
 * reused across calls, reap completed slots on the next submit, and only
 * block if the ring is actually full.  Completion runs in EHCI IRQ context
 * and only publishes status/actual through an atomic state. */
#define WIFI_TX_RING_SLOTS 16
/* One Kestrel USB TX aggregation burst packs up to 32 [WD+MPDU] blocks
 * (32 x ~1.6 KiB + 8-byte alignment) into one bulk-OUT URB. */
#define WIFI_TX_SLOT_BYTES 65536
#define WIFI_TX_FREE 0
#define WIFI_TX_INFLIGHT 1
#define WIFI_TX_DONE 2

struct wifi_tx_slot {
    struct urb *urb;
    uint8_t *buf;
    volatile int state;
    volatile int cancelled;
    volatile int status;
    volatile int actual;
    uint32_t len;
    uint8_t ep;
};

struct wifi_tx_ring {
    struct wifi_tx_slot slots[WIFI_TX_RING_SLOTS];
    int inited;
    volatile int wedged;
    uint8_t wedged_ep;
    volatile uint32_t failed_completions;
    volatile int last_rc;
    uint32_t fail_logs;
};

static struct wifi_tx_ring g_tx_ring;

static void wifi_tx_complete(struct urb *urb)
{
    struct wifi_tx_slot *s = (struct wifi_tx_slot *)urb->context;
    if (!s || !urb)
        return;
    s->status = urb->status;
    s->actual = urb->actual_length;
    __atomic_store_n(&s->state, WIFI_TX_DONE, __ATOMIC_RELEASE);
}

static int wifi_tx_ring_init(void)
{
    struct wifi_tx_ring *r = &g_tx_ring;
    if (r->inited)
        return 0;
    for (int i = 0; i < WIFI_TX_RING_SLOTS; i++) {
        struct wifi_tx_slot *s = &r->slots[i];
        s->buf = (uint8_t *)hal_malloc_align(WIFI_TX_SLOT_BYTES, 64);
        s->urb = usb_alloc_urb(0);
        if (!s->buf || !s->urb) {
            if (s->buf) hal_free_align(s->buf);
            if (s->urb) usb_free_urb(s->urb);
            for (int j = 0; j < i; j++) {
                usb_free_urb(r->slots[j].urb);
                hal_free_align(r->slots[j].buf);
            }
            memset(r, 0, sizeof(*r));
            return -12;
        }
        __atomic_store_n(&s->state, WIFI_TX_FREE, __ATOMIC_RELAXED);
        __atomic_store_n(&s->cancelled, 0, __ATOMIC_RELAXED);
    }
    r->inited = 1;
    return 0;
}

static int wifi_tx_reap(void)
{
    struct wifi_tx_ring *r = &g_tx_ring;
    int free_slots = 0;
    for (int i = 0; i < WIFI_TX_RING_SLOTS; i++) {
        struct wifi_tx_slot *s = &r->slots[i];
        int st = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
        if (st == WIFI_TX_FREE) {
            free_slots++;
            continue;
        }
        if (st != WIFI_TX_DONE)
            continue;
        int status = s->status;
        int actual = s->actual;
        int cancelled = __atomic_load_n(&s->cancelled, __ATOMIC_ACQUIRE);
        if (!cancelled && (status != 0 || actual != (int)s->len)) {
            int err = status ? status : -5;
            __atomic_add_fetch(&r->failed_completions, 1, __ATOMIC_RELAXED);
            r->last_rc = err;
            if (!r->wedged) {
                r->wedged = 1;
                r->wedged_ep = s->ep;
            }
            uint32_t nlog = r->fail_logs++;
            if (nlog < 8 || (nlog % 500u) == 0)
                printf("[wifi] TX async ep=0x%02x fail status=%d act=%d/%u\n",
                       s->ep, status, actual, (unsigned)s->len);
        }
        __atomic_store_n(&s->cancelled, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&s->state, WIFI_TX_FREE, __ATOMIC_RELEASE);
        free_slots++;
    }
    return free_slots;
}

static void wifi_tx_recover(uint8_t ep)
{
    struct wifi_tx_ring *r = &g_tx_ring;
    int pending = 0;
    for (int i = 0; i < WIFI_TX_RING_SLOTS; i++) {
        struct wifi_tx_slot *s = &r->slots[i];
        if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) == WIFI_TX_INFLIGHT &&
            s->ep == ep) {
            __atomic_store_n(&s->cancelled, 1, __ATOMIC_RELEASE);
            usb_kill_urb(s->urb);
            pending++;
        }
    }
    for (int i = 0; i < 20 && pending; i++) {
        (void)wifi_tx_reap();
        pending = 0;
        for (int j = 0; j < WIFI_TX_RING_SLOTS; j++) {
            struct wifi_tx_slot *s = &r->slots[j];
            if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) == WIFI_TX_INFLIGHT &&
                s->ep == ep)
                pending++;
        }
        if (pending)
            rt_thread_delay(rt_tick_from_millisecond(5));
    }
    int hr = rtl8852cu_usb_wifi_clear_halt(ep);
    printf("[wifi] TX async ep=0x%02x recover pending=%d clear_halt rc=%d\n",
           ep, pending, hr);
    if (hr == 0)
        r->wedged = 0;
}

void rtl8852cu_usb_wifi_tx_ring_stats(uint32_t *inflight,
                                      uint64_t *failed_completions,
                                      int *last_rc)
{
    struct wifi_tx_ring *r = &g_tx_ring;
    uint32_t n = 0;
    for (int i = 0; i < WIFI_TX_RING_SLOTS; i++) {
        if (__atomic_load_n(&r->slots[i].state, __ATOMIC_ACQUIRE) ==
            WIFI_TX_INFLIGHT)
            n++;
    }
    if (inflight) *inflight = n;
    if (failed_completions)
        *failed_completions =
            __atomic_load_n(&r->failed_completions, __ATOMIC_RELAXED);
    if (last_rc) *last_rc = r->last_rc;
}

int rtl8852cu_usb_wifi_bulk_out_async(uint8_t ep, const void *data,
                                      uint32_t len, uint32_t timeout_ms)
{
    struct wifi_tx_ring *r = &g_tx_ring;
    if (!g_wifi.ready || !g_wifi.udev || !data || !len)
        return -19;
    if (len > WIFI_TX_SLOT_BYTES)
        return -90;
    if (wifi_tx_ring_init() != 0)
        return -12;

    int free_slots = wifi_tx_reap();
    if (r->wedged) {
        wifi_tx_recover(r->wedged_ep);
        free_slots = wifi_tx_reap();
    }

    uint32_t tmo = timeout_ms ? timeout_ms : 250u;
    if (tmo > 250u)
        tmo = 250u;
    uint32_t waited_ms = 0;
    while (free_slots <= 0) {
        if (waited_ms >= tmo) {
            int err = -110;
            __atomic_add_fetch(&r->failed_completions, 1, __ATOMIC_RELAXED);
            r->last_rc = err;
            if (!r->wedged) {
                r->wedged = 1;
                r->wedged_ep = ep;
            }
            return err;
        }
        rt_thread_delay(rt_tick_from_millisecond(1));
        waited_ms++;
        free_slots = wifi_tx_reap();
        if (r->wedged) {
            wifi_tx_recover(r->wedged_ep);
            free_slots = wifi_tx_reap();
        }
    }

    struct wifi_tx_slot *s = NULL;
    for (int i = 0; i < WIFI_TX_RING_SLOTS; i++) {
        if (__atomic_load_n(&r->slots[i].state, __ATOMIC_ACQUIRE) ==
            WIFI_TX_FREE) {
            s = &r->slots[i];
            break;
        }
    }
    if (!s)
        return -11;
    memcpy(s->buf, data, len);
    s->len = len;
    s->ep = ep;
    s->status = 0;
    s->actual = 0;
    __atomic_store_n(&s->cancelled, 0, __ATOMIC_RELAXED);
    usb_fill_bulk_urb(s->urb, g_wifi.udev,
                      usb_sndbulkpipe(g_wifi.udev, ep),
                      s->buf, (int)len, wifi_tx_complete, s);
    __atomic_store_n(&s->state, WIFI_TX_INFLIGHT, __ATOMIC_RELEASE);
    int rc = usb_submit_urb(s->urb, 0);
    if (rc != 0) {
        __atomic_store_n(&s->state, WIFI_TX_FREE, __ATOMIC_RELEASE);
        __atomic_add_fetch(&r->failed_completions, 1, __ATOMIC_RELAXED);
        r->last_rc = rc;
        if (!r->wedged) {
            r->wedged = 1;
            r->wedged_ep = ep;
        }
        uint32_t nlog = r->fail_logs++;
        if (nlog < 8 || (nlog % 500u) == 0)
            printf("[wifi] TX async ep=0x%02x submit rc=%d len=%u\n",
                   ep, rc, (unsigned)len);
        return rc;
    }
    return 0;
}

int rtl8852cu_usb_wifi_bulk_in(uint8_t ep, void *data, uint32_t len,
                               uint32_t timeout_ms, uint32_t *actual)
{
    int act = 0;
    int rc;
    if (!g_wifi.ready || !g_wifi.udev)
        return -19;
    if (actual)
        *actual = 0;
    rc = usb_bulk_msg(g_wifi.udev, usb_rcvbulkpipe(g_wifi.udev, ep),
                      data, (int)len, &act,
                      timeout_ms ? (int)timeout_ms : 500);
    if (actual)
        *actual = act > 0 ? (uint32_t)act : 0;
    return rc;
}

int rtl8852cu_usb_wifi_clear_halt(uint8_t ep)
{
    unsigned int pipe;
    if (!g_wifi.ready || !g_wifi.udev)
        return -19;
    pipe = (ep & 0x80) ? usb_rcvbulkpipe(g_wifi.udev, ep & 0x0f)
                       : usb_sndbulkpipe(g_wifi.udev, ep & 0x0f);
    return usb_clear_halt(g_wifi.udev, pipe);
}

/* ---- asynchronous bulk-IN ring -----------------------------------------
 * The Melis synchronous usb_bulk_msg() path allocates a URB + semaphore per
 * transfer and, on timeout, unlinks the URB.  With several worker threads
 * waiting on a 500 ms bulk-IN timeout, AWDL closed windows routinely timed out
 * and the unlink/giveback race could corrupt the completion semaphore (seen as
 * rt_sem_release assertion / hcd_ops_unlink_urb PANIC) or leave URBs stuck.
 * Keep n URBs permanently in flight instead; completion runs in EHCI IRQ
 * context and only marks the slot + posts a semaphore.  The caller's RX thread
 * processes completed buffers, then resubmits the same URB. */
struct wifi_rx_ring;
struct wifi_rx_slot {
    struct wifi_rx_ring *ring;
    struct urb *urb;
    uint8_t *buf;
    uint32_t buf_size;
    int index;
    volatile int in_flight;
    volatile int status;
    volatile int actual;
};

struct wifi_rx_ring {
    struct wifi_rx_slot *slots;
    int n;
    rt_sem_t sem;
    volatile uint32_t done_mask;
    volatile int inflight;
};

static void wifi_rx_complete(struct urb *urb)
{
    struct wifi_rx_slot *s = (struct wifi_rx_slot *)urb->context;
    struct wifi_rx_ring *r;
    if (!s || !s->ring || !s->urb)
        return;
    r = s->ring;
    s->status = urb->status;
    s->actual = urb->actual_length;
    __atomic_store_n(&s->in_flight, 0, __ATOMIC_RELEASE);
    __atomic_fetch_or(&r->done_mask, 1u << s->index, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&r->inflight, 1, __ATOMIC_RELEASE);
    if (r->sem)
        rt_sem_release(r->sem);
}

static int wifi_rx_submit(struct wifi_rx_slot *s)
{
    struct wifi_rx_ring *r = s->ring;
    usb_fill_bulk_urb(s->urb, g_wifi.udev,
                      usb_rcvbulkpipe(g_wifi.udev, g_wifi.ep_in),
                      s->buf, (int)s->buf_size, wifi_rx_complete, s);
    __atomic_store_n(&s->in_flight, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&r->inflight, 1, __ATOMIC_RELEASE);
    int rc = usb_submit_urb(s->urb, 0);
    if (rc != 0) {
        __atomic_store_n(&s->in_flight, 0, __ATOMIC_RELEASE);
        __atomic_sub_fetch(&r->inflight, 1, __ATOMIC_RELEASE);
    }
    return rc;
}

int rtl8852cu_usb_wifi_rx_loop(uint32_t buf_size, int n_urbs,
                               rtl8852cu_usb_rx_cb cb, void *ctx,
                               int (*should_stop)(void *), void *stop_ctx)
{
    struct wifi_rx_ring *r;
    int rc = 0;
    if (!g_wifi.ready || !g_wifi.udev)
        return -19;
    if (n_urbs < 1) n_urbs = 1;
    if (n_urbs > 16) n_urbs = 16;
    if (buf_size < 512) buf_size = 512;
    r = (struct wifi_rx_ring *)calloc(1, sizeof(*r));
    if (!r)
        return -12;
    r->slots = (struct wifi_rx_slot *)calloc((size_t)n_urbs, sizeof(*r->slots));
    r->sem = rt_sem_create("wrxring", 0, RT_IPC_FLAG_FIFO);
    if (!r->slots || !r->sem) {
        if (r->sem) rt_sem_delete(r->sem);
        free(r->slots);
        free(r);
        return -12;
    }
    r->n = n_urbs;
    for (int i = 0; i < n_urbs; i++) {
        struct wifi_rx_slot *s = &r->slots[i];
        s->ring = r;
        s->index = i;
        s->buf_size = buf_size;
        s->buf = (uint8_t *)hal_malloc_align(buf_size, 64);
        s->urb = usb_alloc_urb(0);
        if (!s->buf || !s->urb) {
            /* Release everything allocated so far and exit. */
            for (int j = 0; j < i; j++) {
                usb_free_urb(r->slots[j].urb);
                hal_free_align(r->slots[j].buf);
            }
            if (s->buf) hal_free_align(s->buf);
            if (s->urb) usb_free_urb(s->urb);
            rt_sem_delete(r->sem);
            free(r->slots);
            free(r);
            return -12;
        }
        rc = wifi_rx_submit(s);
        if (rc != 0) {
            printf("[wifi] RX ring submit[%d] rc=%d\n", i, rc);
            for (int j = 0; j <= i; j++) {
                if (r->slots[j].in_flight) usb_kill_urb(r->slots[j].urb);
                usb_free_urb(r->slots[j].urb);
                hal_free_align(r->slots[j].buf);
            }
            rt_sem_delete(r->sem);
            free(r->slots);
            free(r);
            return rc;
        }
    }
    rt_tick_t wait_ticks = rt_tick_from_millisecond(20);
    for (;;) {
        if (should_stop && should_stop(stop_ctx))
            break;
        if (rt_sem_take(r->sem, wait_ticks) != RT_EOK)
            continue;
        for (;;) {
            uint32_t mask = __atomic_exchange_n(&r->done_mask, 0,
                                                __ATOMIC_ACQUIRE);
            if (!mask)
                break;
            while (mask) {
                int idx = __builtin_ctz(mask);
                mask &= mask - 1u;
                struct wifi_rx_slot *s = &r->slots[idx];
                int st = s->status;
                int act = s->actual;
                if (act > 0 && cb)
                    cb(s->buf, (uint32_t)act, ctx);
                if (should_stop && should_stop(stop_ctx)) {
                    /* Do not resubmit this slot; loop exit will drain. */
                    goto stopping;
                }
                (void)st;
                if (wifi_rx_submit(s) != 0)
                    rt_thread_delay(rt_tick_from_millisecond(2));
            }
        }
    }
stopping:
    /* Cancel still-in-flight URBs and wait for their givebacks before freeing
     * any buffer/URB.  If giveback never arrives, leak rather than UAF. */
    for (int i = 0; i < r->n; i++) {
        if (__atomic_load_n(&r->slots[i].in_flight, __ATOMIC_ACQUIRE)) {
            usb_kill_urb(r->slots[i].urb);
        }
    }
    for (int i = 0; i < 400; i++) {
        if (__atomic_load_n(&r->inflight, __ATOMIC_ACQUIRE) == 0)
            break;
        (void)rt_sem_take(r->sem, rt_tick_from_millisecond(5));
        /* Clear completion bits; no resubmission on stop. */
        (void)__atomic_exchange_n(&r->done_mask, 0, __ATOMIC_ACQUIRE);
    }
    if (__atomic_load_n(&r->inflight, __ATOMIC_ACQUIRE) == 0) {
        for (int i = 0; i < r->n; i++) {
            usb_free_urb(r->slots[i].urb);
            hal_free_align(r->slots[i].buf);
        }
        rt_sem_delete(r->sem);
        free(r->slots);
        free(r);
        return 0;
    }
    printf("[wifi] RX ring stop timeout inflight=%d (leaking ring)\n",
           r->inflight);
    return -16;
}

int rtl8852cu_usb_melis_wifi_present(void) { return g_wifi.ready; }
int rtl8852cu_usb_melis_bt_present(void) { return g_bt.ready; }
