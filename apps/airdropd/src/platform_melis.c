#include "platform.h"

const struct opendrop_transport_ops *platform_airdrop_transport(void)
{
    /* Board glue supplies TCP + TLS (mbedTLS in the Melis SDK) here. */
    return NULL;
}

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
