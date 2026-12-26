/*
 * D1s USB Display & AirDrop - USB vendor gadget + M1 control protocol.
 *
 * The gadget is registered as function "usbdisp" (Vendor Specific interface,
 * EP1 IN / EP2 OUT bulk) and is selected from gadget_hal.c when
 * CONFIG_DRIVERS_USB_GADGET_USBDISP is enabled.  The USB manager calls
 * usbdisp_gadget_main() on USB0 device-role detection.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <rtthread.h>

#include "gadget.h"
#include "usbdisp_proto.h"
#include "usbdisp_disp.h"

#define USBDISP_EP_IN_IDX   1
#define USBDISP_EP_OUT_IDX  2
#define USBDISP_IO_CHUNK    65536
#define USBDISP_OUT_CHUNK   1024
#define USBDISP_WORKER_PRIO 25
#define USBDISP_WORKER_STACK 16384

static uint8_t g_rx_chunk[USBDISP_IO_CHUNK] __attribute__((aligned(64)));

static const uint16_t g_str_lang_id[] = {0x0304, 0x0409};
static const uint16_t g_str_manufacturer[] = {0x0306, 'D', '1', 's'};

static struct usb_device_descriptor usbdisp_device_desc = {
	.bLength            = USB_DT_DEVICE_SIZE,
	.bDescriptorType    = USB_DT_DEVICE,
	.bcdUSB             = 0x0200,
	.bDeviceClass       = 0x0,
	.bDeviceSubClass    = 0,
	.bDeviceProtocol    = 0,
	.bMaxPacketSize0    = 64,
	.idVendor           = USBDISP_VID,
	.idProduct          = USBDISP_PID,
	.bcdDevice          = USBDISP_BCD_DEVICE,
	.iManufacturer      = 1,
	.iProduct           = 2,
	.iSerialNumber      = 3,
	.bNumConfigurations = 1
};

static struct usb_config_descriptor usbdisp_config_desc = {
	.bLength             = USB_DT_CONFIG_SIZE,
	.bDescriptorType     = USB_DT_CONFIG,
	.wTotalLength        = USB_DT_CONFIG_SIZE +
			       USB_DT_INTERFACE_SIZE +
			       USB_DT_ENDPOINT_SIZE +
			       USB_DT_ENDPOINT_SIZE,
	.bNumInterfaces      = 1,
	.bConfigurationValue = 1,
	.iConfiguration      = 4,
	.bmAttributes        = 0xc0,
	.bMaxPower           = 0xfa /* 500 mA */
};

static struct usb_interface_descriptor usbdisp_intf_desc = {
	.bLength            = USB_DT_INTERFACE_SIZE,
	.bDescriptorType    = USB_DT_INTERFACE,
	.bInterfaceNumber   = 0x0,
	.bAlternateSetting  = 0x0,
	.bNumEndpoints      = 2,
	.bInterfaceClass    = 0xff, /* vendor specific */
	.bInterfaceSubClass = 0x00,
	.bInterfaceProtocol = 0x00,
	.iInterface         = 5
};

static struct usb_endpoint_descriptor usbdisp_ep_bulk_out = {
	.bLength          = USB_DT_ENDPOINT_SIZE,
	.bDescriptorType  = USB_DT_ENDPOINT,
	.bEndpointAddress = USBDISP_EP_OUT_ADDR,
	.bmAttributes     = USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize   = USBDISP_BULK_MPS,
	.bInterval        = 0
};

static struct usb_endpoint_descriptor usbdisp_ep_bulk_in = {
	.bLength          = USB_DT_ENDPOINT_SIZE,
	.bDescriptorType  = USB_DT_ENDPOINT,
	.bEndpointAddress = USBDISP_EP_IN_ADDR,
	.bmAttributes     = USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize   = USBDISP_BULK_MPS,
	.bInterval        = 0
};

