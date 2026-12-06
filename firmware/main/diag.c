#include "diag.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"

static const char *TAG = "diag";
static int s_reason;
static int s_prev;
static uint32_t s_boots;
static uint32_t s_min_heap = UINT32_MAX;
static int s_stuck = -2;

const char *diag_reason_name(int reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_EXT: return "ext";
    case ESP_RST_SW: return "sw";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deep";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "?";
    }
}

void diag_record_boot(void)
{
    s_reason = (int)esp_reset_reason();

    nvs_handle_t h;
    if (nvs_open("diag", NVS_READWRITE, &h) != ESP_OK) {
        s_prev = -1;
        return;
    }
    uint8_t prev = 0;
    uint32_t boots = 0;
    if (nvs_get_u8(h, "rst", &prev) == ESP_OK) s_prev = (int)prev;
    else s_prev = -1;
    nvs_get_u32(h, "boots", &boots);
    s_boots = boots + 1;
    int32_t stuck = -1;
    if (nvs_get_i32(h, "stuck", &stuck) == ESP_OK) s_stuck = (int)stuck;
    else s_stuck = -1;
    nvs_set_i32(h, "stuck", -1);   // consume the record
    nvs_set_u8(h, "rst", (uint8_t)s_reason);
    nvs_set_u32(h, "boots", s_boots);
    nvs_commit(h);
    nvs_close(h);

    ESP_LOGW(TAG, "boot #%u, last run ended with %s, this boot %s", (unsigned)s_boots,
             diag_reason_name(s_prev), diag_reason_name(s_reason));
}

int diag_reset_reason(void)
{
    return s_reason;
}

int diag_prev_reason(void)
{
    return s_prev;
}

uint32_t diag_boot_count(void)
{
    return s_boots;
}

void diag_sample_heap(void)
{
    uint32_t free_now = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (free_now < s_min_heap) s_min_heap = free_now;
}

void diag_note_stuck(int phase)
{
    nvs_handle_t h;
    if (nvs_open("diag", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "stuck", phase);
        nvs_commit(h);
        nvs_close(h);
    }
}

int diag_stuck_phase(void)
{
    return s_stuck;
}

uint32_t diag_min_heap(void)
{
    return s_min_heap == UINT32_MAX ? 0 : s_min_heap;
}
