#include "radio.h"

#include <string.h>

#include "audio.h"

// The playback engine is the ported player (radio_cpp.cpp); this file is the
// thin C surface the UI talks to.
int rp_count(void);
const char *rp_name(int index);
const char *rp_channel(int index);
void rp_play(int index);
void rp_stop(void);
int rp_playing(void);
int rp_current(void);
const char *rp_status_text(void);
size_t rp_pcm_available(void);

int radio_count(void)
{
    return rp_count();
}

const char *radio_name(int index)
{
    return rp_name(index);
}

bool radio_local(int index)
{
    return radio_channel(index)[0] == '\0';
}

const char *radio_channel(int index)
{
    return rp_channel(index);
}

bool radio_playing(void)
{
    return rp_playing() != 0;
}

int radio_current(void)
{
    return rp_current();
}

const char *radio_status_text(void)
{
    return rp_status_text();
}

size_t radio_pcm_available(void)
{
    return rp_pcm_available();
}

void radio_play(int index)
{
    audio_set_output_rate(24000);
    audio_set_prefill(72);
    rp_play(index);
}

void radio_stop(void)
{
    rp_stop();
    audio_flush();
}
