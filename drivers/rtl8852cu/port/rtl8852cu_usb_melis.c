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

int rtl8852cu_usb_melis_wifi_present(void) { return g_wifi.ready; }
int rtl8852cu_usb_melis_bt_present(void) { return g_bt.ready; }
