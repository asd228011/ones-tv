#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "keys.h"
#include "clock.h"
#include "diag.h"
#include "weather.h"
#include "panel.h"
#include "radio.h"
#include "provision.h"
#include "tv.h"

// Home menu entries. Radio and the rest are placeholders until those features
// land; keeping them visible makes the structure clear.
static const char *kMenu[] = {"TV", "RADIO", "WIFI SETUP", "ABOUT"};
#define MENU_COUNT (int)(sizeof(kMenu) / sizeof(kMenu[0]))

static volatile ui_page_t s_page = UI_HOME;
static volatile int s_menu_index;
static volatile int s_chan_cursor;      // highlighted row on the channel list
static volatile int s_radio_cursor;     // highlighted row on the radio list
static volatile int64_t s_last_radio_paint_us;
static volatile int64_t s_ui_beat;
static volatile int s_ui_phase;   // where the paint pass currently is
static volatile bool s_debug;
static volatile bool s_muted;
static volatile int64_t s_last_change_us;
static volatile int64_t s_chan_banner_us;
static volatile int64_t s_last_frame_us;
static volatile bool s_stale;
static int s_volume_before_mute = 80;
static volatile int64_t s_last_key_us;
static volatile bool s_asleep;
static volatile bool s_dirty = true;
static int s_drawn_minute = -2;

// Four bars, right-aligned in the header, from the station RSSI.
static void draw_wifi_icon(void)
{
    wifi_ap_record_t ap;
    int rssi = -127;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;
    int bars = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : rssi >= -85 ? 1 : 0;
    for (int i = 0; i < 4; i++) {
        int h = 3 + i * 2;
        int x = 148 + i * 4;
        int y = 16 - h;
        uint16_t color = (i < bars) ? 0x07E0 : 0x4208;
        panel_fill_rect(x, y, 3, h, color);
    }
}

static void draw_page(void);

ui_page_t ui_page(void)
{
    return s_page;
}

void ui_show_home(void)
{
    s_page = UI_HOME;
    draw_page();
}

void ui_note_frame(void)
{
    s_last_frame_us = esp_timer_get_time();
}

// ---------------------------------------------------------------- drawing

static void draw_header(const char *title)
{
    // Black bar: the dark blue used before made the clock and signal bars hard
    // to read at a glance.
    panel_fill_rect(0, 0, PANEL_WIDTH, 18, 0x0000);
    panel_fill_rect(0, 16, PANEL_WIDTH, 2, 0x0F00);
    panel_text(4, 1, title, 0xFFFF, 0x0000);
    panel_text(104, 1, clock_hhmm(), 0xFFE0, 0x0000);
    draw_wifi_icon();
}

static void draw_home(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    draw_header("OneS TV");
    for (int i = 0; i < MENU_COUNT; i++) {
        int y = 26 + i * 20;
        bool sel = (i == s_menu_index);
        if (sel) panel_fill_rect(2, y - 2, PANEL_WIDTH - 4, 19, 0x0320);
        panel_text(8, y, sel ? ">" : " ", 0x07E0, sel ? 0x0320 : 0x0000);
        panel_text(20, y, kMenu[i], 0xFFFF, sel ? 0x0320 : 0x0000);
    }
    panel_text(4, 100, weather_line(), 0x7BEF, 0x0000);
    panel_text(4, 112, "A/B move  D ok", 0x7BEF, 0x0000);
}

// The channel list is shown per category: television and radio stations live
// in one server-side table, told apart by the "r_" id prefix.
static volatile bool s_list_radio;
static int s_list_map[32];
static int s_list_count;

static const char *short_label(int abs_index)
{
    const char *id = tv_channel_label(abs_index);
    return (strncmp(id, "r_", 2) == 0) ? id + 2 : id;
}

static void build_list(bool radio)
{
    s_list_radio = radio;
    s_list_count = 0;
    int total = tv_channel_count();
    for (int i = 0; i < total && s_list_count < 32; i++) {
        const char *id = tv_channel_label(i);
        bool is_radio = (strncmp(id, "r_", 2) == 0);
        if (is_radio == radio) s_list_map[s_list_count++] = i;
    }
    int cur = tv_current_channel();
    s_chan_cursor = 0;
    for (int k = 0; k < s_list_count; k++) {
        if (s_list_map[k] == cur) {
            s_chan_cursor = k;
            break;
        }
    }
}

