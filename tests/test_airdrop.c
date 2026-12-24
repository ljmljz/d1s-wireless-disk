#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>

#include "airdrop.h"
#include "airdrop_archive.h"
#include "airdrop_ble.h"
#include "bt_ble.h"
#include "airdrop_crypto.h"
#include "airdrop_mdns.h"
#include "awdl.h"
#include "awdl_ba.h"
#include "awdl_rx_reorder.h"
#include "awdl_frame.h"
#include "awdl_window.h"
#include "opendrop.h"
#include "opendrop_client.h"
#include "opendrop_tls.h"
#include "opendrop_server.h"
#include "sim_radio.h"
#include "sim_hci.h"
#include "rtl8822cu_bt.h"
#include "storage.h"
#include "ui.h"
#include "wifi_mgmt.h"
#include "webui.h"

static const uint8_t k_peer[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
static const uint8_t k_self[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};

static void test_storage_and_crypto(void)
{
    char dir[] = "/tmp/airdrop-test-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);
    assert(storage_write_file("a.txt", "hello", 5) == 0);
    assert(storage_append_file("a.txt", "world", 5) == 0);

    /* Cancel after at least one buffer flush; preserve the committed file. */
    storage_writer *writer = NULL;
    assert(storage_open("a.txt", false, &writer) == 0);
    uint8_t chunk[4097] = {0};
    for (int i = 0; i < 17; ++i)
        assert(storage_write(writer, chunk, sizeof(chunk)) == 0);
    assert(storage_close(writer, false) == 0);
    char path[512];
    snprintf(path, sizeof(path), "%s/a.txt.part", dir);
    assert(access(path, F_OK) != 0);
    snprintf(path, sizeof(path), "%s/a.txt", dir);
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    char got[16] = {0};
    assert(fread(got, 1, 10, f) == 10);
    fclose(f);
    assert(memcmp(got, "helloworld", 10) == 0);

    uint8_t out[32];
    assert(airdrop_crypto_sha256("abc", 3, out) == 0);
    static const uint8_t want[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,
        0x5d,0xae,0x22,0x23,0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,
        0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    assert(memcmp(out, want, 32) == 0);
    uint8_t rnd[32] = {0};
    assert(airdrop_crypto_random(rnd, sizeof(rnd)) == 0);
    int nonzero = 0;
    for (size_t i = 0; i < sizeof(rnd); i++)
        nonzero |= rnd[i] != 0;
    assert(nonzero);
}

static void test_awdl_frame(void)
{
    uint8_t frame[AWDL_FRAME_MAX];
    struct awdl_mif_params p = {
        .src = k_self,
        .master = k_peer,
        .instance = "D1s-AirDrop",
        .metric = 42,
        .counter = 7,
        .tsf_us = 100000,
        .aw_seq = 9,
        .channel = 6,
        .have_window = true,
        .rx_now_us = 100500,
        .phase_us = 100000,
    };
    size_t len = awdl_frame_build_mif(frame, sizeof(frame), &p);
    assert(len > 100 && len <= sizeof(frame));

    struct awdl_frame_info info;
    assert(awdl_frame_parse(frame, len, &info));
    assert(info.subtype == AWDL_SUBTYPE_MIF);
    assert(memcmp(info.src, k_self, 6) == 0);
    assert(memcmp(info.master, k_peer, 6) == 0);
    assert(info.metric == 42);
    assert(info.counter == 7);
    assert(info.has_aw_seq && info.aw_seq == 9);
    assert(info.has_chanseq);
    assert(info.ch6_mask == 0xffff);
    assert(info.has_service);
    assert(strcmp(info.instance, "D1s-AirDrop") == 0);

    const uint8_t payload[] = "hello";
    len = awdl_frame_build_data(frame, sizeof(frame), k_self, k_peer, NULL,
                                payload, sizeof(payload) - 1);
    assert(len == 32 + sizeof(payload) - 1);
    assert(awdl_frame_parse(frame, len, &info));
    assert(info.is_data);
    assert(info.payload_len == sizeof(payload) - 1);
    assert(memcmp(info.payload, payload, sizeof(payload) - 1) == 0);
}

static void test_window(void)
{
    struct awdl_window w;
    awdl_window_init(&w, 0x0001);
    assert(!awdl_window_open_at(&w, 0));
    assert(awdl_window_open_at(&w, 2000));
    assert(!awdl_window_open_at(&w, AWDL_SLOT_US - AWDL_WIN_GUARD_US));
    assert(awdl_window_next_at(&w, 0) == AWDL_WIN_LEAD_US);
    assert(awdl_window_next_at(&w, 2000) == 0);
    assert(awdl_chanseq_mask_of((const uint8_t[16]){6,6,44,149}, 6) == 0x0003);
}

static void test_awdl_state(void)
{
    struct sim_radio radio;
    sim_radio_init(&radio, 1000000);
    assert(awdl_init(&radio.ops, NULL) == 0);
    assert(awdl_set_local_addr(k_self) == 0);
    assert(awdl_start() == 0);
    assert(radio.monitor);
    assert(awdl_poll() == 0);
    assert(radio.tx_count == 1);
    assert(awdl_is_synced());
    assert(awdl_current_channel() == AWDL_CHAN_6);

    uint8_t frame[AWDL_FRAME_MAX];
    struct awdl_mif_params p = {
        .src = k_peer,
        .master = k_peer,
        .instance = "Peer",
        .metric = 40,
        .counter = 3,
        .tsf_us = 1010000,
        .aw_seq = 1,
        .channel = 6,
        .have_window = true,
        .rx_now_us = 1010000,
        .phase_us = 1000000,
    };
    size_t len = awdl_frame_build_mif(frame, sizeof(frame), &p);
    sim_radio_advance(&radio, 1000);
    assert(awdl_on_rx_frame(frame, (uint32_t)len, -40) == 0);

    uint8_t master[6];
    assert(awdl_get_master(master) == 0);
    assert(memcmp(master, k_peer, 6) == 0);
    assert(awdl_current_channel_mask() == 0xffff);
    struct awdl_peer peers[4];
    int n = awdl_get_peers(peers, 4);
    assert(n == 1);
    assert(memcmp(peers[0].addr, k_peer, 6) == 0);
    assert(peers[0].election_metric == 40);
    assert(awdl_stop() == 0);
    assert(!radio.monitor);
}

static void test_mdns(void)
{
    uint8_t packet[512];
    size_t len = airdrop_mdns_build_announce(packet, sizeof(packet), "D1s", 8770);
    assert(len > 100);

    struct airdrop_mdns_info info;
    assert(airdrop_mdns_parse(packet, len, &info) == 0);
    assert(strcmp(info.instance, "D1s") == 0);
    assert(info.port == 8770);
    assert(info.has_ipv4);
    assert(strstr(info.txt, "flags=1019") != NULL);

    uint8_t query[128];
    size_t qlen = airdrop_mdns_build_query(query, sizeof(query), "_airdrop._tcp.local");
    assert(qlen > 12);
    assert(airdrop_mdns_init("D1s", 8770) == 0);
    uint8_t resp[512];
    size_t rlen = 0;
    assert(airdrop_mdns_handle_packet(query, qlen, resp, sizeof(resp), &rlen) == 1);
    assert(airdrop_mdns_parse(resp, rlen, &info) == 0);
    assert(strcmp(info.instance, "D1s") == 0);
}

static size_t put_octal(uint8_t *p, size_t width, unsigned long v)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%0*lo", (int)width, v);
    memcpy(p, tmp, width);
    return width;
}

static size_t build_cpio(uint8_t *out, size_t cap, const char *name,
                         const void *data, size_t len)
{
    size_t pos = 0;
    size_t nlen = strlen(name) + 1;
    if (pos + 76 + nlen + len + 76 + 11 > cap)
        return 0;
    memset(&out[pos], '0', 76);
    memcpy(&out[pos], "070707", 6);
    put_octal(&out[pos + 6], 6, 0);
    put_octal(&out[pos + 12], 6, 1);
    put_octal(&out[pos + 18], 6, 0100644);
    put_octal(&out[pos + 24], 6, 0);
    put_octal(&out[pos + 30], 6, 0);
    put_octal(&out[pos + 36], 6, 1);
    put_octal(&out[pos + 42], 6, 0);
    put_octal(&out[pos + 48], 11, 0);
    put_octal(&out[pos + 59], 6, nlen);
    put_octal(&out[pos + 65], 11, len);
    pos += 76;
    memcpy(&out[pos], name, nlen);
    pos += nlen;
    memcpy(&out[pos], data, len);
    pos += len;

    memset(&out[pos], '0', 76);
    memcpy(&out[pos], "070707", 6);
    put_octal(&out[pos + 18], 6, 0100644);
    put_octal(&out[pos + 59], 6, 11);
    put_octal(&out[pos + 65], 11, 0);
    pos += 76;
    memcpy(&out[pos], "TRAILER!!!", 11);
    pos += 11;
    return pos;
}

static void test_opendrop(void)
{
    char dir[] = "/tmp/airdrop-http-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);
    struct opendrop_config ocfg = {
        .device_name = "D1s",
        .save_dir = dir,
        .max_file_mb = 8,
    };
    assert(opendrop_init(&ocfg, NULL) == 0);
    assert(opendrop_start() == 0);

    uint8_t resp[4096];
    size_t rlen = 0;
    const char *get = "GET /Discover HTTP/1.1\r\nHost: x\r\n\r\n";
    assert(opendrop_handle_http(get, strlen(get), resp, sizeof(resp), &rlen) == 0);
    assert(rlen > 32);
    assert(memcmp(resp, "HTTP/1.1 200 OK", 15) == 0);
    assert(memmem(resp, rlen, "bplist00", 8) != NULL);

    const char *ask = "POST /Ask HTTP/1.1\r\nContent-Length: 0\r\n\r\n";
    assert(opendrop_handle_http(ask, strlen(ask), resp, sizeof(resp), &rlen) == 0);
    assert(memcmp(resp, "HTTP/1.1 200 OK", 15) == 0);

    uint8_t cpio[1024];
    const char *content = "airdrop-data";
    size_t clen = build_cpio(cpio, sizeof(cpio), "note.txt", content, strlen(content));
    assert(clen > 0);
    char req[2048];
    int head = snprintf(req, sizeof(req),
                        "POST /Upload HTTP/1.1\r\nContent-Length: %zu\r\n\r\n", clen);
    assert(head > 0 && (size_t)head + clen <= sizeof(req));
    memcpy(&req[head], cpio, clen);
    assert(opendrop_handle_http(req, (size_t)head + clen, resp, sizeof(resp), &rlen) == 0);
    assert(memcmp(resp, "HTTP/1.1 200 OK", 15) == 0);

    char path[512];
    snprintf(path, sizeof(path), "%s/note.txt", dir);
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    char got[32] = {0};
    assert(fread(got, 1, strlen(content), f) == strlen(content));
    fclose(f);
    assert(memcmp(got, content, strlen(content)) == 0);

    {
        uint8_t *cp = NULL, *dz = NULL;
        size_t cplen = 0, dzlen = 0;
        const char *scontent = "streaming DVZip upload payload";
        assert(airdrop_archive_build_cpio("streamed.txt", scontent,
                                          strlen(scontent), &cp, &cplen) == 0);
        assert(airdrop_archive_dvzip_encode(cp, cplen, &dz, &dzlen) == 0);
        struct opendrop_upload_stream *us = opendrop_upload_stream_begin();
        assert(us != NULL);
        for (size_t off = 0; off < dzlen; off += 17) {
            size_t chunk = dzlen - off < 17 ? dzlen - off : 17;
            assert(opendrop_upload_stream_write(us, dz + off, chunk) == 0);
        }
        assert(opendrop_upload_stream_end(us, 0) == 0);
        free(cp);
        free(dz);
        snprintf(path, sizeof(path), "%s/streamed.txt", dir);
        f = fopen(path, "rb");
        assert(f != NULL);
        memset(got, 0, sizeof(got));
        assert(fread(got, 1, strlen(scontent), f) == strlen(scontent));
        fclose(f);
        assert(memcmp(got, scontent, strlen(scontent)) == 0);
    }

    struct opendrop_upload up;
    assert(opendrop_upload_begin(&up, k_peer, "stream.bin", 6) == 0);
    assert(opendrop_upload_write(&up, "abc", 3) == 0);
    assert(opendrop_upload_write(&up, "def", 3) == 0);
    assert(opendrop_upload_end(&up, 0) == 0);
    snprintf(path, sizeof(path), "%s/stream.bin", dir);
    f = fopen(path, "rb");
    assert(f != NULL);
    memset(got, 0, sizeof(got));
    assert(fread(got, 1, 6, f) == 6);
    fclose(f);
    assert(memcmp(got, "abcdef", 6) == 0);

    const char *missing = "GET /nope HTTP/1.1\r\n\r\n";
    assert(opendrop_handle_http(missing, strlen(missing), resp, sizeof(resp), &rlen) == 0);
    assert(memcmp(resp, "HTTP/1.1 404", 12) == 0);
    assert(opendrop_stop() == 0);
}

struct reorder_test_log {
    uint16_t seqs[16];
    int n;
};

static void reorder_test_emit(const uint8_t *frame, uint32_t len,
                              const struct awdl_rx_meta *meta, void *ctx)
{
    (void)len;
    (void)meta;
    struct reorder_test_log *log = ctx;
    if (log->n < 16)
        log->seqs[log->n++] =
            (uint16_t)(((frame[22] | (frame[23] << 8)) >> 4) & 0x0fff);
}

static void reorder_make_qos(uint8_t frame[40], const uint8_t peer[6],
                             uint16_t seq, uint8_t tid, uint8_t marker)
{
    memset(frame, 0, 40);
    frame[0] = 0x88;
    memcpy(frame + 10, peer, 6);
    frame[22] = (uint8_t)(seq << 4);
    frame[23] = (uint8_t)(seq >> 4);
    frame[24] = tid;
    frame[26] = marker;
}

static void test_rx_reorder(void)
{
    static const uint8_t peer[6] = { 0x02, 0, 0, 0, 0, 9 };
    uint8_t frame[40];
    struct awdl_rx_meta meta = { .rssi = -40, .tsfl = 1, .rate = 0x3f,
                                 .bw = 2, .ampdu = true };
    struct reorder_test_log log = { 0 };
    awdl_rx_reorder_reset();
    assert(awdl_rx_reorder_addba(peer, 0, 100, 64, 1000) == 0);
    reorder_make_qos(frame, peer, 102, 0, 0x02);
    assert(awdl_rx_reorder_process(frame, sizeof(frame), &meta, 1010,
                                   reorder_test_emit, &log) == 1);
    assert(log.n == 0);
    reorder_make_qos(frame, peer, 100, 0, 0x00);
    assert(awdl_rx_reorder_process(frame, sizeof(frame), &meta, 1020,
                                   reorder_test_emit, &log) == 1);
    assert(log.n == 1 && log.seqs[0] == 100);
    assert(awdl_rx_reorder_process(frame, sizeof(frame), &meta, 1025,
                                   reorder_test_emit, &log) == 1);
    assert(log.n == 1);
    reorder_make_qos(frame, peer, 101, 0, 0x01);
    assert(awdl_rx_reorder_process(frame, sizeof(frame), &meta, 1030,
                                   reorder_test_emit, &log) == 1);
    assert(log.n == 3 && log.seqs[1] == 101 && log.seqs[2] == 102);
    struct awdl_rx_reorder_stats st;
    awdl_rx_reorder_get_stats(&st);
    assert(st.received == 4 && st.duplicates == 1 && st.buffered == 1);
    /* Out-of-order frame with a gap flushes after the timeout. */
    awdl_rx_reorder_reset();
    assert(awdl_rx_reorder_addba(peer, 0, 500, 64, 1000) == 0);
    log.n = 0;
    reorder_make_qos(frame, peer, 502, 0, 0x05);
    assert(awdl_rx_reorder_process(frame, sizeof(frame), &meta, 1100,
                                   reorder_test_emit, &log) == 1);
    awdl_rx_reorder_flush(1100 + AWDL_RX_REORDER_TIMEOUT_US - 1,
                          reorder_test_emit, &log);
    assert(log.n == 0);
    awdl_rx_reorder_flush(1100 + AWDL_RX_REORDER_TIMEOUT_US,
                          reorder_test_emit, &log);
    assert(log.n == 1 && log.seqs[0] == 502);
    awdl_rx_reorder_get_stats(&st);
    assert(st.timeouts == 1 && st.delivered == 1);
}

static void test_ba_ampdu(void)
{
    struct awdl_ba_session ba;
    awdl_ba_init(&ba, 10);
    assert(awdl_ba_mark(&ba, 11) == 0);
    uint16_t seq[8];
    assert(awdl_ba_ready(&ba, seq, 8) == 0);
    assert(awdl_ba_mark(&ba, 10) == 0);
    assert(awdl_ba_advance(&ba, seq, 8) == 2);
    assert(seq[0] == 10 && seq[1] == 11);
    assert(ba.next_seq == 12);
    assert(awdl_ba_mark(&ba, 20) == 0);
    assert(awdl_ba_mark(&ba, 12) == 0);
    assert(awdl_ba_advance(&ba, seq, 8) == 1);
    assert(ba.next_seq == 13);

    const uint8_t a[] = {1, 2, 3};
    const uint8_t b[] = {4, 5, 6, 7};
    struct awdl_mpdu in[2] = {
        { .data = a, .len = sizeof(a) },
        { .data = b, .len = sizeof(b) },
    };
    uint8_t ampdu[64];
    size_t n = awdl_ampdu_pack(in, 2, ampdu, sizeof(ampdu));
    assert(n > 0);
    struct awdl_mpdu out[4];
    int got = awdl_ampdu_unpack(ampdu, n, out, 4);
    assert(got == 2);
    assert(out[0].len == sizeof(a) && memcmp(out[0].data, a, sizeof(a)) == 0);
    assert(out[1].len == sizeof(b) && memcmp(out[1].data, b, sizeof(b)) == 0);
}

static void test_airdrop_lifecycle(void)
{
    char dir[] = "/tmp/airdrop-life-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);

    struct sim_radio radio;
    sim_radio_init(&radio, 5000000);
    assert(airdrop_set_radio(&radio.ops) == 0);
    assert(airdrop_set_bt(NULL) == 0);

    struct airdrop_config cfg = {
        .device_name = "test",
        .save_dir = dir,
        .max_file_mb = 1,
    };
    assert(airdrop_init(&cfg) == 0);
    assert(airdrop_state() == AIRDROP_STATE_IDLE);
    assert(airdrop_start() == 0);
    assert(airdrop_state() == AIRDROP_STATE_ADVERTISING);
    assert(airdrop_poll() == 0);
    assert(radio.tx_count >= 1);

    uint8_t frame[AWDL_FRAME_MAX];
    struct awdl_mif_params p = {
        .src = k_peer,
        .master = k_peer,
        .instance = "Phone",
        .metric = 50,
        .tsf_us = 5010000,
        .have_window = true,
        .rx_now_us = 5010000,
        .phase_us = 5000000,
    };
    size_t len = awdl_frame_build_mif(frame, sizeof(frame), &p);
    assert(awdl_on_rx_frame(frame, (uint32_t)len, -50) == 0);

    struct airdrop_stats st;
    airdrop_get_stats(&st);
    assert(st.peers_seen == 1);
    struct airdrop_mdns_peer peers[4];
    assert(airdrop_mdns_get_peers(peers, 4) == 1);
    assert(strcmp(peers[0].instance, "Phone") == 0);
    assert(airdrop_stop() == 0);
    assert(airdrop_state() == AIRDROP_STATE_IDLE);

    assert(ui_init() == 0);
    assert(ui_set_progress(120) == 0);
    assert(wifi_mgmt_init() == 0);
}


static void test_bt_ble(void)
{
    struct sim_hci hci;
    sim_hci_init(&hci, 100);
    assert(bt_hci_init(&hci.ops) == 0);
    assert(bt_ble_init() == 0);

    uint8_t bd[6];
    assert(bt_ble_read_bd_addr(bd) == 0);
    assert(memcmp(bd, hci.bd_addr, 6) == 0);

    uint8_t adv[AIRDROP_BLE_WAKE_LEN];
    assert(airdrop_ble_wake_adv(adv) == AIRDROP_BLE_WAKE_LEN);
    assert(bt_ble_advertise_start(adv, sizeof(adv), 30) == 0);
    assert(hci.adv_enable == 1);
    assert(hci.adv_len == (int)sizeof(adv));
    assert(memcmp(hci.adv_data, adv, sizeof(adv)) == 0);
    assert(bt_ble_is_advertising());
    assert(bt_ble_advertise_stop() == 0);
    assert(hci.adv_enable == 0);

    assert(bt_ble_scan_start() == 0);
    assert(hci.scan_enable == 1);
    assert(bt_ble_scan_stop() == 0);
    assert(hci.scan_enable == 0);

    assert(sim_hci_inject_adv(&hci, k_peer, adv, sizeof(adv), -42) == 0);
    assert(bt_ble_poll() == 0);
    struct bt_ble_adv_report rep;
    assert(bt_ble_next_report(&rep) == 0);
    assert(rep.len == sizeof(adv));
    assert(memcmp(rep.addr, k_peer, 6) == 0);
    assert(rep.rssi == -42);
    assert(bt_ble_is_airdrop_wake(rep.data, rep.len));
    assert(bt_ble_next_report(&rep) != 0);
}

static void test_airdrop_bt_cycle(void)
{
    char dir[] = "/tmp/airdrop-bt-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);

    struct sim_radio radio;
    sim_radio_init(&radio, 1000000);
    struct sim_hci hci;
    sim_hci_init(&hci, 0);
    assert(airdrop_set_radio(&radio.ops) == 0);
    assert(airdrop_set_bt(&hci.ops) == 0);

    struct airdrop_config cfg = {
        .device_name = "bt-test",
        .save_dir = dir,
        .max_file_mb = 1,
    };
    assert(airdrop_init(&cfg) == 0);
    assert(airdrop_start() == 0);
    assert(airdrop_ble_phase() == AIRDROP_BLE_WAKING);
    assert(radio.tx_count == 0);
    assert(hci.adv_enable == 1);
    assert(hci.scan_enable == 0);

    uint8_t wake[AIRDROP_BLE_WAKE_LEN];
    airdrop_ble_wake_adv(wake);
    assert(wake[14] == 0x01);
    assert(wake[6] == 0x00 && wake[15] == 0x00 && wake[22] == 0x00);
    assert(sim_hci_inject_adv(&hci, k_peer, wake, sizeof(wake), -40) == 0);
    assert(airdrop_poll() == 0);
    assert(airdrop_ble_phase() == AIRDROP_BLE_WAKING);
    assert(radio.tx_count >= 1);
    assert(hci.adv_enable == 1);

    sim_hci_advance(&hci, 10001);
    assert(airdrop_poll() == 0);
    assert(airdrop_ble_phase() == AIRDROP_BLE_WAKING);
    assert(hci.adv_enable == 1);
    assert(airdrop_stop() == 0);
    assert(airdrop_state() == AIRDROP_STATE_IDLE);
}


struct fake_bt_usb {
    struct rtw_usb_ops ops;
    uint8_t ev[16];
    size_t ev_len;
    uint8_t frags[8][260];
    uint32_t frag_len[8];
    int frag_count;
    int cmd_count;
    uint8_t acl[300];
    uint32_t acl_len;
    int acl_count;
};

static void fake_bt_event(struct fake_bt_usb *f, uint16_t opcode,
                          uint8_t status, uint8_t extra)
{
    uint8_t has_extra = opcode == 0xfc20;
    f->ev[0] = 0x04;
    f->ev[1] = 0x0e;
    f->ev[2] = (uint8_t)(has_extra ? 5 : 4);
    f->ev[3] = 1;
    f->ev[4] = (uint8_t)opcode;
    f->ev[5] = (uint8_t)(opcode >> 8);
    f->ev[6] = status;
    f->ev[7] = extra;
    f->ev_len = has_extra ? 8 : 7;
}

static rtw_err_t fake_bt_out(struct rtw_usb_dev *dev, const void *buf,
                             uint32_t len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    struct fake_bt_usb *f = dev->hcd_priv;
    const uint8_t *p = buf;
    /* USB HCI ACL bulk OUT: handle_le16 + dlen_le16 + data (no H4 prefix) */
    if (len < 4 || len > sizeof(f->acl))
        return RTW_EINVAL;
    memcpy(f->acl, p, len);
    f->acl_len = len;
    f->acl_count++;
    return RTW_OK;
}

static rtw_err_t fake_bt_ctrl(struct rtw_usb_dev *dev, uint8_t req_type,
                              uint8_t request, uint16_t value, uint16_t index,
                              void *data, uint16_t len)
{
    (void)value; (void)index;
    struct fake_bt_usb *f = dev->hcd_priv;
    const uint8_t *p = data;
    /* USB HCI commands: bmRequestType=0x20, bRequest=0, data = opcode_le16 +
     * plen + params (no H4 0x01 prefix). */
    if (req_type != 0x20 || request != 0 || len < 3)
        return RTW_EINVAL;
    f->cmd_count++;
    uint16_t opcode = (uint16_t)(p[0] | (p[1] << 8));
    if (opcode == 0xfc20) {
        if (f->frag_count >= 8)
            return RTW_ENOMEM;
        memcpy(f->frags[f->frag_count], p, len);
        f->frag_len[f->frag_count] = len;
        f->frag_count++;
        fake_bt_event(f, opcode, 0, p[3]);
    } else {
        fake_bt_event(f, opcode, 0, 0);
    }
    return RTW_OK;
}

static rtw_err_t fake_bt_intr(struct rtw_usb_dev *dev, void *buf,
                              uint32_t len, uint32_t timeout_ms,
                              uint32_t *actual)
{
    (void)timeout_ms;
    struct fake_bt_usb *f = dev->hcd_priv;
    if (f->ev_len == 0 || f->ev_len > len)
        return RTW_ETIMEDOUT;
    memcpy(buf, f->ev, f->ev_len);
    *actual = (uint32_t)f->ev_len;
    f->ev_len = 0;
    return RTW_OK;
}

static uint64_t fake_now_us(void)
{
    return 1234567;
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void test_rtl8822cu_bt(void)
{
    uint8_t fw[128];
    memset(fw, 0, sizeof(fw));
    memcpy(fw, "RTBTCore", 8);
    put_le32(&fw[16], 1);
    put_le32(&fw[20], 1);
    put_le32(&fw[24], 4 + 3 * 8 + 3 + 2 + 1);
    size_t sec = 28;
    put_le16(&fw[sec], 3);
    size_t q = sec + 4;
    fw[q + 0] = 4;
    fw[q + 1] = 2;
    put_le32(&fw[q + 4], 3);
    memcpy(&fw[q + 8], "BBB", 3);
    q += 8 + 3;
    fw[q + 0] = 4;
    fw[q + 1] = 1;
    put_le32(&fw[q + 4], 2);
    memcpy(&fw[q + 8], "AA", 2);
    q += 8 + 2;
    fw[q + 0] = 9;
    fw[q + 1] = 0;
    put_le32(&fw[q + 4], 1);
    memcpy(&fw[q + 8], "X", 1);
    q += 8 + 1;
    size_t fwlen = q;

    uint8_t *patch = NULL;
    size_t plen = 0;
    assert(rtl8822cu_bt_prepare_fw(fw, fwlen, 3, 0, &patch, &plen) == 0);
    assert(plen == 5);
    assert(memcmp(patch, "AABBB", 5) == 0);
    free(patch);
    assert(rtl8822cu_bt_prepare_fw(fw, fwlen, 0, 0, &patch, &plen) != 0);

    struct fake_bt_usb fake;
    memset(&fake, 0, sizeof(fake));
    fake.ops.bulk_out = fake_bt_out;
    fake.ops.intr_in = fake_bt_intr;
    fake.ops.control = fake_bt_ctrl;
    struct rtw_usb_dev dev;
    memset(&dev, 0, sizeof(dev));
    dev.ep_in = 0x82;
    dev.ep_out = 0x02;
    dev.ep_intr = 0x81;
    dev.hcd_priv = &fake;
    struct rtw_os_ops os;
    memset(&os, 0, sizeof(os));
    os.now_us = fake_now_us;
    struct rtl8822cu_bt_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.ep_evt = 0x81;
    cfg.ep_acl_in = 0x82;
    cfg.ep_acl_out = 0x02;
    cfg.rom_version = 3;

    struct rtl8822cu_bt bt;
    assert(rtl8822cu_bt_probe(&bt, &dev, &fake.ops, &os, &cfg) == 0);
    assert(rtl8822cu_bt_hci_ops(&bt) == &bt.hci_ops);
    assert(bt.hci_ops.priv == &bt);

    uint8_t acl[3] = { 1, 2, 3 };
    assert(bt.hci_ops.send_acl(bt.hci_ops.priv, 0x0040, acl, 3) == 0);
    assert(fake.acl_count == 1 && fake.acl_len == 7);
    assert(fake.acl[0] == 0x40 && fake.acl[1] == 0);
    assert(fake.acl[2] == 3 && fake.acl[3] == 0);
    assert(memcmp(&fake.acl[4], acl, 3) == 0);

    uint8_t resp[8];
    size_t rlen = sizeof(resp);
    assert(bt.hci_ops.send_cmd(bt.hci_ops.priv, 0x1009, NULL, 0, resp, &rlen,
                               1000) == 0);
    assert(rlen == 1 && resp[0] == 0);
    assert(fake.cmd_count == 1);

    uint8_t big[512];
    memset(big, 0, sizeof(big));
    memcpy(big, "RTBTCore", 8);
    put_le32(&big[16], 1);
    put_le32(&big[20], 1);
    put_le32(&big[24], 4 + 8 + 300);
    put_le16(&big[28], 1);
    big[32] = 4;
    big[33] = 1;
    put_le32(&big[36], 300);
    for (size_t i = 0; i < 300; i++)
        big[40 + i] = (uint8_t)i;
    size_t biglen = 40 + 300;
    fake.cmd_count = 0;
    fake.frag_count = 0;
    assert(rtl8822cu_bt_download_fw(&bt, big, biglen) == 0);
    assert(fake.cmd_count == 2 && fake.frag_count == 2);
    assert(fake.frag_len[0] == 3 + 1 + 252);
    assert(fake.frag_len[1] == 3 + 1 + 48);
    assert(fake.frags[0][3] == 0x00);
    assert(fake.frags[1][3] == 0x81);
    assert(memcmp(&fake.frags[0][4], big + 40, 252) == 0);
    assert(memcmp(&fake.frags[1][4], big + 40 + 252, 48) == 0);
}


struct fake_vendor_raw {
    struct rtl8822cu_vendor_raw_ops ops;
    bool monitor_on;
    uint8_t channel;
    uint8_t offset;
    uint8_t bw;
    uint64_t tsf;
    int tx_calls;
    int ampdu_calls;
    rtw_err_t ampdu_rc;
    uint8_t tx_frame[64];
    uint32_t tx_len;
    struct rtl8822cu_vendor_tx_params tx_params;
};

static rtw_err_t fv_set_monitor(void *adapter, bool on)
{
    struct fake_vendor_raw *f = adapter;
    f->monitor_on = on;
    return RTW_OK;
}

static rtw_err_t fv_set_channel(void *adapter, uint8_t channel, uint8_t offset,
                                uint8_t bw)
{
    struct fake_vendor_raw *f = adapter;
    f->channel = channel;
    f->offset = offset;
    f->bw = bw;
    return RTW_OK;
}

static rtw_err_t fv_get_tsf(void *adapter, uint64_t *tsf_us)
{
    struct fake_vendor_raw *f = adapter;
    *tsf_us = f->tsf;
    return RTW_OK;
}

static rtw_err_t fv_tx(void *adapter, const void *frame, uint32_t len,
                       const struct rtl8822cu_vendor_tx_params *p)
{
    struct fake_vendor_raw *f = adapter;
    f->tx_calls++;
    f->tx_len = len;
    if (len <= sizeof(f->tx_frame))
        memcpy(f->tx_frame, frame, len);
    f->tx_params = *p;
    return RTW_OK;
}

static rtw_err_t fv_tx_ampdu(void *adapter, const void *frame, uint32_t len,
                             const struct rtl8822cu_vendor_tx_params *p)
{
    struct fake_vendor_raw *f = adapter;
    f->ampdu_calls++;
    (void)frame;
    (void)len;
    (void)p;
    return f->ampdu_rc;
}

static void test_vendor_raw_bridge(void)
{
    struct fake_vendor_raw fv;
    memset(&fv, 0, sizeof(fv));
    fv.tsf = 0x123456789ULL;
    fv.ampdu_rc = RTW_ENOSYS;
    fv.ops.set_monitor = fv_set_monitor;
    fv.ops.set_channel = fv_set_channel;
    fv.ops.get_tsf = fv_get_tsf;
    fv.ops.monitor_tx = fv_tx;
    fv.ops.monitor_tx_ampdu = fv_tx_ampdu;

    assert(rtl8822cu_vendor_raw_bind(&fv, &fv.ops) == RTW_OK);
    const struct rtw_raw_ops *raw = rtl8822cu_raw_ops_get();

    assert(raw->set_monitor(NULL, true) == RTW_OK);
    assert(fv.monitor_on);
    assert(raw->set_monitor(NULL, false) == RTW_OK);
    assert(!fv.monitor_on);

    assert(raw->set_channel(NULL, 5180, 80) == RTW_OK);
    assert(fv.channel == 36 && fv.bw == 2 && fv.offset == 0);
    assert(raw->set_channel(NULL, 2437, 20) == RTW_OK);
    assert(fv.channel == 6 && fv.bw == 0);
    assert(raw->set_channel(NULL, 2484, 40) == RTW_OK);
    assert(fv.channel == 14 && fv.bw == 1);
    assert(raw->set_channel(NULL, 2437, 30) == RTW_EINVAL);
    assert(raw->set_channel(NULL, 1000, 20) == RTW_EINVAL);

    uint64_t tsf = 0;
    assert(raw->get_tsf(NULL, &tsf) == RTW_OK);
    assert(tsf == fv.tsf);

    uint8_t frame[4] = { 0x80, 0x00, 0x00, 0x00 };
    uint32_t flags = RTW_RAW_TX_BW_40 | RTW_RAW_TX_SGI | RTW_RAW_TX_LDPC |
                     (2u << RTW_RAW_TX_STBC_SHIFT) | RTW_RAW_TX_RETRY |
                     (0x1du << RTW_RAW_TX_RATE_SHIFT);
    assert(raw->tx_frame(NULL, frame, sizeof(frame), flags) == RTW_OK);
    assert(fv.tx_calls == 1 && fv.tx_len == 4);
    assert(memcmp(fv.tx_frame, frame, 4) == 0);
    assert(fv.tx_params.rate == 0x1d && fv.tx_params.bw == 1);
    assert(fv.tx_params.sgi == 1 && fv.tx_params.ldpc == 1);
    assert(fv.tx_params.stbc == 2 && fv.tx_params.retry == 1);

    assert(raw->tx_frame(NULL, frame, sizeof(frame),
                         RTW_RAW_TX_BW_MASK) == RTW_EINVAL);
    assert(raw->tx_frame(NULL, NULL, 0, 0) == RTW_EINVAL);

    assert(rtl8822cu_raw_tx_ampdu(frame, sizeof(frame), flags) == RTW_ENOSYS);
    assert(fv.ampdu_calls == 1);
    fv.ampdu_rc = RTW_OK;
    assert(rtl8822cu_raw_tx_ampdu(frame, sizeof(frame), flags) == RTW_OK);
    assert(fv.ampdu_calls == 2);

    const struct awdl_radio_ops *radio = rtl8822cu_awdl_radio_ops();
    assert(radio != NULL);
    assert(radio->set_monitor(true) == 0);
    assert(fv.monitor_on);
    assert(radio->set_channel(AWDL_CHAN_44) == 0);
    assert(fv.channel == 44 && fv.bw == 2); /* 5 GHz AWDL data channel: 80 MHz */
    assert(radio->set_channel(AWDL_CHAN_149) == 0);
    assert(fv.channel == 149 && fv.bw == 2);
    assert(radio->set_channel(AWDL_CHAN_6) == 0);
    assert(fv.channel == 6);
    assert(radio->set_channel((awdl_channel_t)3) != 0);
    tsf = 0;
    assert(radio->get_tsf(&tsf) == 0 && tsf == fv.tsf);
    fv.tx_calls = 0;
    assert(radio->tx_frame(frame, sizeof(frame)) == 0);
    assert(fv.tx_calls == 1 && fv.tx_len == 4);
    assert(fv.tx_params.bw == 0 && fv.tx_params.rate == 0);
    fv.ampdu_rc = RTW_OK;
    fv.ampdu_calls = 0;
    assert(radio->tx_ampdu != NULL);
    assert(radio->tx_ampdu(frame, sizeof(frame)) == 0);
    assert(fv.ampdu_calls == 1);

    rtl8822cu_vendor_raw_unbind();
    assert(raw->set_monitor(NULL, true) == RTW_ENOSYS);
    assert(raw->tx_frame(NULL, frame, sizeof(frame), 0) == RTW_ENOSYS);
    assert(rtl8822cu_raw_tx_ampdu(frame, sizeof(frame), flags) == RTW_ENOSYS);
    assert(radio->set_monitor(true) != 0);
    assert(radio->set_channel(AWDL_CHAN_6) != 0);
    assert(radio->get_tsf(&tsf) != 0);
    assert(radio->tx_frame(frame, sizeof(frame)) != 0);
    assert(radio->tx_ampdu(frame, sizeof(frame)) != 0);

    struct rtl8822cu_vendor_raw_ops bad;
    memset(&bad, 0, sizeof(bad));
    assert(rtl8822cu_vendor_raw_bind(&fv, &bad) == RTW_EINVAL);
    assert(rtl8822cu_vendor_raw_bind(NULL, &fv.ops) == RTW_EINVAL);
}


static void test_ba_protocol(void)
{
    uint8_t bssid[6] = { 0x00, 0x25, 0x00, 0xff, 0x94, 0x73 };
    uint8_t req[AWDL_BA_FRAME_LEN], resp[AWDL_BA_FRAME_LEN];
    uint8_t delba[AWDL_BA_DELBA_LEN];
    size_t n = awdl_ba_build_addba_request(
        req, sizeof(req), k_peer, k_self, bssid, 7, 0, 64, 10, 1, true);
    assert(n == AWDL_BA_FRAME_LEN);
    assert(req[0] == 0xd0 && req[24] == 3 && req[25] == 0 && req[26] == 7);
    struct awdl_ba_request pr;
    assert(awdl_ba_parse_addba_request(req, n, k_peer, &pr));
    assert(memcmp(pr.peer, k_self, 6) == 0);
    assert(pr.token == 7 && pr.tid == 0 && pr.window == 64);
    assert(pr.ssn == 10 && pr.immediate && pr.amsdu);

    n = awdl_ba_build_addba_response(resp, sizeof(resp), &pr, k_peer, 2,
                                     false, 0);
    assert(n == AWDL_BA_FRAME_LEN);
    struct awdl_ba_answer ans;
    assert(awdl_ba_parse_addba_answer(resp, n, k_self, &ans));
    assert(ans.token == 7 && ans.status == 0 && ans.tid == 0);
    assert(ans.window == 64 && ans.immediate && !ans.amsdu);

    n = awdl_ba_build_delba(delba, sizeof(delba), k_peer, k_self, bssid, 0,
                            true, 9);
    assert(n == AWDL_BA_DELBA_LEN);
    bool peer_was_sender = true;
    uint8_t tid = 9;
    assert(awdl_ba_parse_delba(delba, n, k_peer, &peer_was_sender, &tid));
    assert(peer_was_sender && tid == 0);

    uint8_t plain[64];
    memcpy(plain, "\x08\x00\x00\x00", 4);
    memcpy(&plain[4], k_peer, 6);
    memcpy(&plain[10], k_self, 6);
    memcpy(&plain[16], bssid, 6);
    for (int i = 24; i < 64; i++)
        plain[i] = (uint8_t)i;
    uint8_t qos[80];
    n = awdl_ba_build_qos_data(plain, 64, 0, 0x123, qos, sizeof(qos));
    assert(n == 66 && qos[0] == 0x88);
    assert((uint16_t)(qos[22] | (qos[23] << 8)) == (0x123 << 4));
    assert(qos[24] == 0 && qos[25] == 0);
    assert(memcmp(&qos[26], &plain[24], 40) == 0);

    uint8_t amsdu[256];
    n = awdl_ba_build_amsdu(plain, 64, plain, 64, 0, 0x123, amsdu,
                            sizeof(amsdu));
    assert(n > 26 && amsdu[0] == 0x88 && amsdu[24] == 0x80);

    struct awdl_ba_tx tx;
    awdl_ba_tx_init(&tx, k_self, k_peer, bssid);
    awdl_ba_tx_start(&tx, 1000);
    assert(tx.state == AWDL_BA_ASKING);
    n = awdl_ba_tx_build_request(&tx, req, sizeof(req), 1000);
    assert(n == AWDL_BA_FRAME_LEN && tx.asks == 1 && tx.token != 0);
    assert(awdl_ba_tx_build_request(&tx, req, sizeof(req), 2000) == 0);
    assert(awdl_ba_tx_build_request(&tx, req, sizeof(req), 101000) ==
           AWDL_BA_FRAME_LEN);
    /* Build an answer matching the current token. */
    struct awdl_ba_request pr2;
    assert(awdl_ba_parse_addba_request(req, AWDL_BA_FRAME_LEN, k_peer, &pr2));
    assert(pr2.token == tx.token);
    n = awdl_ba_build_addba_response(resp, sizeof(resp), &pr2, k_peer, 2,
                                     false, 0);
    assert(awdl_ba_tx_on_answer(&tx, resp, n, 102000));
    assert(tx.state == AWDL_BA_SETUP_PENDING);
    assert(awdl_ba_tx_confirm_setup(&tx, 103000));
    assert(awdl_ba_tx_active(&tx) && tx.next_seq == tx.start_seq);
    uint16_t seq0 = tx.next_seq;
    assert(awdl_ba_tx_prepare_qos(&tx, plain, 64, qos, sizeof(qos)));
    assert(!awdl_ba_tx_prepare_qos(&tx, plain, 64, qos, sizeof(qos)));
    assert(awdl_ba_tx_confirm_submission(&tx, true, 104000));
    assert(tx.next_seq == (uint16_t)((seq0 + 1) & 0x0fff));

    assert(awdl_ba_tx_request_delba(&tx, 105000));
    n = awdl_ba_tx_build_delba(&tx, delba, sizeof(delba));
    assert(n == AWDL_BA_DELBA_LEN);
    assert(awdl_ba_tx_confirm_delba(&tx, true));
    assert(!tx.delba_pending);
}

static int g_rx_count;
static char g_rx_payloads[4][32];

static void test_rx_cb(const void *frame, uint32_t len, int8_t rssi)
{
    (void)rssi;
    struct awdl_frame_info info;
    if (awdl_frame_parse(frame, len, &info) && info.is_data &&
        g_rx_count < 4) {
        size_t n = info.payload_len < 31 ? info.payload_len : 31;
        memcpy(g_rx_payloads[g_rx_count], info.payload, n);
        g_rx_payloads[g_rx_count][n] = 0;
        g_rx_count++;
    }
}

static void test_awdl_aggregation(void)
{
    struct sim_radio radio;
    sim_radio_init(&radio, 10000);
    assert(awdl_init(&radio.ops, NULL) == 0);
    assert(awdl_set_local_addr(k_self) == 0);
    assert(awdl_start() == 0);
    assert(awdl_poll() == 0);
    assert(radio.tx_count == 0);

    const char *msg = "data";
    for (int i = 0; i < 6; i++)
        assert(awdl_send_data(k_peer, msg, 4) == 0);
    assert(radio.tx_count == 6);
    assert(awdl_poll() == 0);
    assert(radio.tx_count == 7);
    uint32_t flen = 0;
    const uint8_t *f = sim_radio_last_tx(&radio, &flen);
    assert(flen == AWDL_BA_FRAME_LEN && f[24] == 3 && f[25] == 0);

    uint8_t bssid[6] = { 0x00, 0x25, 0x00, 0xff, 0x94, 0x73 };
    struct awdl_ba_request addba;
    assert(awdl_ba_parse_addba_request(f, flen, k_peer, &addba));
    uint8_t resp[AWDL_BA_FRAME_LEN];
    size_t rn = awdl_ba_build_addba_response(resp, sizeof(resp), &addba,
                                             k_peer, 2, false, 0);
    assert(rn == AWDL_BA_FRAME_LEN);
    assert(awdl_on_rx_frame(resp, (uint32_t)rn, -40) == 0);
    struct awdl_tx_stats st;
    awdl_get_tx_stats(&st);
    assert(st.addba_active == 1);

    for (int i = 0; i < 2; i++)
        assert(awdl_send_data(k_peer, msg, 4) == 0);
    assert(radio.ampdu_count == 0);
    assert(awdl_poll() == 0);
    assert(radio.ampdu_count == 1);
    struct awdl_mpdu mp[8];
    int mn = awdl_ampdu_unpack(radio.last_ampdu, radio.last_ampdu_len, mp, 8);
    assert(mn == 2);
    for (int i = 0; i < mn; i++) {
        assert(mp[i].len > 34 && mp[i].data[0] == 0x88);
        uint16_t seq = (uint16_t)((mp[i].data[22] | (mp[i].data[23] << 8)) >> 4);
        assert(seq == (uint16_t)(i));
    }
    awdl_get_tx_stats(&st);
    assert(st.ampdu_submitted == 1 && st.ampdu_frames == 2);

    /* RX Block Ack request + out-of-order A-MPDU/QoS reorder. */
    struct awdl_peer_ops pops = { .on_frame = test_rx_cb };
    assert(awdl_set_peer_ops(&pops) == 0);
    uint8_t rxreq[AWDL_BA_FRAME_LEN];
    rn = awdl_ba_build_addba_request(rxreq, sizeof(rxreq), k_self, k_peer,
                                     bssid, 9, 0, 64, 100, 3, false);
    assert(awdl_on_rx_frame(rxreq, (uint32_t)rn, -40) == 0);
    uint8_t plain[128], qos0[140], qos1[140];
    const char *p0 = "first", *p1 = "second";
    size_t pl0 = awdl_frame_build_data(plain, sizeof(plain), k_peer, k_self,
                                       bssid, p0, 5);
    size_t q0 = awdl_ba_build_qos_data(plain, pl0, 0, 101, qos0, sizeof(qos0));
    size_t pl1 = awdl_frame_build_data(plain, sizeof(plain), k_peer, k_self,
                                       bssid, p1, 6);
    size_t q1 = awdl_ba_build_qos_data(plain, pl1, 0, 100, qos1, sizeof(qos1));
    g_rx_count = 0;
    memset(g_rx_payloads, 0, sizeof(g_rx_payloads));
    assert(awdl_on_rx_frame(qos0, (uint32_t)q0, -40) == 0);
    assert(g_rx_count == 0);
    assert(awdl_on_rx_frame(qos1, (uint32_t)q1, -40) == 0);
    assert(g_rx_count == 2);
    assert(strcmp(g_rx_payloads[0], p1) == 0);
    assert(strcmp(g_rx_payloads[1], p0) == 0);
    assert(awdl_stop() == 0);
}


struct fake_opendrop_tx {
    struct opendrop_transport_ops ops;
    uint8_t log[16384];
    size_t len;
    int connects;
    int closes;
    int recv_calls;
};

static int fake_tx_connect(void *priv, const uint8_t peer[6], uint16_t port)
{
    (void)peer;
    (void)port;
    struct fake_opendrop_tx *f = priv;
    f->connects++;
    return 0;
}

static int fake_tx_send(void *priv, const void *data, size_t len)
{
    struct fake_opendrop_tx *f = priv;
    if (f->len + len > sizeof(f->log))
        return -1;
    memcpy(f->log + f->len, data, len);
    f->len += len;
    return 0;
}

static int fake_tx_recv(void *priv, void *buf, size_t cap, size_t *out_len)
{
    struct fake_opendrop_tx *f = priv;
    (void)cap;
    f->recv_calls++;
    const char *r = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    size_t n = strlen(r);
    memcpy(buf, r, n);
    *out_len = n;
    return 0;
}

static void fake_tx_close(void *priv)
{
    struct fake_opendrop_tx *f = priv;
    f->closes++;
}

static void test_archive_and_sender(void)
{
    uint8_t *cpio = NULL, *dv = NULL, *back = NULL;
    size_t clen = 0, dlen = 0, blen = 0;
    const char *text = "hello air drop";
    assert(airdrop_archive_build_cpio("note.txt", text, strlen(text), &cpio,
                                      &clen) == 0);
    assert(clen % 512 == 0 && memcmp(cpio, "070707", 6) == 0);
    assert(airdrop_archive_dvzip_encode(cpio, clen, &dv, &dlen) == 0);
    assert(dlen > 4);
    assert(airdrop_archive_dvzip_decode(dv, dlen, &back, &blen) == 0);
    assert(blen == clen && memcmp(back, cpio, clen) == 0);
    free(back);
    back = NULL;
    assert(airdrop_archive_dvzip_decode(cpio, clen, &back, &blen) == 0);
    assert(blen == clen && memcmp(back, cpio, clen) == 0);
    free(back);
    free(dv);
    free(cpio);

    struct fake_opendrop_tx ft;
    memset(&ft, 0, sizeof(ft));
    ft.ops.priv = &ft;
    ft.ops.connect = fake_tx_connect;
    ft.ops.send = fake_tx_send;
    ft.ops.recv = fake_tx_recv;
    ft.ops.close = fake_tx_close;

    char dir[] = "/tmp/airdrop-send-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);
    struct opendrop_config ocfg = {
        .device_name = "D1s",
        .save_dir = dir,
        .max_file_mb = 1,
    };
    assert(opendrop_init(&ocfg, NULL) == 0);
    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    assert(opendrop_client_send_file(k_peer, 8771, "PC", "note.txt", text,
                                     strlen(text), &ft.ops, &res) == 0);
    assert(res == OPENDROP_SEND_OK);
    assert(ft.connects == 2 && ft.closes == 2 && ft.recv_calls == 3);
    assert(ft.len > 200);

    const char *ask = memmem(ft.log, ft.len, "POST /Ask HTTP/1.1", 18);
    assert(ask != NULL);
    const char *upload = memmem(ft.log, ft.len, "POST /Upload HTTP/1.1", 21);
    assert(upload != NULL && upload > ask);
    assert(memmem(ft.log, ft.len, "bplist00", 8) != NULL);
    assert(memmem(ft.log, ft.len, "application/x-dvzip", 19) != NULL);
    assert(memmem(ft.log, ft.len, "Transfer-Encoding: chunked", 26) != NULL);

    size_t upload_off = (size_t)(upload - (char *)ft.log);
    uint8_t resp[4096];
    size_t rlen = 0;
    assert(opendrop_handle_http(ft.log + upload_off, ft.len - upload_off,
                                resp, sizeof(resp), &rlen) == 0);
    assert(strncmp((char *)resp, "HTTP/1.1 200", 12) == 0);
    char path[512];
    snprintf(path, sizeof(path), "%s/note.txt", dir);
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    char got[64] = { 0 };
    size_t gn = fread(got, 1, sizeof(got) - 1, fp);
    fclose(fp);
    assert(gn == strlen(text) && memcmp(got, text, gn) == 0);

    memset(&ft, 0, sizeof(ft));
    ft.log[0] = 0;
    ft.ops.priv = &ft;
    ft.ops.connect = fake_tx_connect;
    ft.ops.send = fake_tx_send;
    ft.ops.recv = fake_tx_recv;
    ft.ops.close = fake_tx_close;
    struct airdrop_config acfg = {
        .device_name = "D1s",
        .save_dir = dir,
        .max_file_mb = 1,
    };
    assert(airdrop_set_transport(&ft.ops) == 0);
    assert(airdrop_init(&acfg) == 0);
    assert(airdrop_send_file(k_peer, 8771, "note.txt", text, strlen(text)) == 0);
    struct airdrop_stats ast;
    airdrop_get_stats(&ast);
    assert(ast.transfers_sent == 1 && ast.bytes_sent == strlen(text));

    char path2[512];
    snprintf(path2, sizeof(path2), "%s/send-me.txt", dir);
    FILE *pf = fopen(path2, "wb");
    assert(pf != NULL);
    assert(fwrite("stream path", 1, 11, pf) == 11);
    fclose(pf);
    memset(&ft, 0, sizeof(ft));
    ft.ops.priv = &ft;
    ft.ops.connect = fake_tx_connect;
    ft.ops.send = fake_tx_send;
    ft.ops.recv = fake_tx_recv;
    ft.ops.close = fake_tx_close;
    assert(airdrop_set_transport(&ft.ops) == 0);
    assert(airdrop_send_file_path(k_peer, 8771, "send-me.txt", path2, 11) == 0);
    airdrop_get_stats(&ast);
    assert(ast.transfers_sent == 2 && ast.bytes_sent == strlen(text) + 11);
}

static int loop_resolve(void *ctx, const uint8_t peer[6], uint16_t port,
                        struct sockaddr_storage *addr, socklen_t *len)
{
    (void)peer;
    (void)port;
    uint16_t *p = ctx;
    struct sockaddr_in *sa = (struct sockaddr_in *)addr;
    memset(addr, 0, sizeof(*addr));
    sa->sin_family = AF_INET;
    sa->sin_port = htons(*p);
    sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    *len = sizeof(*sa);
    return 0;
}

static int srv_read_until(int fd, char *buf, size_t cap, size_t *len,
                          const char *needle)
{
    size_t nl = strlen(needle);
    while (*len < cap) {
        ssize_t n = recv(fd, buf + *len, cap - *len, 0);
        if (n <= 0)
            return -1;
        *len += (size_t)n;
        if (memmem(buf, *len, needle, nl) != NULL)
            return 0;
    }
    return -1;
}

static int srv_handle_discover(int cfd)
{
    char buf[4096];
    size_t len = 0;
    if (srv_read_until(cfd, buf, sizeof(buf), &len, "\r\n\r\n") != 0)
        return -1;
    char *cl = memmem(buf, len, "Content-Length:", 15);
    if (!cl)
        return -1;
    size_t body = (size_t)strtoull(cl + 15, NULL, 10);
    char *he = memmem(buf, len, "\r\n\r\n", 4);
    size_t hdr = (size_t)(he - buf) + 4;
    while (len < hdr + body) {
        ssize_t n = recv(cfd, buf + len, sizeof(buf) - len, 0);
        if (n <= 0)
            return -1;
        len += (size_t)n;
    }
    const char *ok = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    if (send(cfd, ok, strlen(ok), 0) < 0)
        return -1;
    close(cfd);
    return 0;
}

static int srv_handle(int cfd)
{
    char buf[32768];
    size_t len = 0;
    if (srv_read_until(cfd, buf, sizeof(buf), &len, "\r\n\r\n") != 0)
        return -1;
    char *cl = memmem(buf, len, "Content-Length:", 15);
    if (!cl)
        return -1;
    size_t body = (size_t)strtoull(cl + 15, NULL, 10);
    char *he = memmem(buf, len, "\r\n\r\n", 4);
    size_t hdr = (size_t)(he - buf) + 4;
    while (len < hdr + body) {
        ssize_t n = recv(cfd, buf + len, sizeof(buf) - len, 0);
        if (n <= 0)
            return -1;
        len += (size_t)n;
    }
    const char *ok = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    if (send(cfd, ok, strlen(ok), 0) < 0)
        return -1;
    len = 0;
    memset(buf, 0, sizeof(buf));
    while (len < sizeof(buf)) {
        ssize_t n = recv(cfd, buf + len, sizeof(buf) - len, 0);
        if (n <= 0)
            return -1;
        len += (size_t)n;
        if (memmem(buf, len, "\r\n0\r\n\r\n", 7) != NULL ||
            (len >= 5 && memcmp(buf + len - 5, "0\r\n\r\n", 5) == 0))
            break;
    }
    if (send(cfd, ok, strlen(ok), 0) < 0)
        return -1;
    close(cfd);
    return 0;
}

static void test_tls_transport_plain(void)
{
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    socklen_t sl = sizeof(sa);
    assert(getsockname(lfd, (struct sockaddr *)&sa, &sl) == 0);
    uint16_t port = ntohs(sa.sin_port);
    assert(listen(lfd, 1) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        int rc = 0;
        for (int k = 0; k < 2 && rc == 0; k++) {
            int c = accept(lfd, NULL, NULL);
            if (c < 0)
                rc = -1;
            else
                rc = k == 0 ? srv_handle_discover(c) : srv_handle(c);
        }
        close(lfd);
        _exit(rc == 0 ? 0 : 1);
    }
    close(lfd);
    struct opendrop_tls_transport tt;
    struct opendrop_tls_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable_tls = false;
    cfg.resolve = loop_resolve;
    cfg.resolve_ctx = &port;
    assert(opendrop_tls_transport_init(&tt, &cfg) == 0);
    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    const char *msg = "tcp transport";
    assert(opendrop_client_send_file(k_peer, 8771, "PC", "tcp.txt", msg,
                                     strlen(msg), &tt.ops, &res) == 0);
    assert(res == OPENDROP_SEND_OK);
    opendrop_tls_transport_deinit(&tt);
    int st = 0;
    assert(waitpid(pid, &st, 0) == pid);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

static struct webui_peer g_web_peer;
static uint8_t g_web_addr[6];
static char g_web_name[64];
static uint8_t g_web_data[64];
static size_t g_web_len;
static int g_web_path_calls;
static uint64_t g_web_path_size;
static int g_web_path_ok;

static int web_get_peers(struct webui_peer *out, int max)
{
    if (max < 1)
        return 0;
    out[0] = g_web_peer;
    return 1;
}

static int web_on_send(const uint8_t peer[6], const char *name,
                       const void *data, size_t len)
{
    memcpy(g_web_addr, peer, 6);
    snprintf(g_web_name, sizeof(g_web_name), "%s", name);
    if (len > sizeof(g_web_data))
        return -1;
    memcpy(g_web_data, data, len);
    g_web_len = len;
    return 0;
}

static int web_on_send_path(const uint8_t peer[6], const char *name,
                            const char *path, uint64_t size)
{
    (void)peer;
    (void)name;
    g_web_path_calls++;
    g_web_path_size = size;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    int ok = size == 300000;
    for (uint64_t i = 0; i < size; i++) {
        int c = fgetc(f);
        if (c != (int)(i & 0xff)) {
            ok = 0;
            break;
        }
    }
    fclose(f);
    g_web_path_ok = ok;
    return ok ? 0 : -1;
}

static void test_webui(void)
{
    memset(&g_web_peer, 0, sizeof(g_web_peer));
    memcpy(g_web_peer.addr, k_peer, 6);
    snprintf(g_web_peer.name, sizeof(g_web_peer.name), "Phone");
    g_web_peer.port = 8771;
    g_web_peer.rssi = -40;
    struct webui_callbacks cb = {
        .get_peers = web_get_peers,
        .on_send = web_on_send,
        .on_send_path = web_on_send_path,
    };
    assert(webui_init(&cb) == 0);
    uint8_t resp[8192];
    size_t rlen = 0;
    const char *req1 = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
    assert(webui_handle_http(req1, strlen(req1), resp, sizeof(resp),
                             &rlen) == 0);
    assert(strncmp((char *)resp, "HTTP/1.1 200", 12) == 0);
    assert(memmem(resp, rlen, "D1s AirDrop", 11) != NULL);
    const char *req2 = "GET /api/peers HTTP/1.1\r\nHost: x\r\n\r\n";
    assert(webui_handle_http(req2, strlen(req2), resp, sizeof(resp),
                             &rlen) == 0);
    assert(strncmp((char *)resp, "HTTP/1.1 200", 12) == 0);
    assert(memmem(resp, rlen, "02:00:00:00:00:02", 17) != NULL);
    assert(memmem(resp, rlen, "Phone", 5) != NULL);

    const char *head = "POST /api/send?peer=02:00:00:00:00:02&name=my%20file.txt HTTP/1.1\r\nHost: x\r\n\r\n";
    char req3[512];
    memcpy(req3, head, strlen(head));
    memcpy(req3 + strlen(head), "abc", 3);
    g_web_len = 0;
    assert(webui_handle_http(req3, strlen(head) + 3, resp, sizeof(resp),
                             &rlen) == 0);
    assert(strncmp((char *)resp, "HTTP/1.1 200", 12) == 0);
    assert(memcmp(g_web_addr, k_peer, 6) == 0);
    assert(strcmp(g_web_name, "my file.txt") == 0);
    assert(g_web_len == 3 && memcmp(g_web_data, "abc", 3) == 0);

    const char *bad = "POST /api/send?peer=zz&name=x HTTP/1.1\r\nHost: x\r\n\r\nabc";
    assert(webui_handle_http(bad, strlen(bad), resp, sizeof(resp), &rlen) == 0);
    assert(strncmp((char *)resp, "HTTP/1.1 400", 12) == 0);

    struct webui_server srv;
    assert(webui_server_start(&srv, 0) == 0);
    uint16_t port = webui_server_port(&srv);
    assert(port != 0);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    const char *get = "GET /api/peers HTTP/1.1\r\nHost: x\r\n\r\n";
    assert(send(fd, get, strlen(get), 0) == (ssize_t)strlen(get));
    assert(webui_server_poll(&srv) == 0);
    char buf[1024] = { 0 };
    ssize_t got = recv(fd, buf, sizeof(buf) - 1, 0);
    assert(got > 0 && strstr(buf, "02:00:00:00:00:02") != NULL);
    close(fd);
    webui_server_stop(&srv);

    /* Large body streams through a temp file to on_send_path. */
    struct webui_server srv2;
    assert(webui_server_start(&srv2, 0) == 0);
    uint16_t port2 = webui_server_port(&srv2);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        int c = socket(AF_INET, SOCK_STREAM, 0);
        if (c < 0)
            _exit(1);
        struct sockaddr_in x;
        memset(&x, 0, sizeof(x));
        x.sin_family = AF_INET;
        x.sin_port = htons(port2);
        x.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(c, (struct sockaddr *)&x, sizeof(x)) != 0)
            _exit(1);
        const char *h = "POST /api/send?peer=02:00:00:00:00:02&name=big.bin HTTP/1.1\r\nHost: x\r\nContent-Length: 300000\r\n\r\n";
        if (send(c, h, strlen(h), 0) != (ssize_t)strlen(h))
            _exit(1);
        uint8_t *chunk = malloc(300000);
        if (!chunk)
            _exit(1);
        for (int i = 0; i < 300000; i++)
            chunk[i] = (uint8_t)(i & 0xff);
        size_t off = 0;
        while (off < 300000) {
            ssize_t n = send(c, chunk + off, 300000 - off, 0);
            if (n <= 0)
                _exit(1);
            off += (size_t)n;
        }
        free(chunk);
        char rb[512];
        ssize_t n = recv(c, rb, sizeof(rb) - 1, 0);
        int ok = n > 0 && memmem(rb, (size_t)n, "200 OK", 6) != NULL;
        close(c);
        _exit(ok ? 0 : 1);
    }
    g_web_path_calls = 0;
    g_web_path_size = 0;
    g_web_path_ok = 0;
    for (int i = 0; i < 2000 && g_web_path_calls == 0; i++) {
        (void)webui_server_poll(&srv2);
        usleep(1000);
    }
    int st2 = 0;
    assert(waitpid(pid, &st2, 0) == pid);
    assert(WIFEXITED(st2) && WEXITSTATUS(st2) == 0);
    assert(g_web_path_calls == 1 && g_web_path_size == 300000);
    assert(g_web_path_ok);
    webui_server_stop(&srv2);
}


static void test_airdrop_server_loopback(void)
{
    char dir[] = "/tmp/airdrop-srv-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    struct storage_config scfg = { .mount_point = dir };
    assert(storage_init(&scfg) == 0);
    struct opendrop_config ocfg = {
        .device_name = "D1s",
        .save_dir = dir,
        .max_file_mb = 1,
    };
    assert(opendrop_init(&ocfg, NULL) == 0);
    struct opendrop_server srv;
    struct opendrop_server_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = 0;
    cfg.enable_tls = false;
    assert(opendrop_server_start(&srv, &cfg) == 0);
    uint16_t port = opendrop_server_port(&srv);
    assert(port != 0);
    /* Cross both the HTTP read and inflate output boundaries, even compressed. */
    uint8_t payload[65537];
    uint32_t seed = 1;
    for (size_t i = 0; i < sizeof(payload); ++i) {
        seed = seed * 1664525u + 1013904223u;
        payload[i] = (uint8_t)(seed >> 24);
    }
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        struct opendrop_tls_transport tt;
        struct opendrop_tls_config tcfg;
        memset(&tcfg, 0, sizeof(tcfg));
        tcfg.enable_tls = false;
        tcfg.resolve = loop_resolve;
        tcfg.resolve_ctx = &port;
        if (opendrop_tls_transport_init(&tt, &tcfg) != 0)
            _exit(1);
        enum opendrop_send_result res = OPENDROP_SEND_FAILED;
        int rc = opendrop_client_send_file(k_peer, 8771, "PC", "from-pc.txt",
                                           payload, sizeof(payload), &tt.ops,
                                           &res);
        opendrop_tls_transport_deinit(&tt);
        _exit(rc == 0 && res == OPENDROP_SEND_OK ? 0 : 1);
    }
    int st = 0;
    for (int i = 0; i < 2000; i++) {
        (void)opendrop_server_poll(&srv);
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid)
            break;
        usleep(1000);
    }
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    char path[512];
    snprintf(path, sizeof(path), "%s/from-pc.txt", dir);
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    uint8_t got[sizeof(payload) + 1];
    size_t n = fread(got, 1, sizeof(got), f);
    fclose(f);
    assert(n == sizeof(payload) && memcmp(got, payload, n) == 0);
    opendrop_server_stop(&srv);
}

int main(void)
{
    test_storage_and_crypto();
    test_awdl_frame();
    test_window();
    test_awdl_state();
    test_mdns();
    test_opendrop();
    test_ba_ampdu();
    test_rx_reorder();
    test_bt_ble();
    test_ba_protocol();
    test_awdl_aggregation();
    test_archive_and_sender();
    test_tls_transport_plain();
    test_airdrop_server_loopback();
    test_webui();
    test_rtl8822cu_bt();
    test_vendor_raw_bridge();
    test_airdrop_bt_cycle();
    test_airdrop_lifecycle();
    puts("airdrop host tests: ok");
    return 0;
}
