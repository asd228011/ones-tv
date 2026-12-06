#include "audio.h"

#include <string.h>

#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "audio";

// AlphaPi One S audio coprocessor link (radio_config.h in the 4in1 firmware).
#define N32_UART UART_NUM_1
#define N32_TX_GPIO 3
#define N32_RX_GPIO 0
#define N32_BAUD 460800   // the chip does not answer above this

#define REG_AUDIO_CTRL 0x10
#define REG_VOLUME 0x14
#define REG_STREAM 0x15
#define PREFIX_WRITE 0x90
#define ACK_WRITE 0x91
#define MAX_PAYLOAD 200    // the chip takes at most this per command; more is dropped

#define OUT_RATE 24000   // the N32 only runs its I2S at this rate
#define IN_RATE 16000
#define BLOCK_IN_SAMPLES 640                 // 40 ms at 16 kHz
#define BLOCK_OUT_BYTES 960                  // 40 ms at 24 kHz, 8-bit
#define QUEUE_SLOTS 96      // 3.84 s of slack (PSRAM)
// 960 ms: the radio page showed the queue sitting at depth 1, which leaves
// nothing to absorb network jitter. A full second of slack costs latency
// but makes playback continuous, which is what a radio needs.
static volatile int s_prefill = 4;   // blocks to queue before starting

static uint8_t *s_slots;
static volatile int s_head, s_tail;
static SemaphoreHandle_t s_queued;
static volatile bool s_streaming;
static volatile int s_out_rate_hz = 24000;
static volatile int64_t s_last_write_us;
static volatile int s_volume = 80;
static volatile int s_blocks_ok, s_blocks_dropped, s_cmd_fail, s_stream_starts;
static volatile int s_pkt_gap_ms_max, s_underruns, s_write_ms_max, s_full_events;
static volatile int64_t s_pkt_last_us, s_block_last_us;
static volatile bool s_last_ok;
static volatile uint8_t s_last_reg;
static volatile uint8_t s_last_ack[3];

static const int16_t kStep[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
};
static const int8_t kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static uint8_t checksum(const uint8_t *d, size_t n)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < n; i++) sum = (uint8_t)(sum + d[i]);
    return sum;
}

// Command frame: 0x90 | reg | len | payload | checksum. The chip answers with
// 0x91 | reg | accepted, where accepted is how many payload bytes it took this
// time (0 means "buffer full, retry").
static bool n32_command(uint8_t reg, const uint8_t *payload, size_t len, uint8_t *accepted)
{
    if (len > MAX_PAYLOAD) return false;
    uint8_t frame[MAX_PAYLOAD + 4];
    frame[0] = PREFIX_WRITE;
    frame[1] = reg;
    frame[2] = (uint8_t)len;
    if (len) memcpy(frame + 3, payload, len);
    frame[3 + len] = checksum(frame, 3 + len);

    if (uart_write_bytes(N32_UART, frame, 4 + len) != (int)(4 + len)) return false;

    // The chip answers within a couple of milliseconds; waiting longer only
    // stretches every 200-byte frame, and five frames make one 40 ms block.
    uint8_t ack[3];
    int got = uart_read_bytes(N32_UART, ack, 3, pdMS_TO_TICKS(8));
    s_last_reg = reg;
    if (got > 0) { s_last_ack[0] = ack[0]; s_last_ack[1] = (got > 1) ? ack[1] : 0; s_last_ack[2] = (got > 2) ? ack[2] : 0; }
    s_last_ok = (got == 3 && ack[0] == ACK_WRITE && ack[1] == reg);
    if (got != 3 || ack[0] != ACK_WRITE || ack[1] != reg) {
        s_cmd_fail++;
        return false;
    }
    if (accepted) *accepted = ack[2];
    return true;
}

