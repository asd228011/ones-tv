#include "tv.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "miniz.h"
#include "audio.h"
#include "weather.h"
#include "panel.h"
#include "ui.h"
#include "sdkconfig.h"

static const char *TAG = "tv";

// FAV1: one fixed 24-byte big-endian header, then the payload.
//   magic 4s | version u8 | kind u8 | flags u16 | session u32 | seq u32 |
//   pts_ms u32 | length u32
#define TV_HEADER_LEN 24
#define TV_MAGIC "FAV1"

enum {
    KIND_HELLO = 1,
    KIND_CONFIG = 2,
    KIND_PCM = 3,
    KIND_VIDEO = 4,   // indexed stripes, deflate-compressed, NOT jpeg
    KIND_END = 5,
    KIND_ERROR = 6,
    KIND_PALETTE = 7,
};

// Set on every video packet that continues the frame started earlier.
#define FLAG_VIDEO_CONTINUES 0x01

#define MAX_WIDTH 320
#define MAX_HEIGHT 240
#define MAX_STRIPE_ROWS 16

// Render every Nth frame. 1 = every frame; 2 halves the video work, which is
// the experiment for telling whether the video path is what starves the audio.
#define RENDER_EVERY 1   // every frame: skipping made audio worse, not better

typedef struct __attribute__((packed)) {
    uint8_t magic[4];
    uint8_t version;
    uint8_t kind;
    uint16_t flags;
    uint32_t session;
    uint32_t seq;
    uint32_t pts_ms;
    uint32_t length;
} tv_header_t;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

// Geometry and palette come from the server's CONFIG/palette packets.
static int s_w = 320, s_h = 180, s_stripe_rows = 12;
static uint8_t s_pal_r[256], s_pal_g[256], s_pal_b[256];
static uint16_t s_pal565[256];
static bool s_palette_ready;

static uint8_t *s_index;    // s_w * s_h bytes, one palette index per pixel
static uint8_t *s_stripe;   // s_w * s_stripe_rows bytes, one stripe inflated
static int s_frame_count;
static bool s_frame_pending;
static bool s_letterbox_cleared;
static int s_render_seen;
static volatile bool s_frame_ready;
static volatile int64_t s_last_packet_us;
static uint32_t s_render_us;
static uint32_t s_flush_us;
static uint32_t s_flush_max_us;
static uint32_t s_inflate_us;
static uint32_t s_recv_us;
static int s_window_pkts;
static int s_window_frames;
static int s_window_counted;
static int64_t s_window_start_ms;

// Channel list announced in CONFIG; switching reconnects with the chosen id in
// the HELLO instead of asking the server to change anything mid-stream.
#define MAX_CHANNELS 64
static char s_chan_id[MAX_CHANNELS][24];
static char s_chan_name[MAX_CHANNELS][48];
static volatile int s_chan_count;
static volatile int s_chan_index;
static volatile int s_fd = -1;

static int json_int(const char *json, const char *key, int fallback)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    return atoi(p);
}

static bool read_exact(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    while (len > 0) {
        int n = recv(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

static int tv_connect(void)
{
    struct addrinfo hints = {0}, *res = NULL;
    char port[8];
    snprintf(port, sizeof(port), "%d", CONFIG_ONES_SERVER_PORT);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(CONFIG_ONES_SERVER_HOST, port, &hints, &res) != 0 || res == NULL) {
        ESP_LOGW(TAG, "resolve failed for %s", CONFIG_ONES_SERVER_HOST);
        return -1;
    }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        ESP_LOGW(TAG, "connect %s:%d failed (errno %d)", CONFIG_ONES_SERVER_HOST,
                 CONFIG_ONES_SERVER_PORT, errno);
        close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    // Let the stack hold about a second of stream so a long render pass does
    // not immediately starve the audio path. The default window is ~5.7 KB,
    // which is only a few packets.
    int rcvbuf = 32 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    struct timeval later = {.tv_sec = 20, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &later, sizeof(later));
    return fd;
}

static bool send_packet(int fd, uint8_t kind, uint32_t session, uint32_t seq, uint32_t pts,
                        const void *payload, size_t len)
{
    uint8_t hdr[TV_HEADER_LEN];
    memcpy(hdr, TV_MAGIC, 4);
    hdr[4] = 1;
    hdr[5] = kind;
    hdr[6] = 0;
    hdr[7] = 0;
    uint32_t fields[4] = {session, seq, pts, (uint32_t)len};
    for (int i = 0; i < 4; i++) {
        hdr[8 + i * 4] = (uint8_t)(fields[i] >> 24);
        hdr[9 + i * 4] = (uint8_t)(fields[i] >> 16);
        hdr[10 + i * 4] = (uint8_t)(fields[i] >> 8);
        hdr[11 + i * 4] = (uint8_t)fields[i];
    }
    if (send(fd, hdr, sizeof(hdr), 0) != (int)sizeof(hdr)) return false;
    if (len > 0 && send(fd, payload, len, 0) != (int)len) return false;
    return true;
}

static void alloc_buffers(void)
{
    size_t index_bytes = (size_t)s_w * s_h;
    size_t stripe_bytes = (size_t)s_w * s_stripe_rows;
    if (s_index != NULL) free(s_index);
    if (s_stripe != NULL) free(s_stripe);
    s_index = heap_caps_malloc(index_bytes, MALLOC_CAP_SPIRAM);
    s_stripe = heap_caps_malloc(stripe_bytes, MALLOC_CAP_SPIRAM);
    if (s_index == NULL || s_stripe == NULL) {
        ESP_LOGE(TAG, "out of memory for %dx%d frame", s_w, s_h);
    }
    if (s_index != NULL) memset(s_index, 0, index_bytes);
}

static unsigned hex4(const char *p)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
    }
    return v;
}

