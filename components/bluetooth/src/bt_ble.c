#include "bt_ble.h"
#include "bt_hci.h"

#include <stdio.h>
#include <string.h>

#define HCI_OGF_LE 0x08
#define HCI_OGF_CTRL 0x03
#define HCI_OGF_INFO 0x04

#define HCI_OP_RESET             bt_hci_opcode(0x0003, HCI_OGF_CTRL)
#define HCI_OP_READ_BD_ADDR      bt_hci_opcode(0x0009, HCI_OGF_INFO)
#define HCI_OP_LE_SET_ADV_PARAM  bt_hci_opcode(0x0006, HCI_OGF_LE)
#define HCI_OP_LE_SET_ADV_DATA   bt_hci_opcode(0x0008, HCI_OGF_LE)
#define HCI_OP_LE_SET_ADV_ENABLE bt_hci_opcode(0x000a, HCI_OGF_LE)
#define HCI_OP_LE_SET_SCAN_PARAM bt_hci_opcode(0x000b, HCI_OGF_LE)
#define HCI_OP_LE_SET_SCAN_EN    bt_hci_opcode(0x000c, HCI_OGF_LE)
#define HCI_OP_SET_EVENT_MASK    bt_hci_opcode(0x0001, HCI_OGF_CTRL)
#define HCI_OP_LE_SET_EVENT_MASK bt_hci_opcode(0x0001, HCI_OGF_LE)

static struct {
    bool inited;
    bool advertising;
    bool scanning;
    uint16_t adv_interval;
    struct bt_ble_adv_report reports[BT_BLE_REPORTS_MAX];
    int report_head;
    int report_count;
} g_ble;

static void put16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static int cmd_status(uint16_t opcode, const void *params, uint8_t plen)
{
    uint8_t resp[8];
    size_t rlen = sizeof(resp);
    memset(resp, 0, sizeof(resp));
    int rc = bt_hci_cmd(opcode, params, plen, resp, &rlen);
    if (rc != 0)
        return rc;
    if (rlen >= 1 && resp[0] != 0)
        return -1;
    return 0;
}

int bt_ble_init(void)
{
    if (!bt_hci_ready())
        return -1;
    memset(&g_ble, 0, sizeof(g_ble));
    if (cmd_status(HCI_OP_RESET, NULL, 0) != 0)
        return -1;
    {
        /* Enable the LE Meta event (bit 61) in the legacy event mask and the
         * LE Advertising Report subevent in the LE event mask; otherwise the
         * controller scans but never forwards any LE Advertising Reports. */
        uint8_t events[8] = {0xff, 0xff, 0xfb, 0xff, 0, 0, 0, 0x20};
        int rc = cmd_status(HCI_OP_SET_EVENT_MASK, events, sizeof(events));
        printf("[ble] set event mask rc=%d\n", rc);
        uint8_t le_events[8] = {0x03, 0, 0, 0, 0, 0, 0, 0};
        rc = cmd_status(HCI_OP_LE_SET_EVENT_MASK, le_events,
                        sizeof(le_events));
        printf("[ble] set LE event mask rc=%d\n", rc);
    }
    g_ble.inited = true;
    return 0;
}

int bt_ble_read_bd_addr(uint8_t out[6])
{
    if (!out || !g_ble.inited)
        return -1;
    uint8_t resp[8];
    size_t rlen = sizeof(resp);
    memset(resp, 0, sizeof(resp));
    if (bt_hci_cmd(HCI_OP_READ_BD_ADDR, NULL, 0, resp, &rlen) != 0)
        return -1;
    if (rlen >= 7 && resp[0] == 0)
        memcpy(out, &resp[1], 6);
    else if (rlen >= 6)
        memcpy(out, resp, 6);
    else
        return -1;
    return 0;
}

int bt_ble_advertise_start(const uint8_t *adv, size_t len, uint16_t interval_ms)
{
    if (!g_ble.inited || !adv || len == 0 || len > BT_BLE_ADV_MAX)
        return -1;
    if (g_ble.advertising)
        return 0;
    if (interval_ms < 20)
        interval_ms = 20;
    if (interval_ms > 10240)
        interval_ms = 10240;
    uint16_t interval = (uint16_t)((uint32_t)interval_ms * 8u / 5u);
    if (interval < 0x0020)
        interval = 0x0020;
    if (interval > 0x4000)
        interval = 0x4000;

    uint8_t p[15];
    memset(p, 0, sizeof(p));
    put16le(&p[0], interval);
    put16le(&p[2], interval);
    p[4] = 0x03;
    p[5] = 0x00;
    p[6] = 0x00;
    p[13] = 0x07;
    p[14] = 0x00;
    int rc = cmd_status(HCI_OP_LE_SET_ADV_PARAM, p, sizeof(p));
    if (rc != 0) {
        printf("[ble] LE Set Adv Param rc=%d\n", rc);
        return -1;
    }

    uint8_t data[32];
    memset(data, 0, sizeof(data));
    data[0] = (uint8_t)len;
    memcpy(&data[1], adv, len);
    rc = cmd_status(HCI_OP_LE_SET_ADV_DATA, data, sizeof(data));
    if (rc != 0) {
        printf("[ble] LE Set Adv Data rc=%d\n", rc);
        return -1;
    }

    uint8_t en = 0x01;
    rc = cmd_status(HCI_OP_LE_SET_ADV_ENABLE, &en, 1);
    if (rc != 0) {
        printf("[ble] LE Set Adv Enable rc=%d\n", rc);
        return -1;
    }
    {
        /* HCI_LE_Read_Advertising_Channel_TX_Power (OGF 0x08, OCF 0x0007):
         * confirm the firmware advertises the expected RF power state. */
        uint8_t resp[8];
        size_t rlen = sizeof(resp);
        memset(resp, 0, sizeof(resp));
        int trc = bt_hci_cmd(bt_hci_opcode(0x0007, HCI_OGF_LE), NULL, 0,
                             resp, &rlen);
        if (trc == 0 && rlen >= 2)
            printf("[ble] adv enabled interval=0x%04x len=%u data=%02x %02x "
                   "%02x %02x %02x %02x tx_power=%d dBm\n",
                   interval, (unsigned)len, adv[0], adv[1], adv[2], adv[3],
                   adv[4], adv[5], (int)(int8_t)resp[1]);
        else
            printf("[ble] adv enabled interval=0x%04x len=%u "
                   "read_tx_power rc=%d rlen=%u\n",
                   interval, (unsigned)len, trc, (unsigned)rlen);
    }
    g_ble.advertising = true;
    g_ble.adv_interval = interval;
    return 0;
}

