#include "platform.h"

extern int msleep(unsigned int ms);
extern unsigned long long esKRNL_Time(void);

void platform_sleep_ms(unsigned int ms)
{
    msleep(ms);
}

unsigned long long platform_uptime_ms(void)
{
    return esKRNL_Time();
}