// 44-byte WAV header declaring 24000 Hz / 8-bit / mono. The coprocessor treats
// this as the start of a playback session; a gap of more than about half a
// second ends the session, so it is re-sent when streaming resumes.
static bool n32_start_stream(void)
{
    // Order verified on hardware by the 4in1 driver: volume, stop recording,
    // then the stream header. Writing 0 to the audio-control register first
    // resets the audio path and can swallow the volume setting.
    const uint8_t level = 6;           // (100 % * 6 + 50) / 100
    (void)n32_command(REG_VOLUME, &level, 1, NULL);
    const uint8_t stop_record = 0;
    (void)n32_command(REG_AUDIO_CTRL, &stop_record, 1, NULL);

    // The rate is chosen at runtime: radio runs at 16 kHz so the UART link keeps
    // headroom, television audio at 24 kHz.
    const uint32_t rate = (uint32_t)s_out_rate_hz;
    uint8_t header[44] = {
        'R', 'I', 'F', 'F', 0xff, 0xff, 0xff, 0xff,
        'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
        16, 0, 0, 0,
        1, 0,                          // PCM
        1, 0,                          // mono
        0, 0, 0, 0,                    // sample rate, filled below
        0, 0, 0, 0,                    // byte rate, filled below
        1, 0,                          // block align
        8, 0,                          // bits per sample
        'd', 'a', 't', 'a', 0xff, 0xff, 0xff, 0xff,
    };
    header[24] = (uint8_t)rate;
    header[25] = (uint8_t)(rate >> 8);
    header[26] = (uint8_t)(rate >> 16);
    header[27] = (uint8_t)(rate >> 24);
    header[28] = header[24];
    header[29] = header[25];
    header[30] = header[26];
    header[31] = header[27];
    return n32_command(REG_STREAM, header, sizeof(header), NULL);
}

void audio_note_packet(void)
{
    int64_t now = esp_timer_get_time();
    if (s_pkt_last_us != 0) {
        int gap = (int)((now - s_pkt_last_us) / 1000);
        if (gap > s_pkt_gap_ms_max) s_pkt_gap_ms_max = gap;
    }
    s_pkt_last_us = now;
}

static void n32_write_pcm(const uint8_t *data, size_t len)
{
    int64_t started = esp_timer_get_time();
    if (!s_streaming) {
        if (!n32_start_stream()) {
            ESP_LOGW(TAG, "stream start failed");
            return;
        }
        s_streaming = true;
        s_stream_starts++;
        s_last_write_us = esp_timer_get_time();
    } else if (esp_timer_get_time() - s_last_write_us > 400000) {
        // The chip dropped the session during the gap; reopen it.
        if (n32_start_stream()) {
            ESP_LOGI(TAG, "stream restarted after gap");
        }
    }

    size_t sent = 0;
    int stalls = 0;
    while (sent < len) {
        size_t n = len - sent;
        if (n > MAX_PAYLOAD) n = MAX_PAYLOAD;
        uint8_t accepted = 0;
        if (!n32_command(REG_STREAM, data + sent, n, &accepted)) {
            ESP_LOGW(TAG, "PCM write failed at %u/%u", (unsigned)sent, (unsigned)len);
            s_streaming = false;
            return;
        }
        if (accepted == 0) {
            // The chip has no room. Waiting makes us fall further behind, so
            // after a few short waits drop the rest of this block instead: the
            // audio then follows the chip's own clock instead of drifting.
            s_full_events++;
            if (++stalls > 5) {
                s_blocks_dropped++;
                stalls = 0;
                return;
            }
            vTaskDelay(1);
            continue;
        }
        stalls = 0;
        sent += accepted < (n) ? accepted : n;
    }
    s_last_write_us = esp_timer_get_time();

    int64_t now = esp_timer_get_time();
    int took_ms = (int)((now - started) / 1000);
    if (took_ms > s_write_ms_max) s_write_ms_max = took_ms;
    if (s_block_last_us != 0) {
        int gap = (int)((now - s_block_last_us) / 1000);
        // A block carries 40 ms of sound; a longer gap here means we starved
        // the chip, which is heard as a click or a stutter.
        if (gap > 60) s_underruns++;
    }
    s_block_last_us = now;
}

