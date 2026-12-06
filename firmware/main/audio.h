#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Audio out through the N32 coprocessor on UART1.
// The chip takes 24 kHz 8-bit unsigned mono PCM as a half-duplex stream of
// ACKed register writes; the RooTV stream carries 40 ms blocks of IMA ADPCM at
// 16 kHz, so every block is decoded, resampled and fed to this module.
void audio_init(void);

// Decode one IMA ADPCM block (4-byte header + nibbles) and queue it for
// playback. Returns false when the queue is full (the block is dropped).
bool audio_play_adpcm_block(const uint8_t *block, size_t len);

// Queue raw 24 kHz 8-bit unsigned mono PCM (already at the output rate).
bool audio_push_pcm(const uint8_t *pcm, size_t len);

// Software volume, 0..100. Applied while resampling, like the 4in1 driver:
// writing the chip's volume register while a stream is running proved
// unreliable there.
// How many 40 ms blocks to queue before playback starts. Television wants a
// shallow buffer (picture and sound must stay together); radio wants a deep one
// to ride out network stalls.
// Rate declared to the N32 in the stream header. Radio uses 16000 to halve the
// UART load; television audio uses 24000.
void audio_set_output_rate(int hz);

void audio_set_prefill(int blocks);

// Drop everything queued, e.g. when switching channel or leaving playback.
void audio_flush(void);

void audio_set_volume(int percent);
int audio_get_volume(void);

typedef struct {
    int blocks_ok;
    int blocks_dropped;
    int queue_depth;
    int cmd_fail;
    int stream_starts;
    int volume;
    bool streaming;
    bool last_ok;
    uint8_t last_reg;
    uint8_t ack[3];
    // Diagnosis split: pkt_gap_ms_max says the network/server delivered late,
    // underruns and write_ms_max say we could not feed the chip in time.
    int pkt_gap_ms_max;
    int underruns;
    int write_ms_max;
    int full_events;   // times the chip said "no room"; growing means its clock
                       // runs slower than the stream and we are drifting behind
} audio_stats_t;

// Called from the video task for every audio packet, to time arrivals.
void audio_note_packet(void);

void audio_get_stats(audio_stats_t *out);



