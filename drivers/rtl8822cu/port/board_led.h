#ifndef BOARD_LED_H
#define BOARD_LED_H

#ifdef __cplusplus
extern "C" {
#endif

void board_led_init(void);
void board_led_set(int on);
void board_led_blink(int times, int on_ms, int off_ms);

#ifdef __cplusplus
}
#endif

#endif
