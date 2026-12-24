#include "awdl_ba.h"

#include <string.h>

static uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (uint8_t)((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void set_seqctl(uint8_t *f, uint16_t seq)
{
    uint16_t sc = (uint16_t)(seq << 4);
    put16(&f[22], sc);
}

void awdl_ba_init(struct awdl_ba_session *ba, uint16_t start_seq)
{
    if (!ba)
        return;
    memset(ba, 0, sizeof(*ba));
    ba->start_seq = start_seq;
    ba->next_seq = start_seq;
    ba->active = true;
}

void awdl_ba_reset(struct awdl_ba_session *ba)
{
    if (!ba)
        return;
    memset(ba, 0, sizeof(*ba));
}

int awdl_ba_mark(struct awdl_ba_session *ba, uint16_t seq)
{
    if (!ba || !ba->active)
        return -1;
    int16_t diff = (int16_t)(seq - ba->next_seq);
    if (diff < 0 || diff >= AWDL_BA_WINDOW)
        return -1;
    ba->received |= (uint64_t)1 << diff;
    return 0;
}

int awdl_ba_ready(const struct awdl_ba_session *ba, uint16_t *out, int max)
{
    if (!ba || !ba->active || !out || max <= 0)
        return 0;
    int n = 0;
    while (n < max && n < AWDL_BA_WINDOW) {
        if (!(ba->received & ((uint64_t)1 << n)))
            break;
        out[n] = (uint16_t)(ba->next_seq + n);
        n++;
    }
    return n;
}

int awdl_ba_advance(struct awdl_ba_session *ba, uint16_t *out, int max)
{
    int n = awdl_ba_ready(ba, out, max);
    if (n <= 0)
        return n;
    if (n >= AWDL_BA_WINDOW) {
        ba->received = 0;
    } else {
        ba->received >>= n;
    }
    ba->next_seq = (uint16_t)(ba->next_seq + n);
    ba->start_seq = ba->next_seq;
    return n;
}

size_t awdl_ampdu_pack(const struct awdl_mpdu *mpdu, int count,
                       uint8_t *out, size_t cap)
{
    if (!mpdu || count <= 0 || !out)
        return 0;
    size_t p = 0;
    for (int i = 0; i < count; i++) {
        if (!mpdu[i].data || !mpdu[i].len || mpdu[i].len > 0x0fff)
            return 0;
        size_t need = 4 + mpdu[i].len;
        size_t padded = (need + 3) & ~(size_t)3;
        if (p + padded > cap)
            return 0;
        out[p] = 0x4e;
        out[p + 1] = (uint8_t)(mpdu[i].len & 0xff);
        out[p + 2] = (uint8_t)(mpdu[i].len >> 8);
        out[p + 3] = crc8(&out[p], 3);
        memcpy(&out[p + 4], mpdu[i].data, mpdu[i].len);
        memset(&out[p + need], 0, padded - need);
        p += padded;
    }
    return p;
}

int awdl_ampdu_unpack(const uint8_t *in, size_t len,
                      struct awdl_mpdu *out, int max)
{
    if (!in || !out || max <= 0)
        return -1;
    size_t p = 0;
    int n = 0;
    while (p + 4 <= len && n < max) {
        if (in[p] != 0x4e)
            break;
        uint16_t mlen = (uint16_t)(in[p + 1] | (in[p + 2] << 8));
        if (crc8(&in[p], 3) != in[p + 3])
            return -1;
        size_t need = 4 + mlen;
        size_t padded = (need + 3) & ~(size_t)3;
        if (p + padded > len)
            return -1;
        out[n].data = &in[p + 4];
        out[n].len = mlen;
        n++;
        p += padded;
    }
    return n;
}

size_t awdl_ba_build_addba_request(uint8_t *out, size_t cap,
                                   const uint8_t peer[6], const uint8_t own[6],
                                   const uint8_t bssid[6], uint8_t token,
                                   uint8_t tid, uint16_t window,
                                   uint16_t start_seq, uint16_t seq,
                                   bool amsdu)
{
    if (!out || cap < AWDL_BA_FRAME_LEN || !peer || !own || !bssid)
        return 0;
    if (window == 0 || window > AWDL_BA_WINDOW)
        window = AWDL_BA_WINDOW;
    memset(out, 0, AWDL_BA_FRAME_LEN);
    out[0] = 0xd0;
    memcpy(&out[4], peer, 6);
    memcpy(&out[10], own, 6);
    memcpy(&out[16], bssid, 6);
    set_seqctl(out, seq);
    out[24] = 3;
    out[25] = 0;
    out[26] = token;
    uint16_t params = (uint16_t)((amsdu ? 1u : 0u) | 2u |
                                 ((tid & 7u) << 2) |
                                 ((uint16_t)window << 6));
    put16(&out[27], params);
    put16(&out[31], (uint16_t)(start_seq << 4));
    return AWDL_BA_FRAME_LEN;
}

size_t awdl_ba_build_addba_response(uint8_t *out, size_t cap,
                                    const struct awdl_ba_request *req,
                                    const uint8_t own[6], uint16_t seq,
                                    bool allow_amsdu, uint16_t status)
{
    if (!out || cap < AWDL_BA_FRAME_LEN || !req || !own)
        return 0;
    memset(out, 0, AWDL_BA_FRAME_LEN);
    out[0] = 0xd0;
    memcpy(&out[4], req->peer, 6);
    memcpy(&out[10], own, 6);
    memcpy(&out[16], req->bssid, 6);
    set_seqctl(out, seq);
    out[24] = 3;
    out[25] = 1;
    out[26] = req->token;
    put16(&out[27], status);
    uint16_t window = req->window ? req->window : AWDL_BA_WINDOW;
    if (window > AWDL_BA_WINDOW)
        window = AWDL_BA_WINDOW;
    uint16_t params = (uint16_t)(((allow_amsdu && req->amsdu) ? 1u : 0u) |
                                 2u | ((req->tid & 7u) << 2) |
                                 (window << 6));
    put16(&out[29], params);
    return AWDL_BA_FRAME_LEN;
}

bool awdl_ba_parse_addba_request(const uint8_t *frame, size_t len,
                                 const uint8_t own[6],
                                 struct awdl_ba_request *out)
{
    if (!frame || !own || !out || len < AWDL_BA_FRAME_LEN)
        return false;
    if (frame[0] != 0xd0 || memcmp(&frame[4], own, 6) != 0 ||
        frame[24] != 3 || frame[25] != 0)
        return false;
    uint16_t params = get16(&frame[27]);
    uint16_t seqctl = get16(&frame[31]);
    unsigned tid = (params >> 2) & 15u;
    if (tid >= 8)
        return false;
    memcpy(out->peer, &frame[10], 6);
    memcpy(out->bssid, &frame[16], 6);
    out->token = frame[26];
    out->tid = (uint8_t)tid;
    out->amsdu = (params & 1u) != 0;
    out->immediate = (params & 2u) != 0;
    out->window = (uint16_t)(params >> 6);
    if (!out->window || out->window > AWDL_BA_WINDOW)
        out->window = AWDL_BA_WINDOW;
    out->ssn = (uint16_t)(seqctl >> 4);
    return true;
}

bool awdl_ba_parse_addba_answer(const uint8_t *frame, size_t len,
                                const uint8_t own[6],
                                struct awdl_ba_answer *out)
{
    if (!frame || !own || !out || len < AWDL_BA_FRAME_LEN)
        return false;
    if (frame[0] != 0xd0 || memcmp(&frame[4], own, 6) != 0 ||
        frame[24] != 3 || frame[25] != 1)
        return false;
    out->token = frame[26];
    out->status = get16(&frame[27]);
    uint16_t params = get16(&frame[29]);
    out->tid = (uint8_t)((params >> 2) & 15u);
    out->window = (uint16_t)(params >> 6);
    if (!out->window || out->window > AWDL_BA_WINDOW)
        out->window = AWDL_BA_WINDOW;
    out->immediate = (params & 2u) != 0;
    out->amsdu = (params & 1u) != 0;
    return true;
}

size_t awdl_ba_build_delba(uint8_t *out, size_t cap, const uint8_t peer[6],
                           const uint8_t own[6], const uint8_t bssid[6],
                           uint8_t tid, bool initiator, uint16_t seq)
{
    if (!out || cap < AWDL_BA_DELBA_LEN || !peer || !own || !bssid)
        return 0;
    memset(out, 0, AWDL_BA_DELBA_LEN);
    out[0] = 0xd0;
    memcpy(&out[4], peer, 6);
    memcpy(&out[10], own, 6);
    memcpy(&out[16], bssid, 6);
    set_seqctl(out, seq);
    out[24] = 3;
    out[25] = 2;
    uint16_t params = (uint16_t)(((initiator ? 1u : 0u) << 11) |
                                 ((tid & 15u) << 12));
    put16(&out[26], params);
    out[28] = 39;
    return AWDL_BA_DELBA_LEN;
}

bool awdl_ba_parse_delba(const uint8_t *frame, size_t len,
                         const uint8_t own[6], bool *peer_was_sender,
                         uint8_t *tid)
{
    if (!frame || !own || len < 28 || frame[0] != 0xd0 ||
        memcmp(&frame[4], own, 6) != 0 || frame[24] != 3 || frame[25] != 2)
        return false;
    uint16_t params = get16(&frame[26]);
    if (peer_was_sender)
        *peer_was_sender = ((params >> 11) & 1u) != 0;
    if (tid)
        *tid = (uint8_t)((params >> 12) & 15u);
    return true;
}

size_t awdl_ba_build_qos_data(const uint8_t *plain, size_t len, uint8_t tid,
                              uint16_t seq, uint8_t *out, size_t cap)
{
    if (!plain || !out || len < 24 || plain[0] != 0x08 || cap < len + 2)
        return 0;
    memcpy(out, plain, 24);
    out[0] = 0x88;
    set_seqctl(out, seq);
    out[24] = (uint8_t)(tid & 7u);
    out[25] = 0;
    memcpy(&out[26], &plain[24], len - 24);
    return len + 2;
}

static bool amsdu_eligible(const uint8_t *f, size_t len)
{
    if (!f || len < 32 || len - 24 > 2304 || f[0] != 0x08)
        return false;
    const uint8_t rejected = 0x03u | 0x04u | 0x08u | 0x20u | 0x40u | 0x80u;
    if (f[1] & rejected)
        return false;
    if (f[22] & 0x0fu)
        return false;
    if (f[4] & 1u)
        return false;
    return true;
}

size_t awdl_ba_build_amsdu(const uint8_t *first, size_t first_len,
                           const uint8_t *second, size_t second_len,
                           uint8_t tid, uint16_t seq, uint8_t *out,
                           size_t cap)
{
    if (!amsdu_eligible(first, first_len) ||
        !amsdu_eligible(second, second_len))
        return 0;
    size_t a = first_len - 24;
    size_t b = second_len - 24;
    size_t sub_a = 14 + a;
    size_t pad = (4 - (sub_a % 4)) % 4;
    size_t total = 26 + sub_a + pad + 14 + b;
    if (total > 3835 || cap < total)
        return 0;
    memcpy(out, first, 24);
    out[0] = 0x88;
    set_seqctl(out, seq);
    out[24] = 0x80;
    out[25] = (uint8_t)(tid & 7u);
    size_t p = 26;
    memcpy(&out[p], &first[4], 6);
    memcpy(&out[p + 6], &first[10], 6);
    out[p + 12] = (uint8_t)(a >> 8);
    out[p + 13] = (uint8_t)a;
    memcpy(&out[p + 14], &first[24], a);
    p += sub_a;
    memset(&out[p], 0, pad);
    p += pad;
    memcpy(&out[p], &second[4], 6);
    memcpy(&out[p + 6], &second[10], 6);
    out[p + 12] = (uint8_t)(b >> 8);
    out[p + 13] = (uint8_t)b;
    memcpy(&out[p + 14], &second[24], b);
    p += 14 + b;
    return p;
}

void awdl_ba_tx_init(struct awdl_ba_tx *tx, const uint8_t own[6],
                     const uint8_t peer[6], const uint8_t bssid[6])
{
    if (!tx)
        return;
    memset(tx, 0, sizeof(*tx));
    if (own)
        memcpy(tx->own, own, 6);
    if (peer)
        memcpy(tx->peer, peer, 6);
    if (bssid)
        memcpy(tx->bssid, bssid, 6);
    tx->window = AWDL_BA_WINDOW;
}

void awdl_ba_tx_reset(struct awdl_ba_tx *tx)
{
    if (!tx)
        return;
    uint8_t own[6], peer[6], bssid[6];
    memcpy(own, tx->own, 6);
    memcpy(peer, tx->peer, 6);
    memcpy(bssid, tx->bssid, 6);
    awdl_ba_tx_init(tx, own, peer, bssid);
}

void awdl_ba_tx_start(struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx)
        return;
    if (tx->state == AWDL_BA_COOLDOWN && now_us < tx->cooldown_until_us)
        return;
    tx->state = AWDL_BA_ASKING;
    tx->ask_started_us = now_us;
    tx->last_ask_us = 0;
    tx->asks = 0;
    tx->asked_once = false;
    tx->start_seq = tx->next_seq;
    tx->window = AWDL_BA_WINDOW;
    tx->pending_qos = false;
    tx->delba_pending = false;
}

bool awdl_ba_tx_active(const struct awdl_ba_tx *tx)
{
    return tx && tx->state == AWDL_BA_ACTIVE;
}

static bool asking_expired(const struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (tx->asks >= AWDL_BA_ASK_MAX)
        return true;
    if (tx->asked_once && now_us >= tx->ask_started_us &&
        now_us - tx->ask_started_us >= AWDL_BA_ASK_TIMEOUT_US)
        return true;
    return false;
}

bool awdl_ba_tx_addba_due(const struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_ASKING)
        return false;
    if (asking_expired(tx, now_us))
        return false;
    if (!tx->asked_once)
        return true;
    return now_us >= tx->last_ask_us &&
           now_us - tx->last_ask_us >= AWDL_BA_ASK_INTERVAL_US;
}

