/*
 * AWDL action/data frame codec.
 * Wire layout informed by ESP32Drop (0BSD), Copyright (c) 2025 the ESP32Drop authors.
 */
#include "awdl_frame.h"
#include "awdl_window.h"

#include <string.h>

static const uint8_t k_bssid[6] = AWDL_BSSID_BYTES;
static const uint8_t k_vendor[4] = AWDL_APPLE_VENDOR_BYTES;

static uint16_t get16le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_tlv(uint8_t *b, size_t *p, uint8_t tag, uint16_t len)
{
    b[(*p)++] = tag;
    put16le(&b[*p], len);
    *p += 2;
}

static size_t instance_len(const char **name)
{
    const char *s = *name;
    if (!s || !*s) {
        s = "D1s-AirDrop";
        *name = s;
    }
    size_t n = strlen(s);
    if (n > 16)
        n = 16;
    return n;
}

size_t awdl_frame_build_mif(uint8_t *buf, size_t cap,
                            const struct awdl_mif_params *params)
{
    if (!buf || !params || !params->src || cap < AWDL_FRAME_MAX)
        return 0;

    const uint8_t *master = params->master ? params->master : params->src;
    const char *inst = params->instance;
    size_t ilen = instance_len(&inst);
    uint8_t channel = params->channel ? params->channel : AWDL_PROBE_CHANNEL;
    uint32_t metric = params->metric ? params->metric : 60;
    uint32_t counter = params->counter;
    size_t p = 0;

    buf[p++] = 0xd0;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    memset(&buf[p], 0xff, 6);
    p += 6;
    memcpy(&buf[p], params->src, 6);
    p += 6;
    memcpy(&buf[p], k_bssid, 6);
    p += 6;
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    memcpy(&buf[p], k_vendor, 4);
    p += 4;
    buf[p++] = 0x08;
    buf[p++] = 0x10;
    buf[p++] = AWDL_SUBTYPE_MIF;
    buf[p++] = 0x00;
    put32le(&buf[p], params->tsf_us);
    p += 4;
    put32le(&buf[p], params->tsf_us);
    p += 4;

    size_t sync_off = p;
    put_tlv(buf, &p, AWDL_TLV_SYNC_PARAMS, 73);
    buf[p++] = channel;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = AWDL_PROBE_CHANNEL;
    buf[p++] = 0x00;
    put16le(&buf[p], 16);
    p += 2;
    put16le(&buf[p], 110);
    p += 2;
    put16le(&buf[p], 0x1800);
    p += 2;
    put16le(&buf[p], 16);
    p += 2;
    put16le(&buf[p], 16);
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = 0x03;
    buf[p++] = 0x03;
    buf[p++] = 0x03;
    buf[p++] = 0x03;
    memcpy(&buf[p], master, 6);
    p += 6;
    buf[p++] = 0x04;
    buf[p++] = 0x00;
    put16le(&buf[p], params->aw_seq);
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = 0x0f;
    buf[p++] = 0x03;
    buf[p++] = 0x00;
    buf[p++] = 0x03;
    buf[p++] = 0xff;
    buf[p++] = 0xff;
    for (int i = 0; i < 16; i++) {
        buf[p++] = channel;
        buf[p++] = 0x51;
    }
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_ELECTION_PARAMS, 21);
    buf[p++] = 0x00;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = 0x01;
    buf[p++] = 0x00;
    memcpy(&buf[p], master, 6);
    p += 6;
    put32le(&buf[p], metric);
    p += 4;
    buf[p++] = 0x3c;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_CHAN_SEQ, 41);
    buf[p++] = 0x0f;
    buf[p++] = 0x03;
    buf[p++] = 0x00;
    buf[p++] = 0x03;
    buf[p++] = 0xff;
    buf[p++] = 0xff;
    for (int i = 0; i < 16; i++) {
        buf[p++] = channel;
        buf[p++] = 0x51;
    }
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_ELECTION_V2, 40);
    memcpy(&buf[p], master, 6);
    p += 6;
    memcpy(&buf[p], master, 6);
    p += 6;
    put32le(&buf[p], counter);
    p += 4;
    put32le(&buf[p], 1);
    p += 4;
    put32le(&buf[p], metric);
    p += 4;
    buf[p++] = 0x3c;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    memset(&buf[p], 0, 4);
    p += 4;
    memset(&buf[p], 0, 4);
    p += 4;
    memset(&buf[p], 0, 4);
    p += 4;

    put_tlv(buf, &p, AWDL_TLV_SERVICE_PARAMS, 9);
    memset(&buf[p], 0, 9);
    p += 9;

    put_tlv(buf, &p, AWDL_TLV_SERVICE_RESPONSE, (uint16_t)(12 + ilen));
    put16le(&buf[p], 3);
    p += 2;
    buf[p++] = 0xc0;
    buf[p++] = 0x07;
    buf[p++] = 0x0c;
    put16le(&buf[p], (uint16_t)(3 + ilen));
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = (uint8_t)ilen;
    memcpy(&buf[p], inst, ilen);
    p += ilen;
    buf[p++] = 0xc0;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_SERVICE_RESPONSE, (uint16_t)(19 + 2 * ilen));
    put16le(&buf[p], (uint16_t)(4 + ilen));
    p += 2;
    buf[p++] = (uint8_t)ilen;
    memcpy(&buf[p], inst, ilen);
    p += ilen;
    buf[p++] = 0xc0;
    buf[p++] = 0x07;
    buf[p++] = 0x21;
    put16le(&buf[p], (uint16_t)(9 + ilen));
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = 8770 >> 8; /* SRV port is big-endian on the wire */
    buf[p++] = 8770 & 0xff;
    buf[p++] = (uint8_t)ilen;
    memcpy(&buf[p], inst, ilen);
    p += ilen;
    buf[p++] = 0xc0;
    buf[p++] = 0x0c;

    put_tlv(buf, &p, AWDL_TLV_SERVICE_RESPONSE, (uint16_t)(21 + ilen));
    put16le(&buf[p], (uint16_t)(4 + ilen));
    p += 2;
    buf[p++] = (uint8_t)ilen;
    memcpy(&buf[p], inst, ilen);
    p += ilen;
    buf[p++] = 0xc0;
    buf[p++] = 0x07;
    buf[p++] = 0x10;
    put16le(&buf[p], 11);
    p += 2;
    put16le(&buf[p], 0);
    p += 2;
    buf[p++] = 10;
    memcpy(&buf[p], "flags=1019", 10);
    p += 10;

    put_tlv(buf, &p, AWDL_TLV_HT_CAPABILITIES, 8);
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0xce;
    buf[p++] = 0x11;
    buf[p++] = 0x1b;
    buf[p++] = 0xff;
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_ARPA, (uint16_t)(4 + ilen));
    buf[p++] = 0x03;
    buf[p++] = (uint8_t)ilen;
    memcpy(&buf[p], inst, ilen);
    p += ilen;
    buf[p++] = 0xc0;
    buf[p++] = 0x0c;

    put_tlv(buf, &p, AWDL_TLV_DATA_PATH_STATE, 15);
    buf[p++] = 0x24;
    buf[p++] = 0x8f;
    buf[p++] = 'X';
    buf[p++] = '0';
    buf[p++] = 0x00;
    buf[p++] = 0x01;
    buf[p++] = 0x00;
    memcpy(&buf[p], params->src, 6);
    p += 6;
    buf[p++] = 0x00;
    buf[p++] = 0x00;

    put_tlv(buf, &p, AWDL_TLV_VERSION, 2);
    buf[p++] = 0x93;
    buf[p++] = 0x01;

    if (params->have_window) {
        int64_t position = (((int64_t)params->rx_now_us - (int64_t)params->phase_us) %
                            AWDL_AWC_US + AWDL_AWC_US) % AWDL_AWC_US;
        int64_t rem_us = AWDL_AW_US - (position % AWDL_AW_US);
        uint16_t rem_tu = (uint16_t)(rem_us / AWDL_TU_US);
        if (rem_tu > 16)
            rem_tu = 16;
        put16le(&buf[sync_off + 18], rem_tu);
        put16le(&buf[sync_off + 32], params->aw_seq);
    }

    return p;
}

