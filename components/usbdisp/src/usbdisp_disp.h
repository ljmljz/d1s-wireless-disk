#ifndef USBDISP_DISP_H
#define USBDISP_DISP_H

#include <stdint.h>

/* Initialize the disp2 RGB565 double-buffered fullscreen layer (screen 0,
 * channel 2 layer 0, top zorder).  Returns 0 on success. */
int usbdisp_disp_init(void);

/* Current back buffer (CPU writes the next frame here). */
uint16_t *usbdisp_disp_back_buffer(void);
/* Flush the back buffer to DRAM and make it the visible layer. */
int usbdisp_disp_present(void);

/* Helpers for test patterns / simple UI drawing. */
void usbdisp_disp_fill(uint16_t rgb565);
void usbdisp_disp_fill_rect(int x, int y, int w, int h, uint16_t rgb565);
void usbdisp_disp_test_pattern(void);

int usbdisp_disp_width(void);
int usbdisp_disp_height(void);

#endif
