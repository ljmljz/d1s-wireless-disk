#include "wifi_mgmt.h"

static struct {
    wifi_mode_t mode;
    bool connected;
} g_wifi;

int wifi_mgmt_init(void)
{
    g_wifi.mode = WIFI_MODE_OFF;
    g_wifi.connected = false;
    return 0;
}

int wifi_mgmt_set_mode(wifi_mode_t mode)
{
    g_wifi.mode = mode;
    if (mode != WIFI_MODE_STA)
        g_wifi.connected = false;
    return 0;
}

wifi_mode_t wifi_mgmt_get_mode(void)
{
    return g_wifi.mode;
}

int wifi_mgmt_connect(const struct wifi_config *cfg)
{
    if (!cfg || !cfg->ssid)
        return -1;
    g_wifi.connected = true;
    return 0;
}

int wifi_mgmt_disconnect(void)
{
    g_wifi.connected = false;
    return 0;
}

bool wifi_mgmt_is_connected(void)
{
    return g_wifi.connected;
}
