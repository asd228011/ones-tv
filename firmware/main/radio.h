#pragma once

#include <stdbool.h>
#include <stddef.h>

// Radio comes in two kinds:
//  - local MP3 stations, decoded on the device by the ported player, so they
//    work even when the home server is down;
//  - television audio, which still needs the server (the source is H.265).
int radio_count(void);
const char *radio_name(int index);

// True when the station is decoded on the device.
bool radio_local(int index);

// Server channel id for a television entry, empty for a local station.
const char *radio_channel(int index);

void radio_play(int index);
void radio_stop(void);

bool radio_playing(void);
int radio_current(void);

// Player state as text: IDLE / CONNECTING / BUFFERING / ON AIR / ERROR ...
const char *radio_status_text(void);

// Bytes buffered in the player's PCM queue.
size_t radio_pcm_available(void);
