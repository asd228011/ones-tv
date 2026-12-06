#pragma once

#include <stdint.h>

// The board has no usable serial console (its USB port belongs to the N32
// coprocessor), so the only way to learn why a run ended is to persist the
// reset reason in NVS and show it on screen.
void diag_record_boot(void);

// Reason recorded for the boot that just happened (esp_reset_reason value).
int diag_reset_reason(void);

// Reason recorded for the *previous* boot, i.e. why that run ended.
int diag_prev_reason(void);

uint32_t diag_boot_count(void);

// Where the UI task was when a watchdog restart happened (-1 if never).
void diag_note_stuck(int phase);
int diag_stuck_phase(void);

// Human readable name for an esp_reset_reason value.
const char *diag_reason_name(int reason);

// Minimum free internal heap seen since boot, in bytes.
uint32_t diag_min_heap(void);

// Called periodically to track the low-water mark.
void diag_sample_heap(void);