static void audio_task(void *arg)
{
    (void)arg;
    // The 4in1 driver waits two seconds after bringing UART1 up; the chip does
    // not answer register writes before that.
    vTaskDelay(pdMS_TO_TICKS(2000));

    // Jitter buffer, like the old firmware's radio: do not start feeding until
    // a few blocks are queued, and refill from empty instead of trickling one
    // block at a time. Feeding straight through made every network hiccup
    // audible because the queue was always at depth 1.
    bool playing = false;
    for (;;) {
        int depth = (s_head - s_tail + QUEUE_SLOTS) % QUEUE_SLOTS;
        if (depth == 0) {
            playing = false;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!playing && depth < s_prefill) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        playing = true;
        int slot = s_tail;
        n32_write_pcm(s_slots + (size_t)slot * BLOCK_OUT_BYTES, BLOCK_OUT_BYTES);
        s_tail = (slot + 1) % QUEUE_SLOTS;
    }
}

void audio_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = N32_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(N32_UART, 8192, 8192, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(N32_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(N32_UART, N32_TX_GPIO, N32_RX_GPIO, UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));

    s_slots = heap_caps_malloc(QUEUE_SLOTS * BLOCK_OUT_BYTES, MALLOC_CAP_SPIRAM);
    if (s_slots == NULL) {
        ESP_LOGE(TAG, "no room for the audio queue");
        return;
    }
    s_queued = xSemaphoreCreateCounting(QUEUE_SLOTS, 0);
    xTaskCreatePinnedToCore(audio_task, "audio", 6144, NULL, 6, NULL, 0);
    ESP_LOGI(TAG, "N32 audio up: %d Hz 8-bit mono, %d slots", OUT_RATE, QUEUE_SLOTS);
}

bool audio_play_adpcm_block(const uint8_t *block, size_t len)
{
    if (block == NULL || len < 5 || s_slots == NULL) return false;

    int pred = (int)(int16_t)(((uint16_t)block[0] << 8) | block[1]);
    int index = block[2];
    if (index > 88) index = 88;

    int16_t pcm[BLOCK_IN_SAMPLES];
    int n = 0;
    for (size_t i = 4; i < len && n < BLOCK_IN_SAMPLES; i++) {
        uint8_t byte = block[i];
        for (int half = 0; half < 2 && n < BLOCK_IN_SAMPLES; half++) {
            int nib = half == 0 ? (byte & 0x0F) : (byte >> 4);
            int step = kStep[index];
            int diff = step >> 3;
            if (nib & 1) diff += step >> 2;
            if (nib & 2) diff += step >> 1;
            if (nib & 4) diff += step;
            pred += (nib & 8) ? -diff : diff;
            if (pred > 32767) pred = 32767;
            if (pred < -32768) pred = -32768;
            index += kIndex[nib];
            if (index < 0) index = 0;
            if (index > 88) index = 88;
            pcm[n++] = (int16_t)pred;
        }
    }
    if (n == 0) return false;

    int in = s_head;
    int next = (in + 1) % QUEUE_SLOTS;
    if (next == s_tail) {
        // Queue full: drop the oldest block instead of the newest so the
        // playback stays close to live instead of falling further behind.
        s_tail = (s_tail + 1) % QUEUE_SLOTS;
        xSemaphoreTake(s_queued, 0);
        s_blocks_dropped++;
    }

    uint8_t *out = s_slots + (size_t)in * BLOCK_OUT_BYTES;
#if OUT_RATE == IN_RATE
    // The stream is already at the output rate: no resampling, just the
    // 16-bit signed -> 8-bit unsigned conversion with silence at 128.
    for (int j = 0; j < BLOCK_OUT_BYTES; j++) {
        int v = (j < n) ? pcm[j] : 0;
        v = (v * s_volume) / 100;
        out[j] = (uint8_t)((v + 32768) >> 8);
    }
#else
    for (int j = 0; j < BLOCK_OUT_BYTES; j++) {
        int pos = j * 2;
        int idx = pos / 3;
        int frac = pos % 3;
        int a = (idx < n) ? pcm[idx] : pcm[n - 1];
        int b = (idx + 1 < n) ? pcm[idx + 1] : a;
        int v = a + ((b - a) * frac) / 3;
        v = (v * s_volume) / 100;
        out[j] = (uint8_t)((v + 32768) >> 8);
    }
#endif
    s_head = next;
    s_blocks_ok++;
    xSemaphoreGive(s_queued);
    return true;
}