static void draw_channels(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    draw_header(s_list_radio ? "Radio" : "TV");

    if (s_list_count <= 0) {
        panel_text(8, 40, "no list yet", 0xF800, 0x0000);
        panel_text(8, 60, "wait for server", 0x7BEF, 0x0000);
        panel_text(4, 112, "C back", 0x7BEF, 0x0000);
        return;
    }
    // Six rows fit under the header; scroll the window with the cursor.
    int first = 0;
    if (s_chan_cursor >= 6) first = s_chan_cursor - 5;
    for (int row = 0; row < 6; row++) {
        int pos = first + row;
        if (pos >= s_list_count) break;
        int y = 22 + row * 16;
        bool sel = (pos == s_chan_cursor);
        if (sel) panel_fill_rect(2, y, PANEL_WIDTH - 4, 16, 0x0320);
        panel_text(6, y, sel ? ">" : " ", 0x07E0, sel ? 0x0320 : 0x0000);
        int abs = s_list_map[pos];
        const char *label = tv_channel_name(abs);
        if (label[0] == '\0') label = short_label(abs);
        panel_text(16, y, label, 0xFFFF, sel ? 0x0320 : 0x0000);
    }
    panel_text(4, 112, "A/B move  D play", 0x7BEF, 0x0000);
}

static void draw_info(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    draw_header("About");
    panel_text(4, 24, "OneS TV  AlphaPi One S", 0xFFFF, 0x0000);

    // IPv6 was tried and removed: this network only advertises a private ULA
    // prefix and has no route to the public IPv6 internet, so the query was
    // pointless (and calling it without an address proved unsafe).
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif != NULL) {
        char line[32];
        snprintf(line, sizeof(line), "net %s", provision_ip());
        panel_text(4, 44, line, 0x07E0, 0x0000);
    }

    // Why the previous run ended. This board has no reachable console, so the
    // reason has to be carried across reboots.
    char line[32];
    snprintf(line, sizeof(line), "last %s #%u", diag_reason_name(diag_prev_reason()),
             (unsigned)diag_boot_count());
    panel_text(4, 62, line, 0xFFE0, 0x0000);

    audio_stats_t st;
    audio_get_stats(&st);
    if (diag_stuck_phase() >= 0) {
        snprintf(line, sizeof(line), "stuck %d heap %u", diag_stuck_phase(),
                 (unsigned)diag_min_heap());
    } else {
        snprintf(line, sizeof(line), "heap %u und %d", (unsigned)diag_min_heap(), st.underruns);
    }
    panel_text(4, 84, line, 0x7BEF, 0x0000);
    panel_text(4, 112, "C back", 0x7BEF, 0x0000);
}

static void draw_no_signal(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    panel_text(12, 40, "no signal", 0xF800, 0x0000);
    panel_text(12, 60, "reconnecting", 0xFFFF, 0x0000);
    panel_text(12, 96, "A/B = vol", 0x7BEF, 0x0000);
}

static void draw_volume_bar(void)
{
    int vol = audio_get_volume();
    int y = PANEL_HEIGHT - 14;
    panel_fill_rect(8, y, 144, 12, 0x0000);
    panel_fill_rect(9, y + 1, 142, 10, 0x7BEF);
    int w = (140 * vol) / 100;
    if (w > 0) panel_fill_rect(10, y + 2, w, 8, s_muted ? 0xF800 : 0x07E0);
    char txt[16];
    snprintf(txt, sizeof(txt), "%3d%%", vol);
    panel_text(10, y - 16, txt, 0xFFFF, 0x0000);
}

static void draw_debug_page(void)
{
    audio_stats_t st;
    audio_get_stats(&st);

    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    panel_text(2, 0, st.last_ok ? "N32 ACK OK" : "N32 NO ACK", st.last_ok ? 0x07E0 : 0xF800,
               0x0000);

    char line[40];
    snprintf(line, sizeof(line), "pktgap%3d wr%3d", st.pkt_gap_ms_max, st.write_ms_max);
    panel_text(2, 16, line, (st.pkt_gap_ms_max > 60) ? 0xF800 : 0xFFFF, 0x0000);

    snprintf(line, sizeof(line), "und%3d drop%3d", st.underruns, st.blocks_dropped);
    panel_text(2, 32, line, (st.underruns > 0) ? 0xFD20 : 0xFFFF, 0x0000);

    snprintf(line, sizeof(line), "blk%5d q%2d", st.blocks_ok, st.queue_depth);
    panel_text(2, 48, line, 0xFFFF, 0x0000);

    snprintf(line, sizeof(line), "full%4d f%2d", st.full_events, st.cmd_fail);
    panel_text(2, 64, line, 0xFFFF, 0x0000);

    snprintf(line, sizeof(line), "vol %d%s", st.volume, s_muted ? " mute" : "");
    panel_text(2, 80, line, 0xFD20, 0x0000);

    panel_text(2, 112, "D back", 0x7BEF, 0x0000);
}