static bool parse_service_record(const uint8_t *val, uint16_t len,
                                 struct awdl_frame_info *info)
{
    if (len < 5)
        return false;
    uint16_t name_len = get16le(val);
    if ((uint32_t)2 + name_len + 3 > len)
        return false;
    uint8_t type = val[1 + name_len];
    uint16_t data_len = get16le(&val[2 + name_len]);
    if ((uint32_t)6 + name_len + data_len > len)
        return false;
    const uint8_t *rdata = &val[6 + name_len];
    if (type == 0x21 && data_len >= 7) {
        uint8_t n = rdata[6];
        if ((uint32_t)7 + n <= data_len && n < AWDL_INSTANCE_MAX) {
            memcpy(info->instance, &rdata[7], n);
            info->instance[n] = 0;
            info->has_service = true;
            return true;
        }
    } else if (type == 0x0c && data_len >= 1) {
        uint8_t n = rdata[0];
        if ((uint32_t)1 + n <= data_len && n < AWDL_INSTANCE_MAX) {
            memcpy(info->instance, &rdata[1], n);
            info->instance[n] = 0;
            info->has_service = true;
            return true;
        }
    }
    return false;
}

bool awdl_frame_parse(const uint8_t *frame, size_t len,
                      struct awdl_frame_info *info)
{
    if (!frame || !info || len < 24)
        return false;
    memset(info, 0, sizeof(*info));