int bt_ble_advertise_stop(void)
{
    if (!g_ble.inited)
        return -1;
    uint8_t en = 0x00;
    int rc = cmd_status(HCI_OP_LE_SET_ADV_ENABLE, &en, 1);
    g_ble.advertising = false;
    return rc;
}

int bt_ble_scan_start(void)
{
    if (!g_ble.inited)
        return -1;
    if (g_ble.scanning)
        return 0;
    uint8_t p[7];
    memset(p, 0, sizeof(p));
    p[0] = 0x01;
    put16le(&p[1], 0x0060);
    put16le(&p[3], 0x0030);
    p[5] = 0x00;
    p[6] = 0x00;
    int rc = cmd_status(HCI_OP_LE_SET_SCAN_PARAM, p, sizeof(p));
    if (rc != 0) {
        printf("[ble] LE Set Scan Param rc=%d\n", rc);
        return -1;
    }
    uint8_t en[2] = {0x01, 0x00};
    rc = cmd_status(HCI_OP_LE_SET_SCAN_EN, en, sizeof(en));
    if (rc != 0) {
        printf("[ble] LE Set Scan Enable rc=%d\n", rc);
        return -1;
    }
    printf("[ble] scan enabled (passive 60ms/30ms)\n");
    g_ble.scanning = true;
    return 0;
}

int bt_ble_scan_stop(void)
{
    if (!g_ble.inited)
        return -1;
    uint8_t en[2] = {0x00, 0x00};
    int rc = cmd_status(HCI_OP_LE_SET_SCAN_EN, en, sizeof(en));
    g_ble.scanning = false;
    return rc;
}

static void push_report(const struct bt_ble_adv_report *r)
{
    int i = (g_ble.report_head + g_ble.report_count) % BT_BLE_REPORTS_MAX;
    if (g_ble.report_count == BT_BLE_REPORTS_MAX) {
        g_ble.report_head = (g_ble.report_head + 1) % BT_BLE_REPORTS_MAX;
        i = (g_ble.report_head + g_ble.report_count - 1) % BT_BLE_REPORTS_MAX;
    } else {
        g_ble.report_count++;
    }
    g_ble.reports[i] = *r;
}

int bt_ble_poll(void)
{
    if (!g_ble.inited)
        return -1;
    static unsigned ev_count;
    uint8_t ev[256];
    for (int loop = 0; loop < 8; loop++) {
        size_t len = 0;
        if (bt_hci_recv_event(ev, sizeof(ev), &len, 2) != 0 || len < 4)
            break;
        ev_count++;
        if (ev[0] != 0x04 || ev[1] != 0x3e || ev[3] != 0x02) {
            if (ev_count <= 16)
                printf("[ble] event #%u code=0x%02x sub=0x%02x len=%u\n",
                       ev_count, ev[1], len > 3 ? ev[3] : 0, (unsigned)len);
            continue;
        }
        if (ev_count <= 16)
            printf("[ble] LE adv report event #%u len=%u\n", ev_count,
                   (unsigned)len);
        size_t p = 4;
        if (p >= len)
            continue;
        uint8_t n = ev[p++];
        for (uint8_t i = 0; i < n && p + 10 <= len; i++) {
            struct bt_ble_adv_report r;
            memset(&r, 0, sizeof(r));
            uint8_t evt = ev[p++];
            (void)evt;
            r.addr_type = ev[p++];
            memcpy(r.addr, &ev[p], 6);
            p += 6;
            r.len = ev[p++];
            if (r.len > BT_BLE_ADV_MAX)
                r.len = BT_BLE_ADV_MAX;
            if (p + r.len + 1 > len)
                break;
            memcpy(r.data, &ev[p], r.len);
            p += r.len;
            r.rssi = (int8_t)ev[p++];
            push_report(&r);
        }
    }
    return 0;
}

int bt_ble_next_report(struct bt_ble_adv_report *out)
{
    if (!out || g_ble.report_count == 0)
        return -1;
    *out = g_ble.reports[g_ble.report_head];
    g_ble.report_head = (g_ble.report_head + 1) % BT_BLE_REPORTS_MAX;
    g_ble.report_count--;
    return 0;
}

bool bt_ble_is_advertising(void)
{
    return g_ble.advertising;
}

bool bt_ble_is_scanning(void)
{
    return g_ble.scanning;
}

bool bt_ble_is_airdrop_wake(const uint8_t *adv, size_t len)
{
    return adv && len >= 6 && adv[0] == 0x17 && adv[1] == 0xff &&
           adv[2] == 0x4c && adv[3] == 0x00 && adv[4] == 0x05 && adv[5] == 0x12;
}
