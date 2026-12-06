# include <stdio.h>
# include <string.h>
# include <time.h>

# include "clock.h"
# include "esp_log.h"
# include "esp_netif_sntp.h"
# include "esp_sntp.h"

static const char *TAG = "clock";
static volatile bool s_synced;

void clock_start(void)
{
    // Shanghai time; the board ships to a CN household.
    setenv("TZ", "CST-8", 1);
    tzset();

    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    cfg.start = true;
    if (esp_netif_sntp_init(&cfg) == ESP_OK) {
        s_synced = true;
        ESP_LOGI(TAG, "sntp started");
    } else {
        ESP_LOGW(TAG, "sntp init failed");
    }
}

const char *clock_hhmm(void)
{
    static char buf[8] = "--:--";
    time_t now = 0;
    time(&now);
    struct tm tm;
    localtime_r(&now, &tm);
    // Before a sync the year is 1970; show dashes instead of nonsense.
    if (tm.tm_year < 120) {
        snprintf(buf, sizeof(buf), "--:--");
        return buf;
    }
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    return buf;
}

int clock_minute(void)
{
    time_t now = 0;
    time(&now);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year < 120) return -1;
    return tm.tm_hour * 60 + tm.tm_min;
}
