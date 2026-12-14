#include "sim_hci.h"

#include <string.h>

static int sim_send_cmd(void *priv, uint16_t opcode, const void *params,
                        uint8_t plen, void *resp, size_t *resp_len,
                        uint32_t timeout_ms)
{
    (void)timeout_ms;
    (void)plen;
    struct sim_hci *h = priv;
    if (!h)
        return -1;
    if (h->cmd_count < (int)(sizeof(h->cmds) / sizeof(h->cmds[0])))
        h->cmds[h->cmd_count++] = opcode;
    const uint8_t *p = params;
    if (opcode == 0x1009) {
        if (resp && resp_len && *resp_len >= 7) {
            uint8_t *r = resp;
            r[0] = 0;
            memcpy(&r[1], h->bd_addr, 6);
            *resp_len = 7;
        }
    } else if (opcode == 0x2008) {
        h->adv_len = p ? p[0] : 0;
        if (h->adv_len > 31)
            h->adv_len = 31;
        if (p)
            memcpy(h->adv_data, &p[1], (size_t)h->adv_len);
        if (resp && resp_len && *resp_len >= 1) {
            ((uint8_t *)resp)[0] = 0;
            *resp_len = 1;
        }
    } else if (opcode == 0x200a) {
        h->adv_enable = p ? p[0] : 0;
        if (resp && resp_len && *resp_len >= 1) {
            ((uint8_t *)resp)[0] = 0;
            *resp_len = 1;
        }
    } else if (opcode == 0x200c) {
        h->scan_enable = p ? p[0] : 0;
        if (resp && resp_len && *resp_len >= 1) {
            ((uint8_t *)resp)[0] = 0;
            *resp_len = 1;
        }
    } else if (resp && resp_len && *resp_len >= 1) {
        ((uint8_t *)resp)[0] = 0;
        *resp_len = 1;
    }
    return 0;
}

static int sim_recv_event(void *priv, void *buf, size_t cap, size_t *len,
                          uint32_t timeout_ms)
{
    (void)timeout_ms;
    struct sim_hci *h = priv;
    if (!h || !buf || !len || h->event_len == 0 || h->event_len > cap)
        return -1;
    memcpy(buf, h->event, h->event_len);
    *len = h->event_len;
    h->event_len = 0;
    return 0;
}

static uint32_t sim_now_ms(void *priv)
{
    struct sim_hci *h = priv;
    return h ? h->now_ms : 0;
}

void sim_hci_init(struct sim_hci *h, uint32_t now_ms)
{
    memset(h, 0, sizeof(*h));
    h->now_ms = now_ms;
    h->bd_addr[0] = 0x11;
    h->bd_addr[1] = 0x22;
    h->bd_addr[2] = 0x33;
    h->bd_addr[3] = 0x44;
    h->bd_addr[4] = 0x55;
    h->bd_addr[5] = 0x66;
    h->ops.send_cmd = sim_send_cmd;
    h->ops.recv_event = sim_recv_event;
    h->ops.now_ms = sim_now_ms;
    h->ops.priv = h;
}

void sim_hci_advance(struct sim_hci *h, uint32_t ms)
{
    if (h)
        h->now_ms += ms;
}

int sim_hci_inject_adv(struct sim_hci *h, const uint8_t addr[6],
                       const uint8_t *data, uint8_t len, int8_t rssi)
{
    if (!h || !addr || !data || len > 31)
        return -1;
    size_t p = 0;
    h->event[p++] = 0x04;
    h->event[p++] = 0x3e;
    h->event[p++] = (uint8_t)(12 + len);
    h->event[p++] = 0x02;
    h->event[p++] = 0x01;
    h->event[p++] = 0x00;
    h->event[p++] = 0x00;
    memcpy(&h->event[p], addr, 6);
    p += 6;
    h->event[p++] = len;
    memcpy(&h->event[p], data, len);
    p += len;
    h->event[p++] = (uint8_t)rssi;
    h->event_len = p;
    return 0;
}