// Raw PCM path for the on-device radio decoder: samples arrive in arbitrary
// sizes, so they are packed into the same 40 ms blocks the stream path uses.
// Volume is applied here because the chip's register is left alone once a
// stream is running.
static uint8_t s_partial[BLOCK_OUT_BYTES];
static size_t s_partial_len;

bool audio_push_pcm(const uint8_t *pcm, size_t len)
{
    if (pcm == NULL || len == 0 || s_slots == NULL) return false;

    int vol = s_volume;
    size_t off = 0;
    while (off < len) {
        size_t take = (size_t)BLOCK_OUT_BYTES - s_partial_len;
        if (take > len - off) take = len - off;
        memcpy(s_partial + s_partial_len, pcm + off, take);
        s_partial_len += take;
        off += take;

        if (s_partial_len < (size_t)BLOCK_OUT_BYTES) continue;

        if (vol != 100) {
            for (int i = 0; i < BLOCK_OUT_BYTES; i++) {
                int v = ((int)s_partial[i] - 128) * vol / 100 + 128;
                s_partial[i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        }

        int in = s_head;
        int next = (in + 1) % QUEUE_SLOTS;
        if (next == s_tail) {
            s_tail = (s_tail + 1) % QUEUE_SLOTS;
            xSemaphoreTake(s_queued, 0);
            s_blocks_dropped++;
        }
        memcpy(s_slots + (size_t)in * BLOCK_OUT_BYTES, s_partial, BLOCK_OUT_BYTES);
        s_head = next;
        s_blocks_ok++;
        s_partial_len = 0;
    }
    return true;
}

void audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
}

void audio_set_output_rate(int hz)
{
    if (hz < 8000) hz = 8000;
    if (hz > 48000) hz = 48000;
    if (hz == s_out_rate_hz) return;
    s_out_rate_hz = hz;
    s_streaming = false;   // the header must be re-sent with the new rate
}

void audio_set_prefill(int blocks)
{
    if (blocks < 1) blocks = 1;
    if (blocks > QUEUE_SLOTS - 1) blocks = QUEUE_SLOTS - 1;
    s_prefill = blocks;
}

void audio_flush(void)
{
    // Dropping the queue is what stops the old channel's sound immediately;
    // otherwise a deep buffer keeps playing for seconds after a switch.
    s_tail = s_head;
    while (xSemaphoreTake(s_queued, 0) == pdTRUE) {
    }
}

int audio_get_volume(void)
{
    return s_volume;
}

void audio_get_stats(audio_stats_t *out)
{
    if (out == NULL) return;
    out->blocks_ok = s_blocks_ok;
    out->blocks_dropped = s_blocks_dropped;
    out->queue_depth = (s_head - s_tail + QUEUE_SLOTS) % QUEUE_SLOTS;
    out->cmd_fail = s_cmd_fail;
    out->stream_starts = s_stream_starts;
    out->volume = s_volume;
    out->streaming = s_streaming;
    out->last_ok = s_last_ok;
    out->last_reg = s_last_reg;
    out->ack[0] = s_last_ack[0];
    out->ack[1] = s_last_ack[1];
    out->ack[2] = s_last_ack[2];
    out->pkt_gap_ms_max = s_pkt_gap_ms_max;
    out->underruns = s_underruns;
    out->write_ms_max = s_write_ms_max;
    out->full_events = s_full_events;
}










