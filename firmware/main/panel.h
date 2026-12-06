#pragma once

#include <stdbool.h>
#include <stdint.h>

// Logical panel size after the axis swap (the glass is 128x160).
#define PANEL_WIDTH 160
#define PANEL_HEIGHT 128

// 160x128 ST7789-class panel on SPI2.
// Pins come from the AlphaPi One S handbook: SCLK 37, MOSI 38, CS 34, DC 36,
// RESET 35, backlight 33 (active high). The panel is physically 128x160; the
// driver swaps the axes so the logical frame is 160 wide and 128 tall.
bool panel_init(void);

// Whole-frame framebuffer in PSRAM (160 * 128 * 2 bytes).
void panel_clear(uint16_t color);
void panel_pixel(int x, int y, uint16_t color);
void panel_fill_rect(int x, int y, int w, int h, uint16_t color);

// 8x16 ASCII text; characters outside 0x20..0x7E draw as '?'.
void panel_text(int x, int y, const char *text, uint16_t fg, uint16_t bg);

// Push the framebuffer to the panel.
void panel_flush(void);

// Serialise panel use between the video task and the key/UI task.
// Backlight 0..100 %; 0 turns the screen off for the sleep feature.
void panel_backlight(int percent);

void panel_lock(void);
void panel_unlock(void);

// Direct access to the RGB565 framebuffer (PANEL_WIDTH * PANEL_HEIGHT), so
// hot paths can write rows without per-pixel bounds checks. Call panel_flush
// afterwards; do not keep the pointer across a flush from another task.
uint16_t *panel_framebuffer(void);

// Diagnostic: eight 20-pixel bars in known colours (K R G B W Y C M) with the
// letter drawn on each. Used to work out the panel's real colour mapping from
// a photo instead of guessing at MADCTL/RAMCTL bits.
void panel_color_bars(void);



