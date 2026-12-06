#include "provision.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"
#include "lwip/ip4_addr.h"
#include "nvs_flash.h"
#include "panel.h"
#include "sdkconfig.h"

static const char *TAG = "prov";

#define NVS_NAMESPACE "wifi"
#define AP_SSID "OneS-TV"
#define AP_PASS "12345678"

static EventGroupHandle_t s_events;
#define CONNECTED_BIT BIT0
static char s_ip[16];
static volatile int s_last_reason = -1;
static volatile int s_err_mode, s_err_cfg, s_err_start;
static volatile int s_associated;

static bool s_initialised;

void provision_init(void)
{
    if (s_initialised) return;
    s_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    s_initialised = true;
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        // The driver does not associate on its own: starting the station only
        // makes it scan-and-idle until esp_wifi_connect() is called. Forgetting
        // this made every join time out with no event at all.
        ESP_LOGI(TAG, "station started, connecting");
        esp_wifi_connect();
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        s_last_reason = d ? d->reason : -2;
        ESP_LOGW(TAG, "disconnected, reason %d", s_last_reason);
        s_ip[0] = '\0';
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        ESP_LOGI(TAG, "got ip %s", s_ip);
        xEventGroupSetBits(s_events, CONNECTED_BIT);
    }
}

bool provision_load(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    nvs_handle_t h;
    bool found = false;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t n = ssid_len;
        if (nvs_get_str(h, "ssid", ssid, &n) == ESP_OK && ssid[0] != '\0') {
            size_t p = pass_len;
            if (nvs_get_str(h, "pass", pass, &p) != ESP_OK) pass[0] = '\0';
            found = true;
        }
        nvs_close(h);
    }
    if (!found) {
        strncpy(ssid, CONFIG_ONES_WIFI_SSID, ssid_len - 1);
        ssid[ssid_len - 1] = '\0';
        strncpy(pass, CONFIG_ONES_WIFI_PASSWORD, pass_len - 1);
        pass[pass_len - 1] = '\0';
        found = ssid[0] != '\0';
    }
    return found;
}

static void save_credentials(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "ssid", ssid);
    nvs_set_str(h, "pass", pass);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "credentials saved for %s", ssid);
}

bool provision_connect(const char *ssid, const char *pass, int timeout_ms)
{
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        wifi_event_handler, NULL, NULL));

    wifi_config_t sta = {0};
    strncpy((char *)sta.sta.ssid, ssid, sizeof(sta.sta.ssid) - 1);
    strncpy((char *)sta.sta.password, pass, sizeof(sta.sta.password) - 1);
    sta.sta.threshold.authmode = (pass[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    xEventGroupClearBits(s_events, CONNECTED_BIT);
    s_err_mode = esp_wifi_set_mode(WIFI_MODE_STA);
    s_err_cfg = esp_wifi_set_config(WIFI_IF_STA, &sta);
    (void)esp_wifi_set_ps(WIFI_PS_NONE);
    s_err_start = esp_wifi_start();
    // Belt and braces: the STA_START handler also calls this, but a start that
    // reports failure still leaves the interface idle.
    if (s_err_start == ESP_OK) esp_wifi_connect();
    ESP_LOGW(TAG, "join %s: mode=%d cfg=%d start=%d", ssid, s_err_mode, s_err_cfg, s_err_start);
    ESP_LOGI(TAG, "joining %s", ssid);

    // The default station netif should already run a DHCP client, but the
    // device has been seen associating without ever getting an address, so
    // start it explicitly and report whether we ended up associated.
    esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta_netif != NULL) {
        esp_netif_dhcpc_start(sta_netif);
    }

    EventBits_t bits = xEventGroupWaitBits(s_events, CONNECTED_BIT, pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));
    if ((bits & CONNECTED_BIT) == 0) {
        wifi_ap_record_t ap;
        s_associated = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? 1 : 0;
        ESP_LOGW(TAG, "no address after %d ms, associated=%d", timeout_ms, s_associated);
    }
    return (bits & CONNECTED_BIT) != 0;
}

int provision_associated(void)
{
    return s_associated;
}

int provision_err_mode(void) { return s_err_mode; }
int provision_err_cfg(void) { return s_err_cfg; }
int provision_err_start(void) { return s_err_start; }

int provision_last_reason(void)
{
    return s_last_reason;
}

const char *provision_ip(void)
{
    return s_ip;
}

// ------------------------------------------------------------------ portal

