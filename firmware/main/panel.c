#include "panel.h"
#include "cn_font.h"
#include "font8x16.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_dev.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// AlphaPi One S handbook, section 5.2.
#define PIN_SCLK 37
#define PIN_MOSI 38
#define PIN_CS   34
#define PIN_DC   36
#define PIN_RST  35
#define PIN_BL   33

#define PANEL_W PANEL_WIDTH
#define PANEL_H PANEL_HEIGHT

// Rows per DMA band. Band buffers live in internal RAM: SPI DMA reading
// straight out of PSRAM stalls on cache arbitration (flush times oscillated
// between 20 ms and 200 ms before this).
#define PANEL_BAND 16

static const char *TAG = "panel";

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static uint16_t *s_fb;
static SemaphoreHandle_t s_panel_lock;

// The panel wants big-endian RGB565 while the rest of the firmware thinks in
// native little-endian values. Swapping once when a pixel is written (instead
// of scanning the whole framebuffer before every flush) keeps the flush a plain
// memcpy and leaves the CPU to the audio path.
static inline uint16_t sw(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

static void backlight_set(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, (uint32_t)(percent * 40));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

bool panel_init(void)
{
    gpio_config_t bl = {
        .pin_bit_mask = 1ULL << PIN_BL,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&bl);
    gpio_set_level(PIN_BL, 0);

    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_12_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&timer);
    ledc_channel_config_t ch = {
        .gpio_num = PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&ch);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = PANEL_W * PANEL_BAND * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io = {
        .cs_gpio_num = PIN_CS,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 0,
        .pclk_hz = 26 * 1000 * 1000,
        .trans_queue_depth = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io, &s_io));

    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(s_io, &dev, &s_panel));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    // This is an ST7735-class controller, not an ST7789: its 16-bit colour mode
    // is COLMOD 0x05, while the ST7789 driver sends 0x55, which made the panel
    // rotate the colour channels.
    static const uint8_t colmod_16bit = 0x05;
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_io, 0x3A, &colmod_16bit, 1));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel, true, false));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    s_fb = heap_caps_malloc(PANEL_W * PANEL_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (s_fb == NULL) {
        ESP_LOGE(TAG, "framebuffer allocation failed");
        return false;
    }
    memset(s_fb, 0, PANEL_W * PANEL_H * sizeof(uint16_t));

    s_panel_lock = xSemaphoreCreateMutex();
    backlight_set(80);
    ESP_LOGI(TAG, "panel ready (%dx%d, SPI2 26 MHz)", PANEL_W, PANEL_H);
    return true;
}

void panel_backlight(int percent)
{
    backlight_set(percent);
}

void panel_lock(void)
{
    if (s_panel_lock) xSemaphoreTake(s_panel_lock, portMAX_DELAY);
}

void panel_unlock(void)
{
    if (s_panel_lock) xSemaphoreGive(s_panel_lock);
}

uint16_t *panel_framebuffer(void)
{
    return s_fb;
}

void panel_clear(uint16_t color)
{
    uint16_t v = sw(color);
    for (int i = 0; i < PANEL_W * PANEL_H; i++) s_fb[i] = v;
}

void panel_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || y < 0 || x >= PANEL_W || y >= PANEL_H) return;
    s_fb[y * PANEL_W + x] = sw(color);
}

void panel_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    uint16_t v = sw(color);
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= PANEL_H) continue;
        for (int xx = x; xx < x + w; xx++) {
            if (xx < 0 || xx >= PANEL_W) continue;
            s_fb[yy * PANEL_W + xx] = v;
        }
    }
}

// Look up a CJK glyph; the table is sorted so a binary search is enough.
static const cjk_glyph_t *find_cjk(uint16_t cp)
{
    int lo = 0, hi = CJK_GLYPH_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (kCjkGlyphs[mid].cp == cp) return &kCjkGlyphs[mid];
        if (kCjkGlyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static void draw_ascii(int x, int y, unsigned char c, uint16_t f, uint16_t b)
{
    if (c < 0x20 || c > 0x7E) c = '?';
    const unsigned char *glyph = kFont8x16[c - 0x20];
    for (int row = 0; row < 16; row++) {
        int py = y + row;
        if (py < 0 || py >= PANEL_H) continue;
        unsigned char bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            int px = x + col;
            if (px < 0 || px >= PANEL_W) continue;
            s_fb[py * PANEL_W + px] = (bits & (0x80 >> col)) ? f : b;
        }
    }
}

static void draw_cjk(int x, int y, const cjk_glyph_t *g, uint16_t f, uint16_t b)
{
    for (int row = 0; row < 16; row++) {
        int py = y + row;
        if (py < 0 || py >= PANEL_H) continue;
        uint16_t bits = g->rows[row];
        for (int col = 0; col < 16; col++) {
            int px = x + col;
            if (px < 0 || px >= PANEL_W) continue;
            s_fb[py * PANEL_W + px] = (bits & (0x8000 >> col)) ? f : b;
        }
    }
}

void panel_text(int x, int y, const char *text, uint16_t fg, uint16_t bg)
{
    const uint16_t f = sw(fg), b = sw(bg);
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = *p;
        int extra = 0;
        if (cp >= 0xF0) { cp &= 0x07; extra = 3; }
        else if (cp >= 0xE0) { cp &= 0x0F; extra = 2; }
        else if (cp >= 0xC0) { cp &= 0x1F; extra = 1; }
        p++;
        for (int i = 0; i < extra && *p; i++, p++) {
            cp = (cp << 6) | (*p & 0x3F);
        }
        if (cp < 0x80) {
            draw_ascii(x, y, (unsigned char)cp, f, b);
            x += 8;
        } else {
            const cjk_glyph_t *g = find_cjk((uint16_t)cp);
            if (g != NULL) {
                draw_cjk(x, y, g, f, b);
            }
            x += 16;   // keep the grid even when a glyph is missing
        }
    }
}

void panel_flush(void)
{
    static uint16_t *band[2];
    static int slot;
    if (band[0] == NULL) {
        size_t bytes = PANEL_W * PANEL_BAND * sizeof(uint16_t);
        band[0] = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        band[1] = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        if (band[0] == NULL || band[1] == NULL) return;
    }

    for (int y = 0; y < PANEL_H; y += PANEL_BAND) {
        int rows = PANEL_H - y;
        if (rows > PANEL_BAND) rows = PANEL_BAND;
        uint16_t *dst = band[slot];
        slot ^= 1;
        // The framebuffer is already big-endian, so this is a straight copy.
        memcpy(dst, s_fb + (size_t)y * PANEL_W, (size_t)rows * PANEL_W * sizeof(uint16_t));
        // Two alternating buffers plus trans_queue_depth = 1 mean this band's
        // buffer is idle by the time it is reused.
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, PANEL_W, y + rows, dst);
    }
}

void panel_color_bars(void)
{
    static const uint16_t colors[8] = {
        0x0000, 0xF800, 0x07E0, 0x001F, 0xFFFF, 0xFFE0, 0x07FF, 0xF81F,
    };
    static const char *names[8] = {"K", "R", "G", "B", "W", "Y", "C", "M"};

    for (int i = 0; i < 8; i++) {
        panel_fill_rect(i * 20, 0, 20, 128, colors[i]);
    }
    for (int i = 0; i < 8; i++) {
        uint16_t ink = (i == 0 || i == 3) ? 0xFFFF : 0x0000;
        panel_text(i * 20 + 6, 56, names[i], ink, colors[i]);
    }
    panel_flush();
}




