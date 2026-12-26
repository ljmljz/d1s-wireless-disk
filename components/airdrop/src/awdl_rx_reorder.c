#include "awdl_rx_reorder.h"

#include <string.h>

struct reorder_slot {
    bool present;
    uint16_t seq;
    uint32_t len;
    struct awdl_rx_meta meta;
    uint8_t data[AWDL_RX_REORDER_MAX_FRAME];
};

struct reorder_session {
    bool active;
    uint8_t peer[6];
    uint8_t tid;
    uint16_t head;
    uint16_t window;
    uint32_t buffered;
    uint64_t oldest_us;
    uint64_t last_used_us;
    struct reorder_slot slots[AWDL_RX_REORDER_WINDOW];
    uint16_t recent_seq[AWDL_RX_REORDER_WINDOW];
    uint8_t recent_valid[AWDL_RX_REORDER_WINDOW];
    uint8_t recent_pos;
};

static struct {
    struct reorder_session sessions[AWDL_RX_REORDER_TIDS];
    struct reorder_session *last;
    struct awdl_rx_reorder_stats stats;
    uint64_t timeout_us;
} g_rx = { .timeout_us = AWDL_RX_REORDER_TIMEOUT_US };

void awdl_rx_reorder_set_timeout_us(uint64_t timeout_us)
{
    if (timeout_us >= 1000)
        g_rx.timeout_us = timeout_us;
}

static uint16_t seq16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint16_t seq_diff(uint16_t a, uint16_t b)
{
    return (uint16_t)((a - b) & 0x0fffu);
}

static struct reorder_session *session_find(const uint8_t peer[6], uint8_t tid)
{
    struct reorder_session *last = g_rx.last;
    if (last && last->active && last->tid == tid &&
        memcmp(last->peer, peer, 6) == 0)
        return last;
    for (unsigned i = 0; i < AWDL_RX_REORDER_TIDS; i++) {
        struct reorder_session *s = &g_rx.sessions[i];
        if (s->active && s->tid == tid && memcmp(s->peer, peer, 6) == 0) {
            g_rx.last = s;
            return s;
        }
    }
    return NULL;
}

static struct reorder_session *session_alloc(const uint8_t peer[6], uint8_t tid)
{
    for (unsigned i = 0; i < AWDL_RX_REORDER_TIDS; i++) {
        struct reorder_session *s = &g_rx.sessions[i];
        if (!s->active) {
            memset(s, 0, sizeof(*s));
            s->active = true;
            memcpy(s->peer, peer, 6);
            s->tid = tid;
            return s;
        }
    }
    return NULL;
}

static void remember_delivered(struct reorder_session *s, uint16_t seq)
{
    s->recent_seq[s->recent_pos & (AWDL_RX_REORDER_WINDOW - 1)] = seq;
    s->recent_valid[s->recent_pos & (AWDL_RX_REORDER_WINDOW - 1)] = 1;
    s->recent_pos++;
}

static bool was_delivered(const struct reorder_session *s, uint16_t seq)
{
    for (unsigned i = 0; i < AWDL_RX_REORDER_WINDOW; i++) {
        if (s->recent_valid[i] && s->recent_seq[i] == seq)
            return true;
    }
    return false;
}

static void emit_frame(const uint8_t *frame, uint32_t len,
                       const struct awdl_rx_meta *meta,
                       awdl_rx_reorder_emit_fn emit, void *ctx)
{
    if (!emit)
        return;
    g_rx.stats.delivered++;
    emit(frame, len, meta, ctx);
}

static void emit_seq(struct reorder_session *s, const uint8_t *frame,
                     uint32_t len, const struct awdl_rx_meta *meta,
                     awdl_rx_reorder_emit_fn emit, void *ctx)
{
    if (len >= 24)
        remember_delivered(s, (uint16_t)((seq16(frame + 22) >> 4) & 0x0fff));
    emit_frame(frame, len, meta, emit, ctx);
}

