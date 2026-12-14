#ifndef UI_H
#define UI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_STATE_IDLE = 0,
    UI_STATE_ADVERTISING,
    UI_STATE_TRANSFER,
    UI_STATE_ERROR,
} ui_state_t;

int ui_init(void);
int ui_set_state(ui_state_t state);
int ui_set_progress(uint8_t percent);
int ui_tick(void);

#ifdef __cplusplus
}
#endif

#endif
