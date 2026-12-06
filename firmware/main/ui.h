#pragma once

#include <stdbool.h>

// Screen pages. The menu owns the panel while it is not PLAYING; the video task
// draws only on PLAYING.
typedef enum {
    UI_HOME = 0,
    UI_CHANNELS,
    UI_RADIO_LIST,
    UI_RADIO_PLAY,
    UI_PLAYING,
    UI_INFO,
} ui_page_t;

// Keys: in a menu A/B move, D selects, C goes back. While playing: A/B change
// volume (hold for channel), C goes back to the list, D toggles diagnostics.
// C held for over 0.7 s toggles mute.
void ui_init(void);

// Current page; the video task only paints while this is UI_PLAYING.
ui_page_t ui_page(void);

// Switch to the home menu and paint it.
void ui_show_home(void);

// Draw the overlay for the playing page (volume bar, channel banner). Only the
// video task calls this, before its flush.
void ui_draw(void);

// Record that a video frame arrived; the UI shows a "no signal" page when
// frames stop, even if the video task is stuck.
void ui_note_frame(void);

