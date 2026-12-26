/*
 * D1s USB Display & AirDrop - disp2 RGB565 double-buffered layer (M2).
 *
 * Livedesk's desktop.mod owns screen 0 channels 0/1; we use channel 2 layer 0
 * (UI channel, unused by desktop.mod) with zorder 16 so our fullscreen layer
 * composites above the desktop.  Framebuffers are normal cached DRAM; we clean
 * the D-cache before every layer flip so DE scans the updated pixels.
 */
#include <stdio.h>
#include <string.h>
#include <rtthread.h>
#include <hal_mem.h>
#include <hal_cache.h>
#include <video/sunxi_display2.h>

#include "usbdisp_proto.h"
#include "usbdisp_disp.h"

#define USBDISP_LAYER_SCREEN   0
#define USBDISP_LAYER_CHANNEL  2
#define USBDISP_LAYER_ID       0
#define USBDISP_LAYER_ZORDER   16

static rt_device_t s_disp;
static struct disp_layer_config s_cfg;
static uint16_t *s_fb[2];
static uint32_t s_pa[2];
static int s_front = -1;
static int s_back = 0;
static int s_inited;
static int s_w = USBDISP_SCREEN_W;
static int s_h = USBDISP_SCREEN_H;

static void usbdisp_disp_build_cfg(int buf)
{
	memset(&s_cfg, 0, sizeof(s_cfg));
	s_cfg.enable = 1;
	s_cfg.channel = USBDISP_LAYER_CHANNEL;
	s_cfg.layer_id = USBDISP_LAYER_ID;
	s_cfg.info.mode = LAYER_MODE_BUFFER;
	s_cfg.info.zorder = USBDISP_LAYER_ZORDER;
	s_cfg.info.alpha_mode = 1; /* global alpha */
	s_cfg.info.alpha_value = 255;
	s_cfg.info.b_trd_out = 0;
	s_cfg.info.fb.addr[0] = (unsigned long long)s_pa[buf];
	s_cfg.info.fb.size[0].width = (unsigned int)s_w;
	s_cfg.info.fb.size[0].height = (unsigned int)s_h;
	s_cfg.info.fb.format = DISP_FORMAT_RGB_565;
	s_cfg.info.fb.crop.x = 0;
	s_cfg.info.fb.crop.y = 0;
	s_cfg.info.fb.crop.width = (long long)s_w << 32;
	s_cfg.info.fb.crop.height = (long long)s_h << 32;
	s_cfg.info.fb.pre_multiply = false;
	s_cfg.info.fb.flags = DISP_BF_NORMAL;
	s_cfg.info.screen_win.x = 0;
	s_cfg.info.screen_win.y = 0;
	s_cfg.info.screen_win.width = (unsigned int)s_w;
	s_cfg.info.screen_win.height = (unsigned int)s_h;
}

static int usbdisp_disp_apply(int buf)
{
	unsigned long arg[6];

	if (!s_disp)
		return -1;
	usbdisp_disp_build_cfg(buf);
	arg[0] = USBDISP_LAYER_SCREEN;
	arg[1] = (unsigned long)&s_cfg;
	arg[2] = 1;
	arg[3] = 0;
	arg[4] = 0;
	arg[5] = 0;
	return s_disp->control(s_disp, DISP_LAYER_SET_CONFIG, (void *)arg);
}