// Repaint the whole screen for the current page. Only called from the key task,
// so the video task never competes for the panel.
// Radio stations are served by the device itself, so this list does not depend
// on the network server being up.
static void draw_radio_list(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    draw_header("Radio");

    int n = radio_count();
    if (n <= 0) {
        panel_text(8, 40, "no stations", 0xF800, 0x0000);
        return;
    }
    int first = 0;
    if (s_radio_cursor >= 6) first = s_radio_cursor - 5;
    for (int row = 0; row < 6; row++) {
        int pos = first + row;
        if (pos >= n) break;
        int y = 22 + row * 16;
        bool sel = (pos == s_radio_cursor);
        if (sel) panel_fill_rect(2, y, PANEL_WIDTH - 4, 16, 0x0320);
        panel_text(6, y, sel ? ">" : " ", 0x07E0, sel ? 0x0320 : 0x0000);
        panel_text(16, y, radio_name(pos), 0xFFFF, sel ? 0x0320 : 0x0000);
    }
    panel_text(4, 112, "A/B move  D play", 0x7BEF, 0x0000);
}

static void draw_radio_play(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x0000);
    draw_header("Radio");
    panel_text(6, 22, radio_name(radio_current()), 0x07E0, 0x0000);

    audio_stats_t st;
    audio_get_stats(&st);
    char line[32];

    snprintf(line, sizeof(line), "%s vol%d", radio_status_text(), audio_get_volume());
    panel_text(6, 40, line, 0xFFFF, 0x0000);

    snprintf(line, sizeof(line), "q%d und%d", st.queue_depth, st.underruns);
    panel_text(6, 58, line, 0x7BEF, 0x0000);

    snprintf(line, sizeof(line), "buf%u wr%d", (unsigned)radio_pcm_available(),
             st.write_ms_max);
    panel_text(6, 76, line, 0x7BEF, 0x0000);

    snprintf(line, sizeof(line), "drp%d fl%d", st.blocks_dropped, st.full_events);
    panel_text(6, 94, line, 0x7BEF, 0x0000);
}

static void draw_page(void)
{
    s_ui_phase = 1;
    panel_lock();
    s_ui_phase = 2;
    switch (s_page) {
    case UI_HOME: draw_home(); break;
    case UI_CHANNELS: draw_channels(); break;
    case UI_RADIO_LIST: draw_radio_list(); break;
    case UI_RADIO_PLAY: draw_radio_play(); break;
    case UI_INFO: draw_info(); break;
    case UI_PLAYING:
        // The playing page is drawn by the video task; nothing to do here.
        break;
    }
    s_ui_phase = 3;
    panel_flush();
    s_ui_phase = 0;
    panel_unlock();
}

// A station that only sends sound gets a proper card instead of the flat black
// frame the server produces for it.
static void draw_audio_card(void)
{
    panel_fill_rect(0, 0, PANEL_WIDTH, 18, 0x0000);
    panel_fill_rect(0, 16, PANEL_WIDTH, 2, 0x0F00);
    panel_text(4, 1, "Radio", 0xFFFF, 0x0000);
    panel_text(104, 1, clock_hhmm(), 0xFFE0, 0x0000);
    draw_wifi_icon();

    const char *nm = tv_channel_name(tv_current_channel());
    if (nm[0] == '\0') nm = tv_channel_label(tv_current_channel());

    // "伴音" stations carry television sound, everything else is a radio.
    bool tv_sound = (strstr(nm, "伴音") != NULL);
    panel_text(8, 30, tv_sound ? "TV SOUND" : "RADIO", 0x7BEF, 0x0000);
    panel_text(8, 48, nm, 0x07E0, 0x0000);

    char line[32];
    snprintf(line, sizeof(line), "playing  vol %d", audio_get_volume());
    panel_text(8, 74, line, 0xFFFF, 0x0000);

    audio_stats_t st;
    audio_get_stats(&st);
    snprintf(line, sizeof(line), "q%d und%d", st.queue_depth, st.underruns);
    panel_text(8, 92, line, 0x7BEF, 0x0000);
    panel_text(4, 112, "C back  A/B vol", 0x7BEF, 0x0000);
}

