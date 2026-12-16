#include <stdio.h>
#include <string.h>
#include <rtthread.h>
#include "rtl8822cu_usb_melis.h"
#include "rtl8822cu_devourer.h"
#include "board_led.h"

static void led_heartbeat(void *arg)
{
    (void)arg;
    for (;;) {
        board_led_set(1);
        rt_thread_mdelay(100);
        board_led_set(0);
        rt_thread_mdelay(900);
    }
}

int app_entry(void *param)
{
    (void)param;
    printf("enter %s\n", __func__);
    board_led_init();
    board_led_blink(2, 100, 100);
    rt_thread_t led = rt_thread_create("led", led_heartbeat, NULL, 2048, 20, 10);
    if (led)
        rt_thread_startup(led);
    rtl8822cu_usb_melis_init();
    printf("[app] sfw=1 wifi_present=%d bt_present=%d\n",
           rtl8822cu_usb_melis_wifi_present(),
           rtl8822cu_usb_melis_bt_present());
    if (rtl8822cu_usb_melis_wifi_present()) {
        struct rtl8822cu_dev_config rcfg;
        memset(&rcfg, 0, sizeof(rcfg));
        rcfg.channel = 6;
        rcfg.width_mhz = 20;
        rcfg.tx_mode = "6M";
        rcfg.enable_rx = false;
        rcfg.log_level = 2;
        char err[256] = {0};
        printf("[wifi] opening RTL8822CU...\n");
        struct rtl8822cu_dev *radio = rtl8822cu_dev_open(&rcfg, err, sizeof(err));
        printf("[wifi] open=%p err='%s'\n", radio, err);
        if (radio) {
            struct rtl8822cu_dev_info info;
            memset(&info, 0, sizeof(info));
            if (rtl8822cu_dev_get_info(radio, &info) == 0) {
                printf("[wifi] chip=%s names=%s ch=%u bw=%u rx=%d\n",
                       info.chip_name, info.marketing_names,
                       info.channel, info.width_mhz, info.rx_running);
            }
            uint64_t tsf = 0;
            if (rtl8822cu_dev_get_tsf(radio, &tsf) == 0)
                printf("[wifi] tsf=%llu\n", (unsigned long long)tsf);
        }
    }
    for (;;)
        rt_thread_mdelay(1000);
    return 0;
}
