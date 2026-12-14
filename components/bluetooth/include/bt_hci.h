#ifndef BT_HCI_H
#define BT_HCI_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct bt_hci_ops {
    int (*send_cmd)(void *priv, uint16_t opcode, const void *params,
                    uint8_t plen, void *resp, size_t *resp_len,
                    uint32_t timeout_ms);
    int (*send_acl)(void *priv, uint16_t handle, const void *data, uint16_t len);
    int (*recv_event)(void *priv, void *buf, size_t cap, size_t *len,
                      uint32_t timeout_ms);
    uint32_t (*now_ms)(void *priv);
    void *priv;
};

int bt_hci_init(const struct bt_hci_ops *ops);
void bt_hci_deinit(void);
bool bt_hci_ready(void);
uint16_t bt_hci_opcode(uint16_t ocf, uint8_t ogf);
int bt_hci_cmd(uint16_t opcode, const void *params, uint8_t plen,
               void *resp, size_t *resp_len);
int bt_hci_acl(uint16_t handle, const void *data, uint16_t len);
int bt_hci_recv_event(void *buf, size_t cap, size_t *len, uint32_t timeout_ms);
uint32_t bt_hci_now_ms(void);

#ifdef __cplusplus
}
#endif

#endif
