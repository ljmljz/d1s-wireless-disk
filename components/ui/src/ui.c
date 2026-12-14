#include "ui.h"

static struct {
    ui_state_t state;
    uint8_t progress;
} g_ui;

int ui_init(void)
{
    g_ui.state = UI_STATE_IDLE;
    g_ui.progress = 0;
    return 0;
}

int ui_set_state(ui_state_t state)
{
    g_ui.state = state;
    return 0;
}

int ui_set_progress(uint8_t percent)
{
    g_ui.progress = percent > 100 ? 100 : percent;
    return 0;
}

int ui_tick(void)
{
    return 0;
}