static const uint16_t *usbdisp_fallback_str[USB_GADGET_MAX_IDX] = {
	g_str_lang_id,     /* string index 0: LANGID */
	g_str_manufacturer,/* string index 1: manufacturer */
	NULL,              /* index 2: product (set dynamically) */
	NULL,              /* index 3: serial (set dynamically) */
	NULL,              /* index 4: configuration */
	NULL,              /* index 5: interface */
};

static volatile int g_configured;
static volatile uint16_t g_mode = USBDISP_MODE_IDLE;
static volatile uint8_t g_fps = 10;
static volatile uint8_t g_brightness = 50;
static struct usbdisp_set_theme g_theme;
static struct usbdisp_metrics g_metrics;
static uint32_t g_metrics_count;
static uint32_t g_ping_count;
static uint32_t g_frames_rx;
static uint32_t g_frames_shown;
static uint32_t g_frames_dropped;

static uint32_t usbdisp_crc32(const uint8_t *p, uint32_t n)
{
	uint32_t crc = 0xffffffffu;
	uint32_t i;

	while (n--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static int usbdisp_standard_req(struct usb_ctrlrequest *crq)
{
	switch (crq->bRequest) {
	case USB_REQ_SET_CONFIGURATION:
		hal_udc_ep_enable(usbdisp_ep_bulk_in.bEndpointAddress,
				  usbdisp_ep_bulk_in.wMaxPacketSize,
				  usbdisp_ep_bulk_in.bmAttributes &
					  USB_ENDPOINT_XFERTYPE_MASK);
		hal_udc_ep_enable(usbdisp_ep_bulk_out.bEndpointAddress,
				  usbdisp_ep_bulk_out.wMaxPacketSize,
				  usbdisp_ep_bulk_out.bmAttributes &
					  USB_ENDPOINT_XFERTYPE_MASK);
		g_configured = 1;
		printf("[usbdisp] SET_CONFIGURATION %u\n", crq->wValue);
		break;
	case USB_REQ_SET_INTERFACE:
		g_configured = 1;
		printf("[usbdisp] SET_INTERFACE %u\n", crq->wIndex);
		break;
	default:
		break;
	}
	return 0;
}

static int usbdisp_class_req(struct usb_ctrlrequest *crq)
{
	(void)crq;
	return 0;
}

static int usbdisp_desc_init(struct usb_function_driver *fd)
{
	uint32_t config_desc_len;
	uint8_t *buf;
	int i;

	config_desc_len = usbdisp_config_desc.bLength +
			  usbdisp_intf_desc.bLength +
			  usbdisp_ep_bulk_out.bLength +
			  usbdisp_ep_bulk_in.bLength;
	fd->config_desc = calloc(1, config_desc_len);
	if (!fd->config_desc)
		return -1;

	buf = fd->config_desc;
	memcpy(buf, &usbdisp_config_desc, usbdisp_config_desc.bLength);
	buf += usbdisp_config_desc.bLength;
	memcpy(buf, &usbdisp_intf_desc, usbdisp_intf_desc.bLength);
	buf += usbdisp_intf_desc.bLength;
	memcpy(buf, &usbdisp_ep_bulk_out, usbdisp_ep_bulk_out.bLength);
	buf += usbdisp_ep_bulk_out.bLength;
	memcpy(buf, &usbdisp_ep_bulk_in, usbdisp_ep_bulk_in.bLength);

	hal_udc_device_desc_init(&usbdisp_device_desc);
	hal_udc_config_desc_init(fd->config_desc, config_desc_len);

	/* index 1=manufacturer, 2=product, 3=serial, 4=config, 5=interface */
	usb_gadget_string_set(fd, "D1s", 1);
	usb_gadget_string_set(fd, "D1s USB Display & AirDrop", 2);
	usb_gadget_string_set(fd, "D1SUSBDISP0001", 3);
	usb_gadget_string_set(fd, "D1s Display Config", 4);
	usb_gadget_string_set(fd, "D1s USB Display", 5);

	for (i = 0; i < USB_GADGET_MAX_IDX; i++) {
		const uint16_t *str = fd->strings[i] ?
					      fd->strings[i] :
					      usbdisp_fallback_str[i];
		if (str)
			hal_udc_string_desc_init(str);
	}

	fd->class_req = usbdisp_class_req;
	fd->standard_req = usbdisp_standard_req;

	fd->ep_addr = calloc(3, sizeof(uint8_t));
	if (!fd->ep_addr)
		return -1;
	fd->ep_addr[0] = 0;
	fd->ep_addr[USBDISP_EP_IN_IDX] = usbdisp_ep_bulk_in.bEndpointAddress;
	fd->ep_addr[USBDISP_EP_OUT_IDX] = usbdisp_ep_bulk_out.bEndpointAddress;
	return 0;
}

static int usbdisp_desc_deinit(struct usb_function_driver *fd)
{
	int i;

	if (fd->config_desc) {
		free(fd->config_desc);
		fd->config_desc = NULL;
	}
	if (fd->ep_addr) {
		free(fd->ep_addr);
		fd->ep_addr = NULL;
	}
	for (i = 0; i < USB_GADGET_MAX_IDX; i++) {
		if (fd->strings[i]) {
			free(fd->strings[i]);
			fd->strings[i] = NULL;
		}
	}
	return 0;
}

static int usbdisp_send(uint16_t type, uint32_t seq, uint32_t arg0,
			uint32_t arg1, const void *payload, uint32_t len)
{
	static uint8_t tx[USBDISP_OUT_CHUNK] __attribute__((aligned(64)));
	struct usbdisp_hdr hdr;
	uint32_t total;

	total = sizeof(hdr) + len;
	total += (4u - (total & 3u)) & 3u;
	if (total > sizeof(tx) - 4u)
		return -1;
	/* A wire transfer that is an exact multiple of wMaxPacketSize needs a
	 * trailing short packet (or extra pad) so the host bulk read completes. */
	if ((total & (USBDISP_BULK_MPS - 1u)) == 0u)
		total += 4u;

	memset(&hdr, 0, sizeof(hdr));
	hdr.magic = USBDISP_MAGIC;
	hdr.version = USBDISP_PROTO_VERSION;
	hdr.type = type;
	hdr.seq = seq;
	hdr.len = len;
	hdr.arg0 = arg0;
	hdr.arg1 = arg1;
	hdr.crc32 = (payload && len) ? usbdisp_crc32(payload, len) : 0;

	memset(tx, 0, sizeof(tx));
	memcpy(tx, &hdr, sizeof(hdr));
	if (payload && len)
		memcpy(tx + sizeof(hdr), payload, len);
	return usb_gadget_function_write(USBDISP_EP_IN_IDX, (char *)tx, total);
}

static void usbdisp_send_ack(uint16_t req_type, uint32_t seq, int32_t status,
			     uint32_t extra)
{
	struct usbdisp_ack ack;

	ack.status = status;
	ack.extra = extra;
	usbdisp_send(USBDISP_ACK(req_type), seq, 0, 0, &ack, sizeof(ack));
}

static void usbdisp_handle_frame(const struct usbdisp_hdr *hdr,
				 const uint8_t *first, int n)
{
	struct usbdisp_frame_ack ack;
	uint32_t payload = hdr->len;
	uint32_t copied;
	uint32_t t0 = rt_tick_get();
	uint32_t frame_seq = hdr->arg1;
	uint16_t *fb = usbdisp_disp_back_buffer();
	int can_show = (fb != NULL && payload == USBDISP_FRAME_RGB565);

	g_frames_rx++;
	if (g_frames_rx <= 2)
		printf("[usbdisp] frame rx #%u n=%d payload=%u seq=%u\n",
		       g_frames_rx, n, payload, frame_seq);
	if (can_show) {
		uint32_t have = (uint32_t)(n - (int)sizeof(struct usbdisp_hdr));
		if (have > payload)
			have = payload;
		memcpy(fb, first + sizeof(struct usbdisp_hdr), have);
		copied = have;
		while (copied < payload) {
			uint32_t want = payload - copied;
			int r;
			if (want > sizeof(g_rx_chunk))
				want = sizeof(g_rx_chunk);
			r = usb_gadget_function_read(USBDISP_EP_OUT_IDX,
						     (char *)fb + copied,
						     (int)want);
			if (g_frames_rx <= 2)
				printf("[usbdisp] frame chunk want=%u r=%d copied=%u\n",
				       want, r, copied);
			if (r <= 0)
				break;
			copied += (uint32_t)r;
		}
		if (g_frames_rx <= 2)
			printf("[usbdisp] frame copied=%u/%u\n", copied, payload);
		if (copied == payload && usbdisp_disp_present() == 0) {
			if (g_frames_rx <= 2)
				printf("[usbdisp] frame presented\n");
			g_frames_shown++;
			ack.shown = 1;
		} else {
			if (g_frames_rx <= 2)
				printf("[usbdisp] frame dropped copied=%u\n",
				       copied);
			g_frames_dropped++;
			ack.shown = 0;
		}
	} else {
		/* Unknown geometry/format: drain payload so the stream stays
		 * aligned for the next request. */
		uint32_t got = (uint32_t)(n - (int)sizeof(struct usbdisp_hdr));
		while (got < payload) {
			uint32_t want = payload - got;
			int r;
			if (want > sizeof(g_rx_chunk))
				want = sizeof(g_rx_chunk);
			r = usb_gadget_function_read(USBDISP_EP_OUT_IDX,
						     (char *)g_rx_chunk,
						     (int)want);
			if (r <= 0)
				break;
			got += (uint32_t)r;
		}
		g_frames_dropped++;
		ack.shown = 0;
	}
	ack.frame_seq = frame_seq;
	ack.dropped_total = g_frames_dropped;
	ack.recv_ms = (uint32_t)(rt_tick_get() - t0) * 1000u /
		      RT_TICK_PER_SECOND;
	if ((g_frames_rx % 60u) == 1u)
		printf("[usbdisp] frames rx=%u shown=%u drop=%u last_ms=%u\n",
		       g_frames_rx, g_frames_shown, g_frames_dropped,
		       ack.recv_ms);
	usbdisp_send(USBDISP_MSG_FRAME_ACK, hdr->seq, frame_seq, ack.shown,
		     &ack, sizeof(ack));
}

static void usbdisp_handle_packet(const uint8_t *buf, int n)
{
	struct usbdisp_hdr hdr;
	const uint8_t *payload;
	uint32_t crc;

	if (n < (int)sizeof(hdr))
		return;
	memcpy(&hdr, buf, sizeof(hdr));
	if (hdr.magic != USBDISP_MAGIC) {
		printf("[usbdisp] bad magic 0x%08x (n=%d)\n", hdr.magic, n);
		return;
	}
	if (hdr.version != USBDISP_PROTO_VERSION) {
		printf("[usbdisp] unsupported proto version 0x%04x\n",
		       hdr.version);
		return;
	}
	if (hdr.len > (uint32_t)(n - (int)sizeof(hdr))) {
		printf("[usbdisp] truncated type=0x%04x len=%u got=%d\n",
		       hdr.type, hdr.len, n);
		return;
	}
	payload = buf + sizeof(hdr);
	if (hdr.crc32) {
		crc = hdr.len ? usbdisp_crc32(payload, hdr.len) : 0;
		if (crc != hdr.crc32) {
			printf("[usbdisp] crc mismatch type=0x%04x\n",
			       hdr.type);
			usbdisp_send_ack(hdr.type, hdr.seq, -3, 0);
			return;
		}
	}

	switch (hdr.type) {
	case USBDISP_MSG_PING: {
		struct usbdisp_pong pong;

		memset(&pong, 0, sizeof(pong));
		pong.width = USBDISP_SCREEN_W;
		pong.height = USBDISP_SCREEN_H;
		pong.fw_version = USBDISP_FW_VERSION;
		pong.mode = (uint8_t)g_mode;
		pong.mode_mask = USBDISP_MODE_MASK_ALL;
		pong.max_frame = USBDISP_FRAME_RGB565;
		pong.caps = USBDISP_CAP_DISPLAY | USBDISP_CAP_DASHBOARD |
			    USBDISP_CAP_FILES;
		if ((g_ping_count++ % 16u) == 0u)
			printf("[usbdisp] PING #%u seq=%u\n", g_ping_count,
			       hdr.seq);
		usbdisp_send(USBDISP_MSG_PONG, hdr.seq, 0, 0, &pong,
			     sizeof(pong));
		break;
	}
	case USBDISP_MSG_SET_MODE: {
		struct usbdisp_set_mode m;

		if (hdr.len < sizeof(m)) {
			usbdisp_send_ack(hdr.type, hdr.seq, -2, 0);
			break;
		}
		memcpy(&m, payload, sizeof(m));
		g_mode = m.mode;
		g_fps = m.fps;
		g_brightness = m.brightness;
		printf("[usbdisp] SET_MODE mode=%u fps=%u theme=%u "
		       "brightness=%u flags=0x%04x\n",
		       m.mode, m.fps, m.theme, m.brightness, m.flags);
		usbdisp_send_ack(hdr.type, hdr.seq, 0, g_mode);
		break;
	}
	case USBDISP_MSG_SET_THEME: {
		if (hdr.len < sizeof(g_theme)) {
			usbdisp_send_ack(hdr.type, hdr.seq, -2, 0);
			break;
		}
		memcpy(&g_theme, payload, sizeof(g_theme));
		printf("[usbdisp] SET_THEME theme=%u bg=%u speed=%u scale=%u "
		       "bg=0x%06x fg=0x%06x accent=0x%06x bar=0x%06x\n",
		       g_theme.theme_id, g_theme.bg_type, g_theme.anim_speed,
		       g_theme.text_scale, g_theme.c_bg, g_theme.c_fg,
		       g_theme.c_accent, g_theme.c_bar);
		usbdisp_send_ack(hdr.type, hdr.seq, 0, g_theme.bg_type);
		break;
	}
	case USBDISP_MSG_METRICS: {
		if (hdr.len >= sizeof(g_metrics)) {
			memcpy(&g_metrics, payload, sizeof(g_metrics));
			g_metrics_count++;
			if ((g_metrics_count % 60u) == 1u)
				printf("[usbdisp] METRICS #%u cpu=%u.%u mem=%u/%u "
				       "gpu=%u.%u cpuT=%d.%u gpuT=%d.%u\n",
				       g_metrics_count,
				       g_metrics.cpu_pct_x10 / 10,
				       g_metrics.cpu_pct_x10 % 10,
				       g_metrics.mem_used_mb,
				       g_metrics.mem_total_mb,
				       g_metrics.gpu_pct_x10 / 10,
				       g_metrics.gpu_pct_x10 % 10,
				       g_metrics.cpu_temp_x10 / 10,
				       (unsigned)(g_metrics.cpu_temp_x10 % 10),
				       g_metrics.gpu_temp_x10 / 10,
				       (unsigned)(g_metrics.gpu_temp_x10 % 10));
		}
		usbdisp_send_ack(hdr.type, hdr.seq, 0, g_metrics_count);
		break;
	}
	case USBDISP_MSG_VIDEO_FRAME:
		/* Implemented in M3 (RGB565 frame streaming). */
		usbdisp_send_ack(hdr.type, hdr.seq, -4, 0);
		break;
	default:
		printf("[usbdisp] unknown msg type=0x%04x len=%u\n",
		       hdr.type, hdr.len);
		usbdisp_send_ack(hdr.type, hdr.seq, -1, 0);
		break;
	}
}

static int g_usbdisp_registered;
static volatile int g_usbdisp_enabled;
static volatile int g_worker_alive;
static volatile int g_exiting;

static void usbdisp_worker(void *arg)
{
	static int disp_boot_done;

	(void)arg;
	g_worker_alive = 1;
	if (!disp_boot_done && usbdisp_disp_init() == 0) {
		usbdisp_disp_test_pattern();
		usbdisp_disp_present();
		disp_boot_done = 1;
		printf("[usbdisp] display test pattern shown\n");
	} else if (!disp_boot_done) {
		printf("[usbdisp] display init failed (continuing without UI)\n");
	}
	while (!g_configured && !g_exiting)
		rt_thread_mdelay(10);
	if (!g_exiting)
		printf("[usbdisp] worker ready (cfg=1)\n");

	while (!g_exiting) {
		int n = usb_gadget_function_read(USBDISP_EP_OUT_IDX,
						 (char *)g_rx_chunk,
						 sizeof(g_rx_chunk));
		if (g_exiting)
			break;
		if (n <= 0) {
			rt_thread_mdelay(2);
			continue;
		}
		if (n >= (int)sizeof(struct usbdisp_hdr)) {
			struct usbdisp_hdr hdr;
			memcpy(&hdr, g_rx_chunk, sizeof(hdr));
			if (hdr.magic == USBDISP_MAGIC &&
			    hdr.type == USBDISP_MSG_VIDEO_FRAME) {
				usbdisp_handle_frame(&hdr, g_rx_chunk, n);
				continue;
			}
		}
		usbdisp_handle_packet(g_rx_chunk, n);
	}
	g_worker_alive = 0;
	printf("[usbdisp] worker exit\n");
}

static struct usb_function_driver usbdisp_usb_func = {
	.name        = "usbdisp",
	.desc_init   = usbdisp_desc_init,
	.desc_deinit = usbdisp_desc_deinit,
};

int usbdisp_gadget_main(void)
{
	rt_thread_t tid;
	int ret;

	if (g_usbdisp_enabled) {
		printf("[usbdisp] gadget already enabled\n");
		return 0;
	}
	if (!g_usbdisp_registered) {
		ret = usb_gadget_function_register(&usbdisp_usb_func);
		if (ret != 0) {
			printf("[usbdisp] function register failed rc=%d\n", ret);
			return ret;
		}
		g_usbdisp_registered = 1;
	}
	g_exiting = 0;
	g_configured = 0;
	ret = usb_gadget_function_enable("usbdisp");
	if (ret != 0) {
		printf("[usbdisp] function enable failed rc=%d\n", ret);
		return ret;
	}
	g_usbdisp_enabled = 1;
	printf("[usbdisp] gadget enabled VID=%04x PID=%04x\n",
	       USBDISP_VID, USBDISP_PID);

	tid = rt_thread_create("usbdisp", usbdisp_worker, NULL,
			       USBDISP_WORKER_STACK, USBDISP_WORKER_PRIO, 10);
	if (tid) {
		rt_thread_startup(tid);
	} else {
		printf("[usbdisp] worker thread create failed\n");
	}
	return 0;
}

void usbdisp_gadget_exit(void)
{
	int i;

	if (!g_usbdisp_enabled) {
		printf("[usbdisp] gadget exit (not enabled)\n");
		return;
	}
	printf("[usbdisp] gadget exit: stopping worker\n");
	g_exiting = 1;
	g_usbdisp_enabled = 0;
	/* Wake a worker blocked in usb_gadget_function_read(). */
	usb_gadget_function_exit();
	for (i = 0; i < 300 && g_worker_alive; i++)
		rt_thread_mdelay(1);
	if (g_worker_alive) {
		printf("[usbdisp] worker did not stop; keeping gadget state\n");
		return;
	}
	usb_gadget_function_disable("usbdisp");
	g_configured = 0;
	printf("[usbdisp] gadget disabled\n");
}