int usbdisp_disp_init(void)
{
	unsigned long arg[6];
	int ret;
	int i;

	if (s_inited)
		return 0;
	s_disp = rt_device_find("disp");
	if (!s_disp) {
		printf("[usbdisp] disp device not found\n");
		return -1;
	}

	arg[0] = USBDISP_LAYER_SCREEN;
	arg[1] = 0;
	arg[2] = 0;
	arg[3] = 0;
	arg[4] = 0;
	arg[5] = 0;
	ret = s_disp->control(s_disp, DISP_GET_SCN_WIDTH, (void *)arg);
	if (ret > 0)
		s_w = ret;
	arg[0] = USBDISP_LAYER_SCREEN;
	ret = s_disp->control(s_disp, DISP_GET_SCN_HEIGHT, (void *)arg);
	if (ret > 0)
		s_h = ret;
	printf("[usbdisp] disp screen=%dx%d layer ch=%d id=%d z=%d\n",
	       s_w, s_h, USBDISP_LAYER_CHANNEL, USBDISP_LAYER_ID,
	       USBDISP_LAYER_ZORDER);

	for (i = 0; i < 2; i++) {
		s_fb[i] = (uint16_t *)hal_malloc_align(USBDISP_FRAME_RGB565, 64);
		if (!s_fb[i]) {
			printf("[usbdisp] fb[%d] alloc %u bytes failed\n", i,
			       (unsigned)USBDISP_FRAME_RGB565);
			return -2;
		}
		s_pa[i] = (uint32_t)__va_to_pa((unsigned long)s_fb[i]);
		memset(s_fb[i], 0, USBDISP_FRAME_RGB565);
		printf("[usbdisp] fb[%d] va=%p pa=0x%08x\n", i,
		       (void *)s_fb[i], (unsigned)s_pa[i]);
	}
	hal_dcache_clean((unsigned long)s_fb[0], USBDISP_FRAME_RGB565);
	hal_dcache_clean((unsigned long)s_fb[1], USBDISP_FRAME_RGB565);

	/* Configure the layer disabled first, then enable with buffer 0. */
	s_front = -1;
	s_back = 0;
	ret = usbdisp_disp_apply(0);
	if (ret != 0) {
		printf("[usbdisp] DISP_LAYER_SET_CONFIG rc=%d\n", ret);
		return -3;
	}
	s_front = 0;
	s_back = 1;
	s_inited = 1;
	return 0;
}

uint16_t *usbdisp_disp_back_buffer(void)
{
	if (!s_inited)
		return NULL;
	return s_fb[s_back];
}

int usbdisp_disp_present(void)
{
	int ret;
	int next;

	if (!s_inited)
		return -1;
	next = s_back;
	hal_dcache_clean((unsigned long)s_fb[next], USBDISP_FRAME_RGB565);
	ret = usbdisp_disp_apply(next);
	if (ret != 0) {
		printf("[usbdisp] present failed rc=%d\n", ret);
		return ret;
	}
	s_front = next;
	s_back = next ^ 1;
	return 0;
}

void usbdisp_disp_fill(uint16_t color)
{
	uint16_t *fb = usbdisp_disp_back_buffer();
	uint32_t v = ((uint32_t)color << 16) | color;
	uint32_t *p;
	uint32_t n;

	if (!fb)
		return;
	p = (uint32_t *)fb;
	n = USBDISP_FRAME_RGB565 / 4;
	while (n--)
		*p++ = v;
}

void usbdisp_disp_fill_rect(int x, int y, int w, int h, uint16_t color)
{
	uint16_t *fb = usbdisp_disp_back_buffer();
	int yy;

	if (!fb)
		return;
	if (x < 0) {
		w += x;
		x = 0;
	}
	if (y < 0) {
		h += y;
		y = 0;
	}
	if (x + w > s_w)
		w = s_w - x;
	if (y + h > s_h)
		h = s_h - y;
	if (w <= 0 || h <= 0)
		return;
	for (yy = 0; yy < h; yy++) {
		uint16_t *row = fb + (y + yy) * USBDISP_SCREEN_W + x;
		int xx;
		for (xx = 0; xx < w; xx++)
			row[xx] = color;
	}
}

void usbdisp_disp_test_pattern(void)
{
	/* 8 SMPTE-like vertical bars + bottom gray steps. */
	static const uint16_t bars[8] = {
		0xFFFF, 0xFFE0, 0x07FF, 0x07E0,
		0xF81F, 0xF800, 0x001F, 0x0000
	};
	uint16_t *fb = usbdisp_disp_back_buffer();
	int x, y, i;

	if (!fb)
		return;
	for (i = 0; i < 8; i++) {
		int x0 = i * s_w / 8;
		int x1 = (i + 1) * s_w / 8;
		for (y = 0; y < s_h - 64; y++) {
			uint16_t *row = fb + y * s_w;
			for (x = x0; x < x1; x++)
				row[x] = bars[i];
		}
	}
	for (y = s_h - 64; y < s_h; y++) {
		for (x = 0; x < s_w; x++) {
			int step = x * 8 / s_w;
			uint8_t g = (uint8_t)(step * 36);
			fb[y * s_w + x] = (uint16_t)(((g >> 3) << 11) |
						     ((g >> 2) << 5) |
						     (g >> 3));
		}
	}
}

int usbdisp_disp_width(void)
{
	return s_w;
}

int usbdisp_disp_height(void)
{
	return s_h;
}
