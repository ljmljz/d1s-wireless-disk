#ifndef MELIS_COMPAT_NETINET_IN_H
#define MELIS_COMPAT_NETINET_IN_H
#include "lwip/inet.h"
#include "lwip/sockets.h"
#ifndef IPV6_MULTICAST_IF
#define IPV6_MULTICAST_IF 17
#endif
#ifndef IPV6_MULTICAST_LOOP
#define IPV6_MULTICAST_LOOP 19
#endif
#ifndef IPV6_JOIN_GROUP
#define IPV6_JOIN_GROUP 20
#endif
#endif
