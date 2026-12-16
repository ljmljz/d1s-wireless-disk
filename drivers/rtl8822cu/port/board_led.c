#include "board_led.h"
#include <hal/hal_gpio.h>
#include <rtthread.h>

/* LCPI-PC-F133 D2 LED: VCC3V3 -> D2 -> R4 1k -> PD22, active-low. */
#define BOARD_LED_PIN GPIO_PD22

static int g_led_ready;

void board_led_init(void)
{
    if (g_led_ready)
        return;
    hal_gpio_set_direction(BOARD_LED_PIN, GPIO_DIRECTION_OUTPUT);
    hal_gpio_set_data(BOARD_LED_PIN, GPIO_DATA_HIGH);
    g_led_ready = 1;
}

void board_led_set(int on)
{
    if (!g_led_ready)
        board_led_init();
    hal_gpio_set_data(BOARD_LED_PIN, on ? GPIO_DATA_LOW : GPIO_DATA_HIGH);
}

void board_led_blink(int times, int on_ms, int off_ms)
{
    int i;
    if (!g_led_ready)
        board_led_init();
    for (i = 0; i < times; i++) {
        board_led_set(1);
        rt_thread_mdelay(on_ms);
        board_led_set(0);
        if (off_ms > 0)
            rt_thread_mdelay(off_ms);
    }
}