// The server sends the channel list as JSON with \uXXXX escapes, so names have
// to be decoded before they can be drawn.
static void json_unescape(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    while (*in && o + 4 < out_len) {
        if (in[0] == '\\' && in[1] == 'u' && in[2] && in[3] && in[4] && in[5]) {
            unsigned cp = hex4(in + 2);
            in += 6;
            if (cp < 0x80) {
                out[o++] = (char)cp;
            } else if (cp < 0x800) {
                out[o++] = (char)(0xC0 | (cp >> 6));
                out[o++] = (char)(0x80 | (cp & 0x3F));
            } else {
                out[o++] = (char)(0xE0 | (cp >> 12));
                out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                out[o++] = (char)(0x80 | (cp & 0x3F));
            }
        } else if (in[0] == '\\' && in[1] != '\0') {
            out[o++] = in[1];
            in += 2;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = '\0';
}

// The server also announces the weather location, so the admin page can change
// city without new firmware.
static void parse_wx(const char *json)
{
    const char *p = strstr(json, "\"wx\":{");
    if (p == NULL) return;
    const char *lat = strstr(p, "\"lat\":");
    const char *lon = strstr(p, "\"lon\":");
    if (lat == NULL || lon == NULL) return;
    double la = atof(lat + 6);
    double lo = atof(lon + 6);
    if (la < -90.0 || la > 90.0 || lo < -180.0 || lo > 180.0) return;
    char nm[20] = {0};
    const char *city = strstr(p, "\"city\":\"");
    if (city != NULL) {
        const char *s2 = city + 8;
        const char *e2 = strchr(s2, '"');
        size_t n = e2 ? (size_t)(e2 - s2) : 0;
        if (n >= sizeof(nm)) n = sizeof(nm) - 1;
        memcpy(nm, s2, n);
        nm[n] = '\0';
    }
    weather_set_location(la, lo, nm);
}

static void parse_channels(const char *json)
{
    const char *cursor = strstr(json, "\"channel_list\"");
    if (cursor == NULL) return;
    int n = 0;
    while (n < MAX_CHANNELS) {
        const char *id = strstr(cursor, "\"id\":\"");
        if (id == NULL) break;
        id += 6;
        const char *ide = strchr(id, '"');
        if (ide == NULL) break;
        size_t idlen = (size_t)(ide - id);
        if (idlen >= sizeof(s_chan_id[0])) idlen = sizeof(s_chan_id[0]) - 1;
        memcpy(s_chan_id[n], id, idlen);
        s_chan_id[n][idlen] = '\0';

        // The name key belongs to *this* entry, so search from the id's closing
        // quote onward and move the cursor past the name afterwards. Searching
        // from the previous entry's id picked up the previous name instead and
        // shifted every label by one.
        s_chan_name[n][0] = '\0';
        const char *nm = strstr(ide, "\"name\":\"");
        if (nm != NULL) {
            nm += 8;
            const char *nme = strchr(nm, '"');
            if (nme != NULL) {
                size_t nl = (size_t)(nme - nm);
                char raw[96];
                if (nl >= sizeof(raw)) nl = sizeof(raw) - 1;
                memcpy(raw, nm, nl);
                raw[nl] = '\0';
                json_unescape(raw, s_chan_name[n], sizeof(s_chan_name[0]));
                cursor = nme + 1;
            } else {
                cursor = ide + 1;
            }
        } else {
            strncpy(s_chan_name[n], s_chan_id[n], sizeof(s_chan_name[0]) - 1);
            cursor = ide + 1;
        }
        n++;
    }
    parse_wx(json);
    if (n > 0) {
        s_chan_count = n;
        if (s_chan_index >= n) s_chan_index = 0;
        ESP_LOGI(TAG, "%d channels, current %s", n, s_chan_id[s_chan_index]);
    }
}

int tv_channel_count(void)
{
    return s_chan_count;
}

int tv_find_channel(const char *id)
{
    for (int i = 0; i < s_chan_count; i++) {
        if (strcmp(s_chan_id[i], id) == 0) return i;
    }
    return -1;
}

const char *tv_channel_name(int index)
{
    if (index < 0 || index >= s_chan_count) return "";
    return s_chan_name[index];
}

const char *tv_channel_label(int index)
{
    if (index < 0 || index >= s_chan_count) return "";
    return s_chan_id[index];
}

int tv_current_channel(void)
{
    return s_chan_index;
}

void tv_select_channel(int index)
{
    if (index < 0 || index >= s_chan_count || index == s_chan_index) return;
    s_chan_index = index;
    int fd = s_fd;
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    ESP_LOGI(TAG, "select %s", s_chan_id[s_chan_index]);
}

void tv_switch_channel(int delta)
{
    int n = s_chan_count;
    if (n <= 0) return;
    s_chan_index = (s_chan_index + delta + n) % n;
    int fd = s_fd;
    if (fd >= 0) shutdown(fd, SHUT_RDWR);   // wake the blocked reader
    ESP_LOGI(TAG, "switch to %s", s_chan_id[s_chan_index]);
}

static void handle_config(const char *json, size_t len)
{
    char buf[3072];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    memcpy(buf, json, n);
    buf[n] = '\0';

    int w = json_int(buf, "width", s_w);
    int h = json_int(buf, "height", s_h);
    int rows = json_int(buf, "stripe_rows", s_stripe_rows);
    if (w <= 0 || w > MAX_WIDTH || h <= 0 || h > MAX_HEIGHT || rows <= 0 ||
        rows > MAX_STRIPE_ROWS) {
        ESP_LOGW(TAG, "refusing geometry %dx%d rows=%d", w, h, rows);
        return;
    }
    if (w != s_w || h != s_h || rows != s_stripe_rows || s_index == NULL) {
        s_w = w;
        s_h = h;
        s_stripe_rows = rows;
        alloc_buffers();
    }
    ESP_LOGI(TAG, "CONFIG %dx%d, %d-row stripes, %d stripes", s_w, s_h, s_stripe_rows,
             s_h / s_stripe_rows);
    parse_channels(buf);
}

static void handle_palette(const uint8_t *p, size_t len)
{
    if (len < 512) {
        ESP_LOGW(TAG, "palette packet too short: %u", (unsigned)len);
        return;
    }
    for (int i = 0; i < 256; i++) {
        uint16_t v = be16(p + i * 2);   // big-endian RGB565
        int r5 = (v >> 11) & 0x1F;
        int g6 = (v >> 5) & 0x3F;
        int b5 = v & 0x1F;
        s_pal_r[i] = (uint8_t)((r5 << 3) | (r5 >> 2));
        s_pal_g[i] = (uint8_t)((g6 << 2) | (g6 >> 4));
        s_pal_b[i] = (uint8_t)((b5 << 3) | (b5 >> 2));
        s_pal565[i] = (uint16_t)((v >> 8) | (v << 8));   // framebuffer is big-endian
    }
    s_palette_ready = true;
    ESP_LOGI(TAG, "palette received");
}

// 320x180 indexed -> 160x90 RGB565 by averaging each 2x2 block, centred on the
// 160x128 panel. Averaging the 8-bit components first avoids banding that
// point sampling shows on gradients. Writes rows straight into the framebuffer:
// per-pixel bounds checks and a full-screen clear cost more than the scaling.
bool tv_render_frame(void)
{
    if (!s_frame_ready || !s_palette_ready || s_index == NULL) return false;
    s_frame_ready = false;
    panel_lock();
#if RENDER_EVERY > 1
    // Video is still decoded; only the compose+flush pass is skipped.
    if (s_render_seen++ % RENDER_EVERY != 0) { panel_unlock(); return false; }
#endif
    int64_t t0 = esp_timer_get_time();

    // 1:1 when the server renders 160-wide (the preferred geometry), 2:1 when
    // it sends 320-wide.
    int scale = s_w / PANEL_WIDTH;
    if (scale < 1) scale = 1;
    const int out_w = s_w / scale;
    const int out_h = s_h / scale;
    const int ox = (PANEL_WIDTH - out_w) / 2;
    const int oy = (PANEL_HEIGHT - out_h) / 2;
    uint16_t *fb = panel_framebuffer();

    // The letterbox rows never change, so paint them once.
    if (!s_letterbox_cleared) {
        for (int y = 0; y < PANEL_HEIGHT; y++) {
            if (y >= oy && y < oy + out_h) continue;
            uint16_t *row = fb + (size_t)y * PANEL_WIDTH;
            for (int x = 0; x < PANEL_WIDTH; x++) row[x] = 0x0000;
        }
        s_letterbox_cleared = true;
    }

    if (scale == 1) {
        for (int y = 0; y < out_h; y++) {
            uint16_t *dst = fb + (size_t)(oy + y) * PANEL_WIDTH + ox;
            const uint8_t *src = s_index + (size_t)y * s_w;
            for (int x = 0; x < out_w; x++) dst[x] = s_pal565[src[x]];
        }
    } else {
        for (int y = 0; y < out_h; y++) {
            uint16_t *dst = fb + (size_t)(oy + y) * PANEL_WIDTH + ox;
            const uint8_t *row0 = s_index + (size_t)(y * 2) * s_w;
            const uint8_t *row1 = row0 + s_w;
            for (int x = 0; x < out_w; x++) {
                int a = row0[x * 2], b = row0[x * 2 + 1];
                int c = row1[x * 2], d = row1[x * 2 + 1];
                int r = (s_pal_r[a] + s_pal_r[b] + s_pal_r[c] + s_pal_r[d]) >> 2;
                int g = (s_pal_g[a] + s_pal_g[b] + s_pal_g[c] + s_pal_g[d]) >> 2;
                int bl = (s_pal_b[a] + s_pal_b[b] + s_pal_b[c] + s_pal_b[d]) >> 2;
                uint16_t c565 = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (bl >> 3));
                dst[x] = (uint16_t)((c565 >> 8) | (c565 << 8));
            }
        }
    }
    ui_note_frame();
    s_render_us += (uint32_t)(esp_timer_get_time() - t0);
    ui_draw();
    int64_t tf = esp_timer_get_time();
    panel_flush();
    panel_unlock();
    uint32_t fus = (uint32_t)(esp_timer_get_time() - tf);
    s_flush_us += fus;
    if (fus > s_flush_max_us) s_flush_max_us = fus;
    s_frame_count++;
    s_window_frames++;
    s_window_counted += 1;

#if CONFIG_ONES_DEBUG_HUD
    // Once a second, report the real frame rate and where the time goes. The
    // video is painted over this line every frame, so it is a bring-up tool,
    // not something to leave enabled.
    int64_t now = esp_timer_get_time() / 1000;
    if (s_window_start_ms == 0) s_window_start_ms = now;
    if (now - s_window_start_ms >= 1000) {
        char txt[64];
        int fps = (int)((s_window_frames * 1000) / (now - s_window_start_ms));
        int ms = s_window_counted ? (int)(s_render_us / s_window_counted / 1000) : 0;
        int fms = s_window_counted ? (int)(s_flush_us / s_window_counted / 1000) : 0;
        snprintf(txt, sizeof(txt), "fps%d w%d i%d r%d f%d", fps,
                 (int)(s_recv_us / 1000 / (fps ? fps : 1)),
                 (int)(s_inflate_us / 1000 / (fps ? fps : 1)), ms, fms);
        panel_text(2, 1, txt, 0x07E0, 0x0000);
        panel_flush();
        ESP_LOGI(TAG, "%s", txt);
        s_window_start_ms = now;
        s_window_frames = 0;
        s_window_counted = 0;
        s_render_us = 0;
        s_flush_us = 0;
        s_flush_max_us = 0;
        s_inflate_us = 0;
        s_recv_us = 0;
    }
#endif
    return true;
}

// Payload: [u8 first_stripe][u8 stripe_count][u16 BE length x count][zlib data...]
// A zero length means that stripe did not change and keeps its previous pixels.
static void handle_video(const uint8_t *p, size_t len)
{
    if (len < 2 || s_index == NULL) return;
    int first = p[0];
    int count = p[1];
    if (count <= 0 || len < (size_t)(2 + 2 * count)) return;
    if (first + count > s_h / s_stripe_rows) return;

    const uint8_t *table = p + 2;
    const uint8_t *data = p + 2 + 2 * count;
    size_t remain = len - 2 - 2 * count;
    const size_t stripe_bytes = (size_t)s_w * s_stripe_rows;

    for (int i = 0; i < count; i++) {
        int clen = be16(table + 2 * i);
        int stripe = first + i;
        if (clen == 0) continue;               // unchanged stripe
        if ((size_t)clen > remain) break;
        int64_t ti = esp_timer_get_time();
        size_t got = tinfl_decompress_mem_to_mem(
            s_stripe, stripe_bytes, data, (size_t)clen,
            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
            ESP_LOGW(TAG, "inflate failed on stripe %d (%d bytes)", stripe, clen);
        } else {
            size_t n = got < stripe_bytes ? got : stripe_bytes;
            memcpy(s_index + (size_t)stripe * s_stripe_rows * s_w, s_stripe, n);
        }
        s_inflate_us += (uint32_t)(esp_timer_get_time() - ti);
        data += clen;
        remain -= (size_t)clen;
    }
}

static void tv_session(int fd)
{
    char hello[96];
    if (s_chan_count > 0) {
        snprintf(hello, sizeof(hello), "{\"version\":1,\"channel\":\"%s\"}",
                 s_chan_id[s_chan_index]);
    } else {
        snprintf(hello, sizeof(hello), "{\"version\":1}");
    }
    if (!send_packet(fd, KIND_HELLO, 0, 0, 0, hello, strlen(hello))) {
        ESP_LOGW(TAG, "HELLO send failed");
        return;
    }
    ESP_LOGI(TAG, "HELLO sent to %s:%d", CONFIG_ONES_SERVER_HOST, CONFIG_ONES_SERVER_PORT);

    uint8_t *buf = heap_caps_malloc(24 * 1024, MALLOC_CAP_SPIRAM);
    if (buf == NULL) return;

    for (;;) {
        int64_t tr = esp_timer_get_time();
        uint8_t hdr[TV_HEADER_LEN];
        if (!read_exact(fd, hdr, sizeof(hdr))) break;
        ui_note_frame();
        if (memcmp(hdr, TV_MAGIC, 4) != 0) {
            ESP_LOGW(TAG, "bad magic, dropping session");
            break;
        }
        uint8_t kind = hdr[5];
        uint16_t flags = be16(hdr + 6);
        uint32_t length = be32(hdr + 20);
        if (length > 24 * 1024) {
            ESP_LOGW(TAG, "packet of %u bytes is too large", (unsigned)length);
            break;
        }
        if (length > 0 && !read_exact(fd, buf, length)) break;
        s_last_packet_us = esp_timer_get_time();
        s_recv_us += (uint32_t)(esp_timer_get_time() - tr);
        s_window_pkts++;

        switch (kind) {
        case KIND_CONFIG:
            handle_config((const char *)buf, length);
            break;
        case KIND_PALETTE:
            handle_palette(buf, length);
            break;
        case KIND_VIDEO:
            // Every packet without the continue flag starts a frame, so the
            // previous frame is complete and can be shown.
            if ((flags & FLAG_VIDEO_CONTINUES) == 0) {
                if (s_frame_pending) s_frame_ready = true;
                s_frame_pending = true;
            }
            handle_video(buf, length);
            break;
        case KIND_PCM:
            // Sound belongs to the playing page only; browsing the menu
            // should be silent.
            if (ui_page() == UI_PLAYING) {
                audio_note_packet();
                audio_play_adpcm_block(buf, length);
            }
            break;
        case KIND_ERROR:
            ESP_LOGW(TAG, "server error: %.*s", (int)length, (const char *)buf);
            break;
        case KIND_END:
            ESP_LOGI(TAG, "server ended the session");
            free(buf);
            return;
        default:
            break;
        }
    }
    free(buf);
}

static volatile bool s_paused;

void tv_pause(void)
{
    s_paused = true;
    if (s_fd >= 0) shutdown(s_fd, 0);   // wake the blocking recv
}

void tv_resume(void)
{
    s_paused = false;
}

static void tv_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "tv task: internal free %u, psram free %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    // Wait until the panel and the heap are usable.
    vTaskDelay(pdMS_TO_TICKS(500));
    for (;;) {
        ui_note_frame();
        int fd = tv_connect();
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        s_fd = fd;
        // Television: 24 kHz (the ADPCM path resamples to it) and a shallow queue
        // so the sound follows the picture.
        audio_set_output_rate(24000);
        audio_set_prefill(4);
        audio_flush();
        tv_session(fd);
        s_fd = -1;
        close(fd);
        ESP_LOGW(TAG, "session ended, reconnecting");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

bool tv_frame_ready(void);

int64_t tv_last_packet_us(void)
{
    return s_last_packet_us;
}

void tv_start(void)
{
    xTaskCreatePinnedToCore(tv_task, "tv", 24576, NULL, 5, NULL, 0);
}



























