#ifndef AWDL_BA_H
#define AWDL_BA_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_BA_WINDOW 64
#define AWDL_BA_FRAME_LEN 33
#define AWDL_BA_DELBA_LEN 30
#define AWDL_BA_BAR_LEN 20
#define AWDL_BA_TID 0
#define AWDL_BA_ASK_INTERVAL_US 100000ULL
#define AWDL_BA_ASK_TIMEOUT_US 5000000ULL
#define AWDL_BA_ASK_MAX 20
#define AWDL_BA_COOLDOWN_US 60000000ULL
#define AWDL_BA_IDLE_US 600000000ULL
/* BK7258 RTL8852CU runs a whole 30 MiB transfer under one agreement with no
 * host BARs; our 20 ms / 32-frame BARs were firing ~50x/s and moving the
 * peer's reorder window ahead of in-flight MPDUs. Keep BARs as a rare
 * safety valve only. */
#define AWDL_BA_BAR_EVERY 1024
#define AWDL_BA_BAR_INTERVAL_US 1000000ULL
#define AWDL_BA_BAR_KEEP 16

struct awdl_ba_session {
    uint16_t start_seq;
    uint16_t next_seq;
    uint64_t received;
    bool active;
};

struct awdl_mpdu {
    const uint8_t *data;
    uint16_t len;
};

enum awdl_ba_tx_state {
    AWDL_BA_IDLE = 0,
    AWDL_BA_ASKING,
    AWDL_BA_SETUP_PENDING,
    AWDL_BA_ACTIVE,
    AWDL_BA_COOLDOWN,
};

struct awdl_ba_tx {
    uint8_t own[6];
    uint8_t peer[6];
    uint8_t bssid[6];
    enum awdl_ba_tx_state state;
    uint16_t window;
    uint16_t start_seq;
    uint16_t next_seq;
    uint16_t mgmt_seq;
    uint8_t token;
    uint8_t asks;
    bool asked_once;
    bool pending_qos;
    bool delba_pending;
    uint16_t pending_seq;
    uint64_t ask_started_us;
    uint64_t last_ask_us;
    uint64_t cooldown_until_us;
    uint64_t last_activity_us;
    uint64_t last_bar_us;
    uint16_t unbarred;
    uint32_t bars;
};

struct awdl_ba_request {
    uint8_t peer[6];
    uint8_t bssid[6];
    uint8_t token;
    uint8_t tid;
    bool immediate;
    bool amsdu;
    uint16_t window;
    uint16_t ssn;
};

struct awdl_ba_answer {
    uint8_t token;
    uint8_t tid;
    uint16_t status;
    uint16_t window;
    bool immediate;
    bool amsdu;
};

/* RX reorder window. */
void awdl_ba_init(struct awdl_ba_session *ba, uint16_t start_seq);
void awdl_ba_reset(struct awdl_ba_session *ba);
int awdl_ba_mark(struct awdl_ba_session *ba, uint16_t seq);
int awdl_ba_ready(const struct awdl_ba_session *ba, uint16_t *out, int max);
int awdl_ba_advance(struct awdl_ba_session *ba, uint16_t *out, int max);

/* A-MPDU framing (RX/TX raw payload). */
size_t awdl_ampdu_pack(const struct awdl_mpdu *mpdu, int count,
                       uint8_t *out, size_t cap);
int awdl_ampdu_unpack(const uint8_t *in, size_t len,
                      struct awdl_mpdu *out, int max);

/* Block Ack management frames (TID 0, AWDL BSSID). */
size_t awdl_ba_build_addba_request(uint8_t *out, size_t cap,
                                   const uint8_t peer[6], const uint8_t own[6],
                                   const uint8_t bssid[6], uint8_t token,
                                   uint8_t tid, uint16_t window,
                                   uint16_t start_seq, uint16_t seq,
                                   bool amsdu);
size_t awdl_ba_build_addba_response(uint8_t *out, size_t cap,
                                    const struct awdl_ba_request *req,
                                    const uint8_t own[6], uint16_t seq,
                                    bool allow_amsdu, uint16_t status);
bool awdl_ba_parse_addba_request(const uint8_t *frame, size_t len,
                                 const uint8_t own[6],
                                 struct awdl_ba_request *out);
bool awdl_ba_parse_addba_answer(const uint8_t *frame, size_t len,
                                const uint8_t own[6],
                                struct awdl_ba_answer *out);
size_t awdl_ba_build_delba(uint8_t *out, size_t cap,
                           const uint8_t peer[6], const uint8_t own[6],
                           const uint8_t bssid[6], uint8_t tid,
                           bool initiator, uint16_t seq);
bool awdl_ba_parse_delba(const uint8_t *frame, size_t len,
                         const uint8_t own[6], bool *peer_was_sender,
                         uint8_t *tid);

/* Wrap a plain data frame as QoS data with sequence number `seq`. */
size_t awdl_ba_build_qos_data(const uint8_t *plain, size_t len, uint8_t tid,
                              uint16_t seq, uint8_t *out, size_t cap);
size_t awdl_ba_build_amsdu(const uint8_t *first, size_t first_len,
                           const uint8_t *second, size_t second_len,
                           uint8_t tid, uint16_t seq, uint8_t *out,
                           size_t cap);

/* TX Block Ack session state machine. */
void awdl_ba_tx_init(struct awdl_ba_tx *tx, const uint8_t own[6],
                     const uint8_t peer[6], const uint8_t bssid[6]);
void awdl_ba_tx_reset(struct awdl_ba_tx *tx);
void awdl_ba_tx_start(struct awdl_ba_tx *tx, uint64_t now_us);
bool awdl_ba_tx_active(const struct awdl_ba_tx *tx);
bool awdl_ba_tx_addba_due(const struct awdl_ba_tx *tx, uint64_t now_us);
size_t awdl_ba_tx_build_request(struct awdl_ba_tx *tx, uint8_t *out,
                                size_t cap, uint64_t now_us);
bool awdl_ba_tx_on_answer(struct awdl_ba_tx *tx, const uint8_t *frame,
                          size_t len, uint64_t now_us);
bool awdl_ba_tx_confirm_setup(struct awdl_ba_tx *tx, uint64_t now_us);
bool awdl_ba_tx_prepare_qos(struct awdl_ba_tx *tx, const uint8_t *plain,
                            size_t len, uint8_t *out, size_t cap);
bool awdl_ba_tx_confirm_submission(struct awdl_ba_tx *tx, bool submitted,
                                   uint64_t now_us);
void awdl_ba_tx_tick(struct awdl_ba_tx *tx, uint64_t now_us);
bool awdl_ba_tx_request_delba(struct awdl_ba_tx *tx, uint64_t now_us);
size_t awdl_ba_tx_build_delba(struct awdl_ba_tx *tx, uint8_t *out,
                              size_t cap);
bool awdl_ba_tx_confirm_delba(struct awdl_ba_tx *tx, bool submitted);
bool awdl_ba_tx_on_delba(struct awdl_ba_tx *tx, const uint8_t *frame,
                         size_t len, uint64_t now_us);
bool awdl_ba_tx_bar_due(const struct awdl_ba_tx *tx, uint64_t now_us);
size_t awdl_ba_tx_build_bar(struct awdl_ba_tx *tx, uint8_t *out, size_t cap,
                            uint64_t now_us);

#ifdef __cplusplus
}
#endif

#endif