void ui_draw(void)
{
    if (s_debug) {
        draw_debug_page();
        return;
    }
    if (tv_channel_count() > 0 &&
        strncmp(tv_channel_label(tv_current_channel()), "r_", 2) == 0) {
        draw_audio_card();
        return;
    }
    if (tv_channel_count() > 0 &&
        (esp_timer_get_time() - s_chan_banner_us) < 2000000) {
        const char *nm = tv_channel_name(tv_current_channel());
        if (nm[0] == '\0') nm = tv_channel_label(tv_current_channel());
        panel_fill_rect(8, 50, 144, 22, 0x0000);
        panel_text(12, 53, nm, 0x07E0, 0x0000);
    }
    if (s_muted || (esp_timer_get_time() - s_last_change_us) < 2000000) {
        draw_volume_bar();
    }
}

// ---------------------------------------------------------------- keys

static void enter_page(ui_page_t page)
{
    if (page == UI_CHANNELS) {
        bool is_radio = strncmp(tv_channel_label(tv_current_channel()), "r_", 2) == 0;
        build_list(is_radio);
    }
    s_page = page;
    draw_page();
}

// Watches the paint pass. The task watchdog cannot say *where* a task got
// stuck, so the phase is stored in NVS and shown on the About page instead.
static void ui_monitor_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (esp_timer_get_time() - s_ui_beat > 10000000) {
            diag_note_stuck(s_ui_phase);
            esp_restart();
        }
    }
}