    if ((frame[0] & 0x0c) == 0x08) {
        bool qos = (frame[0] & 0x80) != 0;
        size_t hdr = qos ? 26 : 24;
        if (len < hdr + 8)
            return false;
        memcpy(info->dst, &frame[4], 6);
        memcpy(info->src, &frame[10], 6);
        memcpy(info->bssid, &frame[16], 6);
        info->is_data = true;
        info->is_qos = qos;
        info->seq = (uint16_t)((get16le(&frame[22]) >> 4) & 0x0fff);
        info->payload = &frame[hdr + 8];
        info->payload_len = (uint32_t)(len - hdr - 8);
        return true;
    }

    if (len < AWDL_ACTION_HDR_LEN || frame[0] != 0xd0)
        return false;
    if (memcmp(&frame[24], k_vendor, 4) != 0)
        return false;

    memcpy(info->dst, &frame[4], 6);
    memcpy(info->src, &frame[10], 6);
    memcpy(info->bssid, &frame[16], 6);
    info->subtype = frame[30];
    info->phy_tx = get32le(&frame[32]);
    info->target_tx = get32le(&frame[36]);

    size_t p = AWDL_ACTION_HDR_LEN;
    while (p + 3 <= len) {
        uint8_t tag = frame[p];
        uint16_t tlen = get16le(&frame[p + 1]);
        if (p + 3 + tlen > len)
            break;
        const uint8_t *val = &frame[p + 3];
        switch (tag) {
        case AWDL_TLV_SYNC_PARAMS:
            if (tlen >= 31) {
                info->channel = val[0];
                memcpy(info->master, &val[21], 6);
                info->has_master = true;
                info->aw_seq = get16le(&val[29]);
                info->has_aw_seq = true;
            }
            break;
        case AWDL_TLV_ELECTION_PARAMS:
            if (tlen >= 19) {
                memcpy(info->master, &val[5], 6);
                info->metric = get32le(&val[11]);
                info->has_master = true;
            }
            break;
        case AWDL_TLV_ELECTION_V2:
            if (tlen >= 28) {
                memcpy(info->master, &val[0], 6);
                info->counter = get32le(&val[12]);
                info->metric = get32le(&val[20]);
                info->has_master = true;
            }
            break;
        case AWDL_TLV_CHAN_SEQ:
            if (tlen >= 38) {
                for (int i = 0; i < 16; i++)
                    info->chan_seq[i] = val[6 + i * 2];
                info->has_chanseq = true;
                info->ch6_mask = awdl_chanseq_ch6_mask(info->chan_seq);
            }
            break;
        case AWDL_TLV_SERVICE_RESPONSE:
            (void)parse_service_record(val, tlen, info);
            break;
        default:
            break;
        }
        p += 3 + tlen;
    }
    return true;
}

size_t awdl_frame_build_data(uint8_t *buf, size_t cap,
                             const uint8_t src[AWDL_MAC_LEN],
                             const uint8_t dst[AWDL_MAC_LEN],
                             const uint8_t bssid[AWDL_MAC_LEN],
                             const void *payload, size_t payload_len)
{
    static const uint8_t broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (!buf || !src || cap < 32 + payload_len)
        return 0;
    if (payload_len && !payload)
        return 0;
    const uint8_t *d = dst ? dst : broadcast;
    const uint8_t *b = bssid ? bssid : k_bssid;
    size_t p = 0;
    buf[p++] = 0x08;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    memcpy(&buf[p], d, 6);
    p += 6;
    memcpy(&buf[p], src, 6);
    p += 6;
    memcpy(&buf[p], b, 6);
    p += 6;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0xaa;
    buf[p++] = 0xaa;
    buf[p++] = 0x03;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x00;
    buf[p++] = 0x08;
    buf[p++] = 0x00;
    if (payload_len) {
        memcpy(&buf[p], payload, payload_len);
        p += payload_len;
    }
    return p;
}

uint16_t awdl_chanseq_ch6_mask(const uint8_t slot[16])
{
    uint16_t m = 0;
    for (int i = 0; i < 16; i++)
        if (slot[i] == 6)
            m |= (uint16_t)(1u << i);
    return m;
}
