#ifndef AIRDROP_H
#define AIRDROP_H

#include <stdint.h>
#include <stdbool.h>

#include "awdl.h"
#include "bt_hci.h"
#include "opendrop_client.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AIRDROP_STATE_IDLE = 0,
    AIRDROP_STATE_STARTING,
    AIRDROP_STATE_ADVERTISING,
    AIRDROP_STATE_RECEIVING,
    AIRDROP_STATE_ERROR,
} airdrop_state_t;

struct airdrop_config {
    const char *device_name;
    const char *save_dir;
    uint32_t max_file_mb;
    bool allow_everyone;
    bool enable_send;
    uint16_t port;              /* 0 = default 8771 */
};

struct airdrop_stats {
    uint32_t peers_seen;
    uint32_t transfers_ok;
    uint32_t transfers_failed;
    uint64_t bytes_received;
    uint32_t transfers_sent;
    uint64_t bytes_sent;
};

int airdrop_init(const struct airdrop_config *cfg);
int airdrop_start(void);
int airdrop_stop(void);
int airdrop_poll(void);
airdrop_state_t airdrop_state(void);
void airdrop_get_stats(struct airdrop_stats *out);
int airdrop_set_radio(const struct awdl_radio_ops *radio);
void airdrop_set_verbose(bool on);
int airdrop_set_bt(const struct bt_hci_ops *hci);
int airdrop_set_transport(const struct opendrop_transport_ops *transport);
int airdrop_send_file(const uint8_t peer[6], uint16_t port, const char *name,
                      const void *data, size_t len);
int airdrop_send_file_path(const uint8_t peer[6], uint16_t port,
                           const char *name, const char *path,
                           uint64_t size);

#ifdef __cplusplus
}
#endif

#endif
