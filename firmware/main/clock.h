#pragma once

#include <stdbool.h>

// Wall clock from SNTP. Time is meaningless until the first sync completes.
void clock_start(void);

// "HH:MM" once synced, "--:--" before that. Safe to call from any task.
const char *clock_hhmm(void);

// Minutes since midnight, used to detect a redraw boundary.
int clock_minute(void);