static const char kForm[] =
    "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>body{font-family:sans-serif;margin:24px;max-width:420px}"
    "input,select{width:100%;padding:10px;margin:6px 0;font-size:16px;box-sizing:border-box}"
    "button{padding:12px;font-size:16px}button.go{width:100%;font-size:18px;margin-top:12px}</style>"
    "<h2>OneS TV</h2><form method=post action=/save>"
    "<label>Wi-Fi name</label>"
    "<div style='display:flex;gap:8px'><input id=ssid name=ssid autofocus style='flex:1'>"
    "<button type=button onclick=\"doScan()\" style='width:auto;padding:0 14px'>Scan</button></div>"
    "<select id=near onchange=\"document.getElementById('ssid').value=this.value\">"
    "<option value=''>tap Scan for nearby networks</option></select>"
    "<label>Password</label><input name=pass type=password>"
    "<button class=go>Save and restart</button></form>"
    "<script>"
    "async function doScan(){"
    "const s=document.getElementById('near');s.innerHTML='<option>scanning...</option>';"
    "try{const r=await fetch('/scan');const j=await r.json();"
    "s.innerHTML='';if(!j.length){s.innerHTML='<option>none found</option>';return;}"
    "j.sort((a,b)=>b.rssi-a.rssi).forEach(x=>{const o=document.createElement('option');"
    "o.value=x.ssid;o.textContent=x.ssid+'  ('+x.rssi+' dBm)';s.appendChild(o);});"
    "}catch(e){s.innerHTML='<option>scan failed</option>';}}"
    "</script>";

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    while (*in && o + 1 < out_len) {
        if (*in == '%' && hexval(in[1]) >= 0 && hexval(in[2]) >= 0) {
            out[o++] = (char)((hexval(in[1]) << 4) | hexval(in[2]));
            in += 3;
        } else if (*in == '+') {
            out[o++] = ' ';
            in++;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = '\0';
}

static bool field(const char *body, const char *key, char *out, size_t out_len)
{
    char pat[16];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = body;
    while ((p = strstr(p, pat)) != NULL) {
        if (p == body || p[-1] == '&') {
            const char *v = p + strlen(pat);
            const char *e = strchr(v, '&');
            size_t n = e ? (size_t)(e - v) : strlen(v);
            char tmp[128];
            if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
            memcpy(tmp, v, n);
            tmp[n] = '\0';
            url_decode(tmp, out, out_len);
            return true;
        }
        p += strlen(pat);
    }
    return false;
}

static esp_err_t form_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, kForm, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t scan_get(httpd_req_t *req)
{
    char out[1200];
    size_t used = 0;
    out[used++] = '[';

    wifi_scan_config_t sc = {0};
    // Scanning needs the station interface, hence WIFI_MODE_APSTA below.
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t n = 16;
        wifi_ap_record_t recs[16];
        if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
            bool first = true;
            for (int i = 0; i < n && used < sizeof(out) - 96; i++) {
                if (recs[i].ssid[0] == '\0') continue;
                if (!first) out[used++] = ',';
                first = false;
                int w = snprintf(out + used, sizeof(out) - used, "{\"ssid\":\"");
                used += w;
                for (const char *p = (const char *)recs[i].ssid; *p && used < sizeof(out) - 40; p++) {
                    char ch = *p;
                    if (ch == '"' || ch == '\\') out[used++] = '\\';
                    out[used++] = ch;
                }
                w = snprintf(out + used, sizeof(out) - used, "\",\"rssi\":%d}", recs[i].rssi);
                used += w;
            }
        }
    }
    out[used++] = ']';
    out[used] = '\0';
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, out, used);
    return ESP_OK;
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[256];
    int len = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    int got = httpd_req_recv(req, body, len);
    body[got > 0 ? got : 0] = '\0';

    char ssid[33] = {0}, pass[65] = {0};
    if (!field(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        httpd_resp_sendstr(req, "missing Wi-Fi name");
        return ESP_OK;
    }
    field(body, "pass", pass, sizeof(pass));
    save_credentials(ssid, pass);

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req, "<h2>Saved</h2><p>Restarting, reconnect to your network.</p>");
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
    return ESP_OK;
}

