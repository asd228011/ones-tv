#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "audio.h"
#include "clock.h"
#include "diag.h"
#include "weather.h"
#include "panel.h"
#include "provision.h"
#include "tv.h"
#include "ui.h"

static const char *TAG = "ones_tv";

// Shown on the splash: without a serial console this is the only way to tell a
// crash apart from a power dip after a spontaneous reboot.
static void splash(const char *line1, const char *line2)
{
    panel_lock();
    panel_clear(0x0000);
    panel_fill_rect(0, 0, PANEL_WIDTH, 18, 0x0F00);
    panel_text(4, 1, "OneS TV", 0xFFFF, 0x0F00);
    panel_text(4, 40, line1, 0xFFFF, 0x0000);
    panel_text(4, 60, line2, 0xFFFF, 0x0000);
    char rst[24];
    snprintf(rst, sizeof(rst), "rst %s #%u", diag_reason_name(diag_reset_reason()),
             (unsigned)diag_boot_count());
    panel_text(4, 100, rst, 0x7BEF, 0x0000);
    panel_flush();
    panel_unlock();
    // An abnormal previous run leaves its reason on screen long enough to read
    // and photograph; a plain power-on does not need that.
    vTaskDelay(pdMS_TO_TICKS(diag_reset_reason() == ESP_RST_POWERON ? 1200 : 6000));
}

void app_main(void)
{
    ESP_LOGW(TAG, "boot, reset reason: %s", diag_reason_name(esp_reset_reason()));

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    diag_record_boot();

    if (!panel_init()) {
        ESP_LOGE(TAG, "panel init failed");
    }
    audio_init();
    ui_init();

        provision_init();

    char ssid[33] = {0}, pass[65] = {0};
    bool have = provision_load(ssid, sizeof(ssid), pass, sizeof(pass));
    if (have) {
        splash("connecting", ssid);
    } else {
        splash("no Wi-Fi set", "starting setup");
    }

    if (have && provision_connect(ssid, pass, 30000)) {
        ESP_LOGI(TAG, "network up, %s", provision_ip());
        clock_start();
        weather_start();
        ui_show_home();
        tv_start();
    } else {
        // Blocks forever: the setup access point owns the device now.
        char why[32];
        snprintf(why, sizeof(why), "m%d c%d s%d r%d a%d", provision_err_mode(),
                 provision_err_cfg(), provision_err_start(), provision_last_reason(),
                 provision_associated());
        panel_lock();
        panel_text(4, 80, why, 0xFD20, 0x0000);
        snprintf(why, sizeof(why), "pass %d", (int)strlen(pass));
        panel_text(4, 100, why, 0xFFFF, 0x0000);
        panel_flush();
        panel_unlock();
        vTaskDelay(pdMS_TO_TICKS(2500));
        provision_start_portal();
    }

    // From here the UI and video tasks own the panel.
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}






