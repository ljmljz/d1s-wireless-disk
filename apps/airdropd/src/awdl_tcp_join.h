#ifndef AWDL_TCP_JOIN_H
#define AWDL_TCP_JOIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reassemble back-to-back in-order IPv6/TCP data segments from one flow into
 * a single larger TCP segment before handing them to the host stack. This is
 * the receive-side equivalent of GRO and is what keeps the receiver from
 * emitting one TCP ACK per two 1460-byte segments: the stack sees one
 * segment per join and acknowledges much more data at once. */

#define AWDL_TCP_JOIN_MAX_PACKET 32768u
#define AWDL_TCP_JOIN_MAX_SEGMENTS 16u

struct pbuf;

enum awdl_tcp_join_result {
    AWDL_TCP_JOIN_DIRECT = 0, /* not mergeable: flush pending, emit as-is */
    AWDL_TCP_JOIN_QUEUED = 1, /* accepted into the pending packet */
    AWDL_TCP_JOIN_RETRY = 2,  /* mergeable, but a pending packet must flush first */
};

struct awdl_tcp_join_stats {
    uint64_t offered;
    uint64_t segments;
    uint64_t packets;
    uint64_t joined_segments;
    uint64_t direct;
    uint64_t flush_closed;
    uint64_t flush_full;
    uint64_t flush_forced;
};

struct awdl_tcp_join {
    struct pbuf *pbuf; /* lwIP PBUF_POOL chain filled in place */
    struct pbuf *tail; /* cached tail pbuf for sequential appends */
    uint16_t len;
    uint16_t tail_off; /* next write offset inside tail */
    uint8_t hlen;      /* cached TCP header length of first segment */
    uint8_t segments;
    bool closed;
    uint64_t first_us;
    uint64_t last_us;
    uint8_t eth14[14]; /* cached first-segment headers: avoids pbuf reads */
    uint8_t ip6[40];
    uint8_t tcp[60];
    struct awdl_tcp_join_stats stats;
};

void awdl_tcp_join_init(struct awdl_tcp_join *j);
void awdl_tcp_join_reset(struct awdl_tcp_join *j);

/* Offer one complete Ethernet frame (including the 14-byte Ethernet header).
 * Frames that are not plain IPv6/ACK-only TCP data are reported DIRECT and
 * never copied. Returns AWDL_TCP_JOIN_RETRY when the caller must flush the
 * pending packet and offer the frame again. */
enum awdl_tcp_join_result awdl_tcp_join_offer(struct awdl_tcp_join *j,
                                              const uint8_t *eth, size_t len,
                                              uint64_t now_us);

/* Variant that avoids materializing a contiguous Ethernet frame first:
 * eth14 is the 14-byte Ethernet header and body starts at the IPv6 header. */
enum awdl_tcp_join_result awdl_tcp_join_offer_parts(
    struct awdl_tcp_join *j, const uint8_t eth14[14],
    const uint8_t *body, size_t body_len, uint64_t now_us);

/* Whether the pending packet should be flushed now (PSH, segment/length cap,
 * or quiet timeout). `hold_us == 0` means flush immediately. */
bool awdl_tcp_join_ready(const struct awdl_tcp_join *j, uint64_t now_us,
                         uint64_t quiet_us, uint64_t max_hold_us);

/* Finalize the joined packet in place and hand over the pbuf chain to the
 * caller (which must pass it to netif.input or pbuf_free it).  *len_out gets
 * the Ethernet frame length; returns NULL when nothing is pending.  The TCP
 * checksum is not rescanned: lwIP runs with CHECKSUM_CHECK_TCP=0 on this
 * receive path (Wi-Fi FCS/BA + TLS GCM authenticate the payload). */
struct pbuf *awdl_tcp_join_finish(struct awdl_tcp_join *j, uint64_t now_us,
                                  uint64_t quiet_us, uint64_t max_hold_us,
                                  int *len_out);

#endif /* AWDL_TCP_JOIN_H */