static void portal_draw(const char *url, const char *status, const char *saved, int pass_len,
                        int reason)
{
    panel_lock();
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    panel_fill_rect(0, 0, PANEL_WIDTH, 18, 0x0F00);
    panel_text(4, 1, "Wi-Fi setup", 0xFFFF, 0x0F00);
    panel_text(4, 26, "join network:", 0xFFFF, 0x0000);
    panel_text(4, 44, AP_SSID, 0x07E0, 0x0000);
    panel_text(4, 64, "pass", 0xFFFF, 0x0000);
    panel_text(4, 82, AP_PASS, 0xFD20, 0x0000);
    char line[32];
    snprintf(line, sizeof(line), "saved:%.16s", saved && saved[0] ? saved : "-");
    panel_text(2, 88, line, 0x07E0, 0x0000);
    snprintf(line, sizeof(line), "pass:%d reason:%d", pass_len, reason);
    panel_text(2, 100, line, 0xFD20, 0x0000);
    snprintf(line, sizeof(line), "m%d c%d s%d", s_err_mode, s_err_cfg, s_err_start);
    panel_text(2, 108, line, 0xFFFF, 0x0000);
    panel_text(4, 112, url, 0xFFFF, 0x0000);
    panel_text(4, 120, status, 0x7BEF, 0x0000);
    panel_flush();
    panel_unlock();
}

void provision_start_portal(void)
{
    esp_task_wdt_delete(NULL);   // the portal loop outlives the watchdog
    ESP_LOGW(TAG, "no network, starting setup access point %s", AP_SSID);
    char current[33] = {0};
    char dummy[65] = {0};
    provision_load(current, sizeof(current), dummy, sizeof(dummy));
    portal_draw("starting...", "", current, (int)strlen(dummy), provision_last_reason());

    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    // The default AP netif came up without a working DHCP server on this board:
    // clients associated but never got an address, so 192.168.4.1 was
    // unreachable. Pin the address and start the server explicitly.
    if (ap_netif != NULL) {
        esp_netif_dhcps_stop(ap_netif);
        esp_netif_ip_info_t ip_info = {0};
        IP4_ADDR(&ip_info.ip, 192, 168, 4, 1);
        IP4_ADDR(&ip_info.gw, 192, 168, 4, 1);
        IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
        esp_netif_set_ip_info(ap_netif, &ip_info);
        esp_netif_dhcps_start(ap_netif);
    }
    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, AP_SSID, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen(AP_SSID);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    strncpy((char *)ap.ap.password, AP_PASS, sizeof(ap.ap.password));

    // APSTA: the AP serves the page, the STA interface is what can scan.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 4;
    // Keep the server small: on this board internal RAM is the scarce resource
    // once Wi-Fi and the audio task are up.
    cfg.max_open_sockets = 2;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 4096;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;
    char url[32] = "http://192.168.4.1";
    esp_netif_ip_info_t ip = {0};
    if (ap_netif != NULL && esp_netif_get_ip_info(ap_netif, &ip) == ESP_OK && ip.ip.addr != 0) {
        snprintf(url, sizeof(url), "http://" IPSTR, IP2STR(&ip.ip));
    }

    httpd_handle_t server = NULL;
    char status[24];
    esp_err_t err = httpd_start(&server, &cfg);
    if (err == ESP_OK) {
        httpd_uri_t form = {.uri = "/", .method = HTTP_GET, .handler = form_get};
            httpd_uri_t scan = {.uri = "/scan", .method = HTTP_GET, .handler = scan_get};
        httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = save_post};
        httpd_register_uri_handler(server, &form);
        httpd_register_uri_handler(server, &scan);
        httpd_register_uri_handler(server, &save);
        ESP_LOGI(TAG, "setup page on %s", url);
        snprintf(status, sizeof(status), "srv ok");
    } else {
        ESP_LOGE(TAG, "httpd start failed: %s", esp_err_to_name(err));
        snprintf(status, sizeof(status), "ERR %x", (unsigned)err);
    }
    portal_draw(url, status, current, (int)strlen(dummy), provision_last_reason());

    // Nothing else to do until the page is used.
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
}

bool provision_setup_requested(void)
{
    // Any key held while powering on means "let me set the network up".
    const gpio_num_t pins[] = {13, 12, 11, 10};
    for (int i = 0; i < 4; i++) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << pins[i],
            .mode = GPIO_MODE_INPUT,
            .pull_down_en = GPIO_PULLDOWN_ENABLE,
        };
        gpio_config(&cfg);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    for (int i = 0; i < 4; i++) {
        if (gpio_get_level(pins[i])) return true;
    }
    return false;
}