size_t awdl_ba_tx_build_request(struct awdl_ba_tx *tx, uint8_t *out,
                                size_t cap, uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_ASKING)
        return 0;
    if (asking_expired(tx, now_us)) {
        tx->state = AWDL_BA_COOLDOWN;
        tx->cooldown_until_us = now_us + AWDL_BA_COOLDOWN_US;
        return 0;
    }
    if (!awdl_ba_tx_addba_due(tx, now_us))
        return 0;
    if (!tx->asked_once) {
        tx->ask_started_us = now_us;
        tx->start_seq = tx->next_seq;
        tx->token++;
        if (!tx->token)
            tx->token = 1;
        tx->asked_once = true;
    }
    tx->last_ask_us = now_us;
    tx->asks++;
    return awdl_ba_build_addba_request(out, cap, tx->peer, tx->own, tx->bssid,
                                       tx->token, AWDL_BA_TID, tx->window,
                                       tx->start_seq,
                                       (uint16_t)(tx->mgmt_seq++ & 0x0fff),
                                       false);
}

bool awdl_ba_tx_on_answer(struct awdl_ba_tx *tx, const uint8_t *frame,
                          size_t len, uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_ASKING || !frame ||
        len < AWDL_BA_FRAME_LEN)
        return false;
    if (memcmp(&frame[4], tx->own, 6) != 0 ||
        memcmp(&frame[10], tx->peer, 6) != 0)
        return false;
    struct awdl_ba_answer ans;
    if (!awdl_ba_parse_addba_answer(frame, len, tx->own, &ans))
        return false;
    if (ans.token != tx->token)
        return false;
    if (ans.tid != AWDL_BA_TID || ans.status != 0 || !ans.immediate) {
        tx->state = AWDL_BA_COOLDOWN;
        tx->cooldown_until_us = now_us + AWDL_BA_COOLDOWN_US;
        tx->pending_qos = false;
        return true;
    }
    tx->window = ans.window ? ans.window : AWDL_BA_WINDOW;
    if (tx->window > AWDL_BA_WINDOW)
        tx->window = AWDL_BA_WINDOW;
    tx->state = AWDL_BA_SETUP_PENDING;
    tx->pending_qos = false;
    return true;
}

