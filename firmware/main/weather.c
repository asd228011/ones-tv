#include "weather.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "wx";
static char s_line[40] = "taiyuan --";
static volatile bool s_ok;

// The location can be overridden at runtime through the network server's CONFIG
// (set on its admin page), so changing city needs no new firmware.
static double s_lat = 37.87;
static double s_lon = 112.55;
static char s_city[20] = CONFIG_ONES_WX_CITY;
static volatile bool s_refresh;

void weather_set_location(double lat, double lon, const char *city)
{
    if (lat == s_lat && lon == s_lon && (city == NULL || strcmp(city, s_city) == 0)) return;
    s_lat = lat;
    s_lon = lon;
    if (city != NULL && city[0] != '\0') {
        snprintf(s_city, sizeof(s_city), "%s", city);
    }
    s_refresh = true;
}

static const char *condition(int code)
{
    if (code == 0) return "SUNNY";
    if (code <= 3) return "CLOUD";
    if (code == 45 || code == 48) return "FOG";
    if (code <= 57) return "DRIZZLE";
    if (code <= 67) return "RAIN";
    if (code <= 77) return "SNOW";
    if (code <= 82) return "SHOWER";
    if (code <= 86) return "SNOW";
    return "STORM";
}

static bool fetch(char *out, size_t out_len)
{
    char body[768];
    int used = 0;

    char url[192];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,weather_code", s_lat, s_lon);

    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 12000,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) return false;

    bool ok = false;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        int n = esp_http_client_read(c, body, sizeof(body) - 1);
        if (n > 0) {
            body[n] = '\0';
            used = n;
        }
        esp_http_client_close(c);
        ok = used > 0;
    }
    esp_http_client_cleanup(c);
    if (!ok) return false;

    // The response carries a "current_units" block first, whose values are
    // strings like "wmo code". Searching from the start picked that up and
    // turned every reading into code 0 = SUNNY, so start at "current".
    const char *cur = strstr(body, "\"current\":");
    if (cur == NULL) cur = body;
    const char *t = strstr(cur, "\"temperature_2m\":");
    const char *w = strstr(cur, "\"weather_code\":");
    if (t == NULL || w == NULL) return false;
    double temp = atof(t + 17);
    int code = atoi(w + 15);
    snprintf(out, out_len, "%s %dC %s", s_city, (int)(temp < 0 ? temp - 0.5 : temp + 0.5),
             condition(code));
    return true;
}

static void wx_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(8000));
    s_lat = atof(CONFIG_ONES_WX_LAT);
    s_lon = atof(CONFIG_ONES_WX_LON);
    int fails = 0;
    for (;;) {
        char line[40];
        if (fetch(line, sizeof(line))) {
            snprintf(s_line, sizeof(s_line), "%s", line);
            s_ok = true;
            fails = 0;
            ESP_LOGI(TAG, "%s", s_line);
        } else {
            if (fails < 6) fails++;
            ESP_LOGW(TAG, "fetch failed (%d)", fails);
        }
        // Ten minutes when healthy, backing off on failure; open-meteo is a
        // free service and the device only needs a rough picture. A location
        // change from the server wakes the loop early.
        int wait_s = s_ok ? 600 : (30 * (1 << fails));
        if (wait_s > 900) wait_s = 900;
        for (int elapsed = 0; elapsed < wait_s * 10; elapsed++) {
            vTaskDelay(pdMS_TO_TICKS(100));
            if (s_refresh) break;
        }
        if (s_refresh) {
            s_refresh = false;
            fails = 0;
        }
    }
}

void weather_start(void)
{
    // TLS handshakes need far more stack than a plain HTTP GET; 6 KB in a 4 KB
    // block overflowed and panicked the device every time the data was due.
    xTaskCreatePinnedToCore(wx_task, "wx", 12288, NULL, 2, NULL, 0);
}

const char *weather_line(void)
{
    return s_line;
}