static void drain_in_order(struct reorder_session *s, uint64_t now_us,
                           awdl_rx_reorder_emit_fn emit, void *ctx)
{
    while (s->buffered > 0) {
        struct reorder_slot *slot =
            &s->slots[s->head & (AWDL_RX_REORDER_WINDOW - 1)];
        if (!slot->present || slot->seq != s->head)
            break;
        emit_seq(s, slot->data, slot->len, &slot->meta, emit, ctx);
        slot->present = false;
        s->buffered--;
        s->head = (uint16_t)((s->head + 1u) & 0x0fffu);
    }
    s->oldest_us = s->buffered ? now_us : 0;
}

static void advance_to(struct reorder_session *s, uint16_t new_head,
                       awdl_rx_reorder_emit_fn emit, void *ctx)
{
    while (s->head != new_head) {
        struct reorder_slot *slot =
            &s->slots[s->head & (AWDL_RX_REORDER_WINDOW - 1)];
        if (slot->present && slot->seq == s->head) {
            emit_seq(s, slot->data, slot->len, &slot->meta, emit, ctx);
            slot->present = false;
            if (s->buffered > 0)
                s->buffered--;
        }
        s->head = (uint16_t)((s->head + 1u) & 0x0fffu);
    }
}

static void flush_all(struct reorder_session *s,
                      awdl_rx_reorder_emit_fn emit, void *ctx)
{
    for (uint16_t d = 0; d < s->window && s->buffered > 0; d++) {
        uint16_t cand = (uint16_t)((s->head + d) & 0x0fffu);
        struct reorder_slot *slot =
            &s->slots[cand & (AWDL_RX_REORDER_WINDOW - 1)];
        if (slot->present && slot->seq == cand) {
            emit_seq(s, slot->data, slot->len, &slot->meta, emit, ctx);
            slot->present = false;
            if (s->buffered > 0)
                s->buffered--;
        }
    }
    for (unsigned i = 0; i < AWDL_RX_REORDER_WINDOW; i++)
        s->slots[i].present = false;
    s->buffered = 0;
    s->oldest_us = 0;
}

void awdl_rx_reorder_reset(void)
{
    uint64_t keep = g_rx.timeout_us ? g_rx.timeout_us
                                    : AWDL_RX_REORDER_TIMEOUT_US;
    memset(&g_rx, 0, sizeof(g_rx));
    g_rx.timeout_us = keep;
}

int awdl_rx_reorder_addba(const uint8_t peer[6], uint8_t tid, uint16_t ssn,
                          uint16_t window, uint64_t now_us)
{
    if (!peer || tid >= AWDL_RX_REORDER_TIDS)
        return -1;
    struct reorder_session *s = session_find(peer, tid);
    if (!s)
        s = session_alloc(peer, tid);
    if (!s) {
        for (unsigned i = 0; i < AWDL_RX_REORDER_TIDS; i++) {
            if (!g_rx.sessions[i].active) {
                s = &g_rx.sessions[i];
                break;
            }
        }
        if (!s) {
            s = &g_rx.sessions[0];
            for (unsigned i = 1; i < AWDL_RX_REORDER_TIDS; i++) {
                if (g_rx.sessions[i].last_used_us < s->last_used_us)
                    s = &g_rx.sessions[i];
            }
        }
    } else {
        flush_all(s, NULL, NULL);
    }
    memset(s, 0, sizeof(*s));
    s->active = true;
    memcpy(s->peer, peer, 6);
    s->tid = tid;
    s->head = (uint16_t)(ssn & 0x0fffu);
    s->window = (window == 0 || window > AWDL_RX_REORDER_WINDOW)
                    ? AWDL_RX_REORDER_WINDOW : window;
    s->last_used_us = now_us;
    return 0;
}

void awdl_rx_reorder_delba(const uint8_t peer[6], uint8_t tid, uint64_t now_us,
                           awdl_rx_reorder_emit_fn emit, void *ctx)
{
    (void)now_us;
    struct reorder_session *s = session_find(peer, tid);
    if (!s)
        return;
    flush_all(s, emit, ctx);
    memset(s, 0, sizeof(*s));
}

