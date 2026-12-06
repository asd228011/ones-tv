#pragma once

#include <stdbool.h>
#include <stdint.h>

// Video client: connects to the RooTV media server, performs the FAV1 HELLO
// handshake and paints incoming JPEG frames on the panel. Runs in its own
// task and reconnects by itself.
void tv_start(void);

// Idle the session while only radio is playing, and resume it afterwards.
void tv_pause(void);
void tv_resume(void);

// Compose and flush the newest decoded frame. Called by the UI task, which is
// the only task allowed to touch the panel. Returns false when no new frame is
// waiting.
bool tv_render_frame(void);

// Timestamp (us) of the last packet from the server; the UI uses it to notice
// a dead stream.
int64_t tv_last_packet_us(void);

// Channel list as announced by the server's CONFIG packet.
int tv_channel_count(void);
const char *tv_channel_label(int index);
const char *tv_channel_name(int index);
int tv_find_channel(const char *id);
int tv_current_channel(void);

// Step through the channel list; the session is dropped and re-opened with the
// chosen channel in its HELLO.
void tv_switch_channel(int delta);

// Jump to an absolute channel index (used by the channel list page).
void tv_select_channel(int index);