static void key_task(void *arg)
{
    (void)arg;
    // Subscribe from *inside* the task: esp_task_wdt_add(NULL) applies to the
    // caller, and calling it from ui_init() would watch app_main instead, which
    // then blocks for the length of the Wi-Fi join and gets killed.
    s_last_key_us = esp_timer_get_time();
    s_ui_beat = s_last_key_us;
    int prev_down = 0;
    int64_t press_us[4] = {0, 0, 0, 0};
    const int bits[4] = {KEY_A, KEY_B, KEY_L, KEY_R};   // physical A, B, C, D

    for (;;) {
        int pressed = keys_poll();
        int down = keys_down();
        int64_t now = esp_timer_get_time();

        for (int i = 0; i < 4; i++) {
            if (pressed & bits[i]) press_us[i] = now;
        }
        int released = prev_down & ~down;

        if (down != 0 || released != 0) {
            s_last_key_us = now;
            if (s_asleep) {
                s_asleep = false;
                panel_backlight(80);
                s_dirty = true;
                prev_down = down;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
        }

        if (s_page == UI_RADIO_LIST || s_page == UI_RADIO_PLAY) {
            if (released & KEY_A) {
                if (s_page == UI_RADIO_LIST) {
                    if (s_radio_cursor > 0) s_radio_cursor--;
                } else {
                    audio_set_volume(audio_get_volume() + 5);
                }
                s_dirty = true;
            }
            if (released & KEY_B) {
                if (s_page == UI_RADIO_LIST) {
                    if (s_radio_cursor + 1 < radio_count()) s_radio_cursor++;
                } else {
                    audio_set_volume(audio_get_volume() - 5);
                }
                s_dirty = true;
            }
            if (released & KEY_L) {
                radio_stop();
                tv_resume();
                s_page = (s_page == UI_RADIO_PLAY) ? UI_RADIO_LIST : UI_HOME;
                s_dirty = true;
            }
            if ((released & KEY_R) && s_page == UI_RADIO_LIST) {
                if (radio_local(s_radio_cursor)) {
                    tv_pause();
                    radio_play(s_radio_cursor);
                    s_page = UI_RADIO_PLAY;
                } else {
                    tv_resume();
                    // Television audio still comes from the server.
                    int ch = tv_find_channel(radio_channel(s_radio_cursor));
                    if (ch >= 0) {
                        tv_select_channel(ch);
                        s_page = UI_PLAYING;
                    }
                }
                s_dirty = true;
            }
        } else if (s_page != UI_PLAYING) {
            // Menus: A up, B down, C back, D select. Drawing is deferred to the
            // paint pass at the bottom of the loop.
            if (released & KEY_A) {
                if (s_page == UI_CHANNELS) {
                    if (s_chan_cursor > 0) s_chan_cursor--;
                } else if (s_menu_index > 0) {
                    s_menu_index--;
                }
                s_dirty = true;
            }
            if (released & KEY_B) {
                if (s_page == UI_CHANNELS) {
                    if (s_chan_cursor + 1 < s_list_count) s_chan_cursor++;
                } else if (s_menu_index + 1 < MENU_COUNT) {
                    s_menu_index++;
                }
                s_dirty = true;
            }
            if (released & KEY_L) {
                if (s_page != UI_HOME) {
                    s_page = UI_HOME;
                    s_dirty = true;
                }
            }
            if (released & KEY_R) {
                if (s_page == UI_HOME) {
                    if (s_menu_index == 0) {
                        tv_resume();
                        build_list(false);
                        s_page = UI_CHANNELS;
                        s_dirty = true;
                    } else if (s_menu_index == 1) {
                        // Stations come from the server and play over the same
                        // stream as television, which is the path that runs
                        // smoothly on this hardware.
                        build_list(true);
                        s_page = UI_CHANNELS;
                        s_dirty = true;
                    } else if (s_menu_index == 2) {
                        // Wi-Fi setup takes over the device; it never returns.
                        provision_start_portal();
                    } else if (s_menu_index == 3) {
                        s_page = UI_INFO;
                        s_dirty = true;
                    }
                } else if (s_page == UI_CHANNELS) {
                    if (tv_channel_count() > 0) {
                        tv_select_channel(s_list_map[s_chan_cursor]);
                        s_chan_banner_us = now;
                        s_page = UI_PLAYING;
                        s_stale = false;
                    }
                }
            }
        } else {
            // Playing: A/B volume (hold = channel), C back, D diagnostics.
            if (released & KEY_A) {
                if (now - press_us[0] >= 700000) {
                    tv_switch_channel(-1);
                    s_chan_banner_us = now;
                } else {
                    audio_set_volume(audio_get_volume() - 5);
                    s_muted = false;
                    s_last_change_us = now;
                }
            }
            if (released & KEY_B) {
                if (now - press_us[1] >= 700000) {
                    tv_switch_channel(1);
                    s_chan_banner_us = now;
                } else {
                    audio_set_volume(audio_get_volume() + 5);
                    s_muted = false;
                    s_last_change_us = now;
                }
            }
            if (released & KEY_L) {
                if (now - press_us[2] >= 700000) {
                    if (!s_muted) {
                        s_volume_before_mute = audio_get_volume();
                        audio_set_volume(0);
                        s_muted = true;
                    } else {
                        audio_set_volume(s_volume_before_mute ? s_volume_before_mute : 80);
                        s_muted = false;
                    }
                    s_last_change_us = now;
                } else {
                    // Leaving the picture: stop the sound at once instead of
                    // letting the queued audio trail on.
                    audio_flush();
                    bool is_radio = strncmp(tv_channel_label(tv_current_channel()), "r_", 2) == 0;
                    build_list(is_radio);
                    s_page = UI_CHANNELS;
                    s_dirty = true;
                }
            }
            if (released & KEY_R) {
                s_debug = !s_debug;
            }
        }
        prev_down = down;

        // Screen off while only listening: a radio station has no picture worth
        // showing, so the panel is the main thing to save. Menus sleep too.
        bool radio_mode = (s_page == UI_RADIO_PLAY) ||
                          (s_page == UI_PLAYING &&
                           strncmp(tv_channel_label(tv_current_channel()), "r_", 2) == 0);
        int64_t sleep_limit = radio_mode ? 30000000 : 60000000;
        if (!s_asleep && (s_page != UI_PLAYING || radio_mode) &&
            now - s_last_key_us > sleep_limit) {
            s_asleep = true;
            panel_backlight(0);
        }

        if (s_page == UI_HOME && clock_minute() != s_drawn_minute) {
            s_dirty = true;
        }
        // Single paint pass: this task is the only one allowed to touch the
        // panel, which is what kept the old two-writer setup from wedging the
        // display queue.
        if (!s_asleep) {
            if (s_page == UI_PLAYING) {
                if (tv_render_frame()) {
                    s_stale = false;
                } else {
                    bool stale = (now - tv_last_packet_us()) > 3000000;
                    if (stale && !s_stale) {
                        s_stale = true;
                        panel_lock();
                        draw_no_signal();
                        panel_flush();
                        panel_unlock();
                    } else if (!stale) {
                        s_stale = false;
                    }
                }
            } else if (s_dirty || (s_page == UI_RADIO_PLAY &&
                                   now - s_last_radio_paint_us > 1000000)) {
                s_dirty = false;
                s_drawn_minute = clock_minute();
                if (s_page == UI_RADIO_PLAY) s_last_radio_paint_us = now;
                draw_page();
            }
        }

        // Watchdog: this task owns the panel, so a permanent stall here would
        // freeze the screen for good. Feeding the task watchdog turns that into
        // a clean reboot. A quiet *stream* is not a hang, so do not treat one
        // as a fault: switching channel or a slow source used to reboot the
        // device for no reason.
        s_ui_beat = esp_timer_get_time();
        diag_sample_heap();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void ui_init(void)
{
    keys_init();
    s_page = UI_HOME;
    s_last_key_us = esp_timer_get_time();
    xTaskCreatePinnedToCore(ui_monitor_task, "uimon", 3072, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(key_task, "keys", 4096, NULL, 3, NULL, 0);
}


