void awdl_rx_reorder_bar(const uint8_t *frame, uint32_t len, uint64_t now_us,
                         awdl_rx_reorder_emit_fn emit, void *ctx)
{
    if (!frame || len < 20 || frame[0] != 0x84)
        return;
    uint16_t ctrl = seq16(frame + 16);
    uint8_t tid = (uint8_t)((ctrl >> 12) & 0x0fu);
    uint16_t ssn = (uint16_t)(seq16(frame + 18) >> 4);
    struct reorder_session *s = session_find(frame + 10, tid);
    if (!s)
        return;
    s->last_used_us = now_us;
    uint16_t diff = seq_diff(ssn, s->head);
    if (diff > 0 && diff < 2048u) {
        advance_to(s, ssn, emit, ctx);
        drain_in_order(s, now_us, emit, ctx);
    }
}

static struct reorder_session *session_open_implicit(const uint8_t peer[6],
                                                     uint8_t tid, uint16_t seq,
                                                     uint64_t now_us)
{
    struct reorder_session *s = session_find(peer, tid);
    if (s)
        return s;
    s = session_alloc(peer, tid);
    if (!s) {
        s = &g_rx.sessions[0];
        for (unsigned i = 1; i < AWDL_RX_REORDER_TIDS; i++) {
            if (g_rx.sessions[i].last_used_us < s->last_used_us)
                s = &g_rx.sessions[i];
        }
    }
    memset(s, 0, sizeof(*s));
    s->active = true;
    memcpy(s->peer, peer, 6);
    s->tid = tid;
    s->head = (uint16_t)(seq & 0x0fffu);
    s->window = AWDL_RX_REORDER_WINDOW;
    s->last_used_us = now_us;
    return s;
}

int awdl_rx_reorder_process(const uint8_t *frame, uint32_t len,
                            const struct awdl_rx_meta *meta, uint64_t now_us,
                            awdl_rx_reorder_emit_fn emit, void *ctx)
{
    if (!frame || len < 24 || (frame[0] & 0x0cu) != 0x08u ||
        (frame[0] & 0xfcu) == 0xc8u)
        return 0;
    /* AWDL data is IBSS unicast (ToDS/FromDS clear, individual RA). Skip
     * neighbor AP/group data seen in monitor mode so implicit sessions are
     * never created for unrelated multicast sources. */
    if ((frame[1] & 0x03u) != 0 || (frame[4] & 1u) != 0)
        return 0;
    bool qos = (frame[0] & 0x80u) != 0;
    uint8_t tid = qos ? (uint8_t)(frame[24] & 0x0fu) : 0;
    uint16_t seq = (uint16_t)((seq16(frame + 22) >> 4) & 0x0fffu);
    struct reorder_session *s = session_find(frame + 10, tid);
    if (!s)
        s = session_open_implicit(frame + 10, tid, seq, now_us);
    if (!s)
        return 0;
    g_rx.stats.received++;
    g_rx.stats.tid_recv[tid & 7u]++;
    s->last_used_us = now_us;
    uint16_t diff = seq_diff(seq, s->head);
    if (diff >= 2048u && seq_diff(s->head, seq) > s->window) {
        s->last_used_us = now_us;
        flush_all(s, emit, ctx);
        s->head = seq;
        diff = 0;
        g_rx.stats.resyncs++;
    }
    if (diff == 0) {
        emit_seq(s, frame, len, meta, emit, ctx);
        s->head = (uint16_t)((s->head + 1u) & 0x0fffu);
        drain_in_order(s, now_us, emit, ctx);
        return 1;
    }
    if (diff >= 2048u) {
        /* A sequence behind the current head is either a retransmission that
         * filled a gap only after the timeout advanced past it (late), or a
         * real duplicate.  Forward recent late frames instead of dropping
         * them: TCP will consume the missing bytes immediately rather than
         * waiting for an end-to-end retransmission. */
        if (seq_diff(s->head, seq) <= s->window &&
            !was_delivered(s, seq)) {
            g_rx.stats.late++;
            emit_seq(s, frame, len, meta, emit, ctx);
        } else {
            g_rx.stats.duplicates++;
        }
        return 1;
    }
    if (diff >= s->window) {
        uint16_t new_head =
            (uint16_t)((seq - s->window + 1u) & 0x0fffu);
        advance_to(s, new_head, emit, ctx);
        drain_in_order(s, now_us, emit, ctx);
        diff = seq_diff(seq, s->head);
        if (diff == 0) {
            emit_seq(s, frame, len, meta, emit, ctx);
            s->head = (uint16_t)((s->head + 1u) & 0x0fffu);
            drain_in_order(s, now_us, emit, ctx);
            return 1;
        }
    }
    struct reorder_slot *slot =
        &s->slots[seq & (AWDL_RX_REORDER_WINDOW - 1)];
    if (slot->present && slot->seq == seq) {
        g_rx.stats.duplicates++;
        return 1;
    }
    if (slot->present) {
        emit_seq(s, slot->data, slot->len, &slot->meta, emit, ctx);
        if (s->buffered > 0)
            s->buffered--;
    }
    if (len > AWDL_RX_REORDER_MAX_FRAME) {
        emit_seq(s, frame, len, meta, emit, ctx);
        return 1;
    }
    slot->present = true;
    slot->seq = seq;
    slot->len = len;
    if (meta)
        slot->meta = *meta;
    else
        memset(&slot->meta, 0, sizeof(slot->meta));
    memcpy(slot->data, frame, len);
    if (s->buffered == 0)
        s->oldest_us = now_us;
    s->buffered++;
    g_rx.stats.buffered++;
    if (s->buffered > g_rx.stats.max_depth)
        g_rx.stats.max_depth = s->buffered;
    return 1;
}

