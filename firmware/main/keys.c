#include "keys.h"

#include "driver/gpio.h"
#include "esp_timer.h"

#define PIN_A 13
#define PIN_B 12
#define PIN_L 11
#define PIN_R 10

#define DEBOUNCE_US 30000   // 30 ms

static int s_stable;         // last debounced level mask (bit set = pressed)
static int64_t s_last_change_us;
static int s_raw;

void keys_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_A) | (1ULL << PIN_B) | (1ULL << PIN_L) | (1ULL << PIN_R),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    s_stable = 0;
    s_raw = 0;
    s_last_change_us = esp_timer_get_time();
}

// Active high: a pressed key pulls its GPIO up.
static int read_pressed(void)
{
    int mask = 0;
    if (gpio_get_level(PIN_A)) mask |= KEY_A;
    if (gpio_get_level(PIN_B)) mask |= KEY_B;
    if (gpio_get_level(PIN_L)) mask |= KEY_L;
    if (gpio_get_level(PIN_R)) mask |= KEY_R;
    return mask;
}

int keys_down(void)
{
    return s_stable;
}

int keys_poll(void)
{
    int now = read_pressed();
    if (now != s_raw) {
        s_raw = now;
        s_last_change_us = esp_timer_get_time();
        return 0;
    }
    if (esp_timer_get_time() - s_last_change_us < DEBOUNCE_US) {
        return 0;
    }
    int pressed_now = now & ~s_stable;   // rising edges only
    s_stable = now;
    return pressed_now;
}