bool awdl_ba_tx_confirm_setup(struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_SETUP_PENDING)
        return false;
    tx->state = AWDL_BA_ACTIVE;
    tx->next_seq = tx->start_seq;
    tx->last_activity_us = now_us;
    tx->last_bar_us = now_us;
    tx->unbarred = 0;
    return true;
}

bool awdl_ba_tx_prepare_qos(struct awdl_ba_tx *tx, const uint8_t *plain,
                            size_t len, uint8_t *out, size_t cap)
{
    if (!tx || tx->state != AWDL_BA_ACTIVE || tx->pending_qos || !plain)
        return false;
    if (len < 24 || plain[0] != 0x08 ||
        memcmp(&plain[4], tx->peer, 6) != 0 ||
        memcmp(&plain[10], tx->own, 6) != 0 ||
        memcmp(&plain[16], tx->bssid, 6) != 0)
        return false;
    size_t n = awdl_ba_build_qos_data(plain, len, AWDL_BA_TID, tx->next_seq,
                                      out, cap);
    if (!n)
        return false;
    tx->pending_qos = true;
    tx->pending_seq = tx->next_seq;
    return true;
}

bool awdl_ba_tx_confirm_submission(struct awdl_ba_tx *tx, bool submitted,
                                   uint64_t now_us)
{
    if (!tx || !tx->pending_qos)
        return false;
    if (submitted) {
        tx->next_seq = (uint16_t)((tx->pending_seq + 1u) & 0x0fff);
        tx->last_activity_us = now_us;
        if (tx->unbarred != 0xffffu)
            tx->unbarred++;
    }
    tx->pending_qos = false;
    return true;
}