void awdl_rx_reorder_flush(uint64_t now_us, awdl_rx_reorder_emit_fn emit,
                           void *ctx)
{
    for (unsigned i = 0; i < AWDL_RX_REORDER_TIDS; i++) {
        struct reorder_session *s = &g_rx.sessions[i];
        if (!s->active || s->buffered == 0)
            continue;
        if (now_us < s->oldest_us ||
            now_us - s->oldest_us < g_rx.timeout_us)
            continue;
        uint16_t best = s->window;
        for (uint16_t d = 1; d < s->window; d++) {
            uint16_t cand = (uint16_t)((s->head + d) & 0x0fffu);
            struct reorder_slot *slot =
                &s->slots[cand & (AWDL_RX_REORDER_WINDOW - 1)];
            if (slot->present && slot->seq == cand) {
                best = d;
                break;
            }
        }
        if (best < s->window) {
            g_rx.stats.missing += (uint64_t)best;
            g_rx.stats.tid_timeouts[s->tid & 7u]++;
            if (best > g_rx.stats.max_gap)
                g_rx.stats.max_gap = best;
            unsigned gb = best <= 4 ? best - 1 : best <= 8 ? 4 :
                          best <= 16 ? 5 : 6;
            g_rx.stats.gap_hist[gb]++;
            s->head = (uint16_t)((s->head + best) & 0x0fffu);
            g_rx.stats.timeouts++;
            drain_in_order(s, now_us, emit, ctx);
        } else {
            /* No buffered slot ahead of the gap: drop stale entries rather
             * than leaving slot->present set for a later window reuse. */
            for (unsigned k = 0; k < AWDL_RX_REORDER_WINDOW; k++)
                s->slots[k].present = false;
            s->buffered = 0;
            s->oldest_us = 0;
        }
    }
}

void awdl_rx_reorder_get_stats(struct awdl_rx_reorder_stats *out)
{
    if (!out)
        return;
    *out = g_rx.stats;
    out->session_count = 0;
    for (unsigned i = 0; i < AWDL_RX_REORDER_TIDS; i++) {
        const struct reorder_session *s = &g_rx.sessions[i];
        if (!s->active)
            continue;
        unsigned n = out->session_count++;
        memcpy(out->session_peer[n], s->peer, 6);
        out->session_tid[n] = s->tid;
    }
}
