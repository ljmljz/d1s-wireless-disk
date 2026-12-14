#include "airdrop.h"
#include "platform.h"

static int airdropd_run(const struct airdrop_config *cfg)
{
    if (airdrop_init(cfg) != 0)
        return 1;
    if (airdrop_start() != 0)
        return 1;

    for (;;) {
        airdrop_poll();
        platform_sleep_ms(100);
    }
}

int main(void)
{
    struct airdrop_config cfg = {
        .device_name = "D1s Wireless Disk",
        .save_dir = "/mnt/airdrop",
        .max_file_mb = 256,
        .allow_everyone = true,
        .enable_send = false,
    };

    return airdropd_run(&cfg);
}
