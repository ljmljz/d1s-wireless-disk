#ifndef WIFI_MGMT_H
#define WIFI_MGMT_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_MODE_OFF = 0,
    WIFI_MODE_STA,
    WIFI_MODE_AP,
    WIFI_MODE_MONITOR,
} wifi_mode_t;

struct wifi_config {
    const char *ssid;
    const char *password;
    uint8_t channel;
};

int wifi_mgmt_init(void);
int wifi_mgmt_set_mode(wifi_mode_t mode);
wifi_mode_t wifi_mgmt_get_mode(void);
int wifi_mgmt_connect(const struct wifi_config *cfg);
int wifi_mgmt_disconnect(void);
bool wifi_mgmt_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif
