#ifndef SIM_HCI_H
#define SIM_HCI_H

#include <stdint.h>
#include <stdbool.h>

#include "bt_hci.h"

struct sim_hci {
    struct bt_hci_ops ops;
    uint32_t now_ms;
    uint16_t cmds[64];
    int cmd_count;
    uint8_t adv_data[32];
    int adv_len;
    int adv_enable;
    int scan_enable;
    uint8_t bd_addr[6];
    uint8_t event[256];
    size_t event_len;
};

void sim_hci_init(struct sim_hci *h, uint32_t now_ms);
void sim_hci_advance(struct sim_hci *h, uint32_t ms);
int sim_hci_inject_adv(struct sim_hci *h, const uint8_t addr[6],
                       const uint8_t *data, uint8_t len, int8_t rssi);

#endif
