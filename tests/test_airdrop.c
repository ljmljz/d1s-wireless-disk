#include <assert.h>
#include <stdio.h>

#include "airdrop.h"
#include "awdl.h"
#include "storage.h"
#include "wifi_mgmt.h"
#include "ui.h"

static void test_airdrop_lifecycle(void)
{
    struct airdrop_config cfg = {
        .device_name = "test",
        .save_dir = "/tmp",
        .max_file_mb = 1,
    };

    assert(airdrop_init(&cfg) == 0);
    assert(airdrop_state() == AIRDROP_STATE_IDLE);
    assert(airdrop_start() == 0);
    assert(airdrop_state() == AIRDROP_STATE_ADVERTISING);
    assert(airdrop_poll() == 0);
    assert(airdrop_stop() == 0);
    assert(airdrop_state() == AIRDROP_STATE_IDLE);
}

static void test_components(void)
{
    struct storage_config scfg = { .mount_point = "/mnt" };
    struct wifi_config wcfg = { .ssid = "ap", .password = "pw", .channel = 6 };

    assert(storage_init(&scfg) == 0);
    assert(wifi_mgmt_init() == 0);
    assert(wifi_mgmt_connect(&wcfg) == 0);
    assert(wifi_mgmt_is_connected());
    assert(ui_init() == 0);
    assert(ui_set_progress(120) == 0);
}

int main(void)
{
    test_airdrop_lifecycle();
    test_components();
    puts("airdrop skeleton: ok");
    return 0;
}
