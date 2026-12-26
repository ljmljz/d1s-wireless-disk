/*
 * D1s USB Display & AirDrop - host/device protocol definitions
 * Shared (by copy) between D1s firmware and host/pc/usbdisp_tool.py.
 */
#ifndef USBDISP_PROTO_H
#define USBDISP_PROTO_H

#include <stdint.h>

#define USBDISP_VID             0x1209
#define USBDISP_PID             0xD15A
#define USBDISP_BCD_DEVICE      0x0100
#define USBDISP_FW_VERSION      0x0100

#define USBDISP_MAGIC           0x44533144u /* "D1SD" on the wire (LE) */
#define USBDISP_PROTO_VERSION   1

#define USBDISP_EP_IN_ADDR      0x81
#define USBDISP_EP_OUT_ADDR     0x02
#define USBDISP_BULK_MPS        512

#define USBDISP_SCREEN_W        800
#define USBDISP_SCREEN_H        480
#define USBDISP_FRAME_RGB565    (USBDISP_SCREEN_W * USBDISP_SCREEN_H * 2)

#define USBDISP_ACK(type)       ((uint16_t)((type) | 0x8000u))

enum usbdisp_msg_type {
    USBDISP_MSG_PING          = 0x0001,
    USBDISP_MSG_PONG          = 0x8001,
    USBDISP_MSG_SET_MODE      = 0x0002,
    USBDISP_MSG_SET_THEME     = 0x0005,
    USBDISP_MSG_VIDEO_FRAME   = 0x0003,
    USBDISP_MSG_FRAME_ACK     = 0x8003,
    USBDISP_MSG_METRICS       = 0x0004,
    USBDISP_MSG_BG_BEGIN      = 0x0006,
    USBDISP_MSG_BG_DATA       = 0x0007,
    USBDISP_MSG_FILE_LIST_REQ = 0x0010,
    USBDISP_MSG_FILE_LIST_RSP = 0x8010,
    USBDISP_MSG_FILE_READ_REQ = 0x0011,
    USBDISP_MSG_FILE_DATA     = 0x8011,
    USBDISP_MSG_FILE_DELETE   = 0x0012,
    USBDISP_MSG_GET_EVENTS    = 0x0020,
    USBDISP_MSG_EVENTS        = 0x8020,
};

enum usbdisp_mode {
    USBDISP_MODE_DASHBOARD = 0,
    USBDISP_MODE_VIDEO     = 1,
    USBDISP_MODE_IDLE      = 2,
};

#define USBDISP_MODE_MASK_ALL   0x07u
#define USBDISP_CAP_DISPLAY     (1u << 0)
#define USBDISP_CAP_DASHBOARD   (1u << 1)
#define USBDISP_CAP_FILES       (1u << 2)

#define USBDISP_BG_SOLID        0
#define USBDISP_BG_GRADIENT     1
#define USBDISP_BG_PLASMA       2
#define USBDISP_BG_STARFIELD    3
#define USBDISP_BG_WAVES        4
#define USBDISP_BG_IMAGE        5

struct usbdisp_hdr {
    uint32_t magic;
    uint16_t version;
    uint16_t type;
    uint32_t seq;
    uint32_t len;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t crc32;
    uint32_t reserved;
} __attribute__((packed));

struct usbdisp_ack {
    int32_t  status;
    uint32_t extra;
} __attribute__((packed));

struct usbdisp_pong {
    uint16_t width;
    uint16_t height;
    uint16_t fw_version;
    uint8_t  mode;
    uint8_t  mode_mask;
    uint32_t max_frame;
    uint32_t caps;
    uint32_t reserved[4];
} __attribute__((packed));

struct usbdisp_set_mode {
    uint8_t  mode;
    uint8_t  fps;
    uint8_t  theme;
    uint8_t  brightness;
    uint16_t flags;
    uint16_t reserved;
} __attribute__((packed));

struct usbdisp_set_theme {
    uint8_t  theme_id;
    uint8_t  bg_type;
    uint8_t  anim_speed;
    uint8_t  text_scale;
    uint32_t c_bg;
    uint32_t c_fg;
    uint32_t c_accent;
    uint32_t c_bar;
    uint32_t bg_param0;
    uint32_t bg_param1;
} __attribute__((packed));

struct usbdisp_metrics {
    uint16_t cpu_pct_x10;
    uint16_t mem_used_mb;
    uint16_t mem_total_mb;
    uint16_t gpu_pct_x10;
    int16_t  cpu_temp_x10;
    int16_t  gpu_temp_x10;
    int16_t  disk_pct_x10;
    int16_t  reserved0;
    uint32_t net_kbps;
    uint32_t uptime_s;
    uint32_t flags;
    uint32_t reserved1;
} __attribute__((packed));

struct usbdisp_frame_ack {
    uint32_t frame_seq;
    uint32_t shown;
    uint32_t dropped_total;
    uint32_t recv_ms;
} __attribute__((packed));

/* Fixed-size BIG-limited request payloads */
struct usbdisp_file_read_req {
    uint32_t file_id;
    uint32_t offset_lo;
    uint32_t offset_hi;
    uint32_t max_len;
} __attribute__((packed));

struct usbdisp_file_data {
    uint32_t file_id;
    uint32_t offset_lo;
    uint32_t offset_hi;
    uint32_t data_len;
    uint8_t  eof;
    uint8_t  reserved[3];
} __attribute__((packed));

#define USBDISP_METRIC_NA_U16   0xFFFFu
#define USBDISP_METRIC_NA_I16   ((int16_t)0x7FFF)

#endif /* USBDISP_PROTO_H */