bool awdl_ba_tx_bar_due(const struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_ACTIVE || !tx->unbarred)
        return false;
    if (tx->unbarred >= AWDL_BA_BAR_EVERY)
        return true;
    return now_us >= tx->last_bar_us &&
           now_us - tx->last_bar_us >= AWDL_BA_BAR_INTERVAL_US;
}

size_t awdl_ba_tx_build_bar(struct awdl_ba_tx *tx, uint8_t *out, size_t cap,
                            uint64_t now_us)
{
    if (!tx || tx->state != AWDL_BA_ACTIVE || !out || cap < AWDL_BA_BAR_LEN)
        return 0;
    memset(out, 0, AWDL_BA_BAR_LEN);
    out[0] = 0x84; /* BlockAck Request (control) */
    memcpy(&out[4], tx->peer, 6);
    memcpy(&out[10], tx->own, 6);
    uint16_t ctrl = (uint16_t)((AWDL_BA_TID & 0x0fu) << 12);
    put16(&out[16], ctrl);
    uint16_t ssn = (uint16_t)((tx->next_seq + 4096u - AWDL_BA_BAR_KEEP) &
                              0x0fffu);
    put16(&out[18], (uint16_t)(ssn << 4));
    tx->unbarred = 0;
    tx->last_bar_us = now_us;
    tx->bars++;
    return AWDL_BA_BAR_LEN;
}

