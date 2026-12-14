#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "airdrop.h"
#include "airdrop_ble.h"
#include "bt_ble.h"
#include "airdrop_crypto.h"
#include "airdrop_mdns.h"
#include "awdl.h"
#include "awdl_ba.h"
#include "awdl_frame.h"
#include "awdl_window.h"
#include "opendrop.h"
#include "sim_radio.h"
#include "sim_hci.h"
#include "rtl8822cu_bt.h"
#include "storage.h"
#include "ui.h"
#include "wifi_mgmt.h"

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

    FILE *f = fopen("/tmp/airdrop-test-file", "rb");
    (void)f;
    char path[512];
    snprintf(path, sizeof(path), "%s/a.txt", dir);
    f = fopen(path, "rb");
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

    sim_hci_advance(&hci, 1001);
    assert(airdrop_poll() == 0);
    assert(airdrop_ble_phase() == AIRDROP_BLE_WATCHING);
    assert(radio.tx_count >= 1);
    assert(hci.adv_enable == 0);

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
    if (len < 1)
        return RTW_EINVAL;
    if (p[0] == 0x02) {
        if (len > sizeof(f->acl))
            return RTW_EINVAL;
        memcpy(f->acl, p, len);
        f->acl_len = len;
        f->acl_count++;
        return RTW_OK;
    }
    if (p[0] != 0x01 || len < 4)
        return RTW_EINVAL;
    f->cmd_count++;
    uint16_t opcode = (uint16_t)(p[1] | (p[2] << 8));
    if (opcode == 0xfc20) {
        if (f->frag_count >= 8)
            return RTW_ENOMEM;
        memcpy(f->frags[f->frag_count], p, len);
        f->frag_len[f->frag_count] = len;
        f->frag_count++;
        fake_bt_event(f, opcode, 0, p[4]);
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
    assert(fake.acl_count == 1 && fake.acl_len == 8);
    assert(fake.acl[0] == 0x02 && fake.acl[1] == 0x40 && fake.acl[2] == 0);
    assert(fake.acl[3] == 3 && fake.acl[4] == 0);
    assert(memcmp(&fake.acl[5], acl, 3) == 0);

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
    assert(fake.frag_len[0] == 1 + 252 + 4);
    assert(fake.frag_len[1] == 1 + 48 + 4);
    assert(fake.frags[0][4] == 1);
    assert(fake.frags[1][4] == 0x82);
    assert(memcmp(&fake.frags[0][5], big + 40, 252) == 0);
    assert(memcmp(&fake.frags[1][5], big + 40 + 252, 48) == 0);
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
    assert(fv.channel == 44 && fv.bw == 0);
    assert(radio->set_channel(AWDL_CHAN_149) == 0);
    assert(fv.channel == 149);
    assert(radio->set_channel(AWDL_CHAN_6) == 0);
    assert(fv.channel == 6);
    assert(radio->set_channel((awdl_channel_t)3) != 0);
    tsf = 0;
    assert(radio->get_tsf(&tsf) == 0 && tsf == fv.tsf);
    fv.tx_calls = 0;
    assert(radio->tx_frame(frame, sizeof(frame)) == 0);
    assert(fv.tx_calls == 1 && fv.tx_len == 4);
    assert(fv.tx_params.bw == 0 && fv.tx_params.rate == 0);

    rtl8822cu_vendor_raw_unbind();
    assert(raw->set_monitor(NULL, true) == RTW_ENOSYS);
    assert(raw->tx_frame(NULL, frame, sizeof(frame), 0) == RTW_ENOSYS);
    assert(rtl8822cu_raw_tx_ampdu(frame, sizeof(frame), flags) == RTW_ENOSYS);
    assert(radio->set_monitor(true) != 0);
    assert(radio->set_channel(AWDL_CHAN_6) != 0);
    assert(radio->get_tsf(&tsf) != 0);
    assert(radio->tx_frame(frame, sizeof(frame)) != 0);

    struct rtl8822cu_vendor_raw_ops bad;
    memset(&bad, 0, sizeof(bad));
    assert(rtl8822cu_vendor_raw_bind(&fv, &bad) == RTW_EINVAL);
    assert(rtl8822cu_vendor_raw_bind(NULL, &fv.ops) == RTW_EINVAL);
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
    test_bt_ble();
    test_rtl8822cu_bt();
    test_vendor_raw_bridge();
    test_airdrop_bt_cycle();
    test_airdrop_lifecycle();
    puts("airdrop host tests: ok");
    return 0;
}
