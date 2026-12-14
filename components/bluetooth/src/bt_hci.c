#include "bt_hci.h"

static const struct bt_hci_ops *g_hci;

int bt_hci_init(const struct bt_hci_ops *ops)
{
    if (!ops || !ops->send_cmd)
        return -1;
    g_hci = ops;
    return 0;
}

void bt_hci_deinit(void)
{
    g_hci = NULL;
}

bool bt_hci_ready(void)
{
    return g_hci != NULL;
}

uint16_t bt_hci_opcode(uint16_t ocf, uint8_t ogf)
{
    return (uint16_t)(((uint16_t)ogf << 10) | (ocf & 0x03ff));
}

int bt_hci_cmd(uint16_t opcode, const void *params, uint8_t plen,
               void *resp, size_t *resp_len)
{
    if (!g_hci || !g_hci->send_cmd)
        return -1;
    return g_hci->send_cmd(g_hci->priv, opcode, params, plen, resp, resp_len, 1000);
}

int bt_hci_acl(uint16_t handle, const void *data, uint16_t len)
{
    if (!g_hci || !g_hci->send_acl)
        return -1;
    return g_hci->send_acl(g_hci->priv, handle, data, len);
}

int bt_hci_recv_event(void *buf, size_t cap, size_t *len, uint32_t timeout_ms)
{
    if (!g_hci || !g_hci->recv_event)
        return -1;
    return g_hci->recv_event(g_hci->priv, buf, cap, len, timeout_ms);
}

uint32_t bt_hci_now_ms(void)
{
    if (!g_hci)
        return 0;
    return g_hci->now_ms ? g_hci->now_ms(g_hci->priv) : 0;
}