bool awdl_ba_tx_request_delba(struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx)
        return false;
    if (tx->state != AWDL_BA_ACTIVE && tx->state != AWDL_BA_SETUP_PENDING)
        return false;
    tx->delba_pending = true;
    tx->state = AWDL_BA_COOLDOWN;
    tx->cooldown_until_us = now_us;
    tx->pending_qos = false;
    return true;
}

size_t awdl_ba_tx_build_delba(struct awdl_ba_tx *tx, uint8_t *out,
                              size_t cap)
{
    if (!tx || !tx->delba_pending)
        return 0;
    return awdl_ba_build_delba(out, cap, tx->peer, tx->own, tx->bssid,
                               AWDL_BA_TID, true,
                               (uint16_t)(tx->mgmt_seq++ & 0x0fff));
}

bool awdl_ba_tx_confirm_delba(struct awdl_ba_tx *tx, bool submitted)
{
    if (!tx || !tx->delba_pending)
        return false;
    if (submitted)
        tx->delba_pending = false;
    return submitted;
}

bool awdl_ba_tx_on_delba(struct awdl_ba_tx *tx, const uint8_t *frame,
                         size_t len, uint64_t now_us)
{
    if (!tx || !frame ||
        (tx->state != AWDL_BA_ACTIVE && tx->state != AWDL_BA_SETUP_PENDING))
        return false;
    if (memcmp(&frame[4], tx->own, 6) != 0 ||
        memcmp(&frame[10], tx->peer, 6) != 0)
        return false;
    bool peer_was_sender = false;
    uint8_t tid = 0;
    if (!awdl_ba_parse_delba(frame, len, tx->own, &peer_was_sender, &tid) ||
        peer_was_sender || tid != AWDL_BA_TID)
        return false;
    tx->delba_pending = false;
    tx->state = AWDL_BA_COOLDOWN;
    tx->cooldown_until_us = now_us;
    tx->pending_qos = false;
    return true;
}

void awdl_ba_tx_tick(struct awdl_ba_tx *tx, uint64_t now_us)
{
    if (!tx)
        return;
    if (tx->state == AWDL_BA_ASKING || tx->state == AWDL_BA_SETUP_PENDING) {
        if (asking_expired(tx, now_us)) {
            tx->state = AWDL_BA_COOLDOWN;
            tx->cooldown_until_us = now_us + AWDL_BA_COOLDOWN_US;
            tx->pending_qos = false;
        }
        return;
    }
    if (tx->state == AWDL_BA_ACTIVE) {
        if (now_us >= tx->last_activity_us &&
            now_us - tx->last_activity_us >= AWDL_BA_IDLE_US &&
            !tx->pending_qos)
            (void)awdl_ba_tx_request_delba(tx, now_us);
        return;
    }
    if (tx->state == AWDL_BA_COOLDOWN && !tx->delba_pending &&
        now_us >= tx->cooldown_until_us)
        tx->state = AWDL_BA_IDLE;
}
