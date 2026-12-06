#pragma once

#include <stdint.h>

// The four front-panel keys are read straight from GPIOs: GPIO13=A, GPIO12=B,
// GPIO11=L, GPIO10=R. They are active HIGH with an internal pull-down, which is
// how the 4in1 firmware drives them.
#define KEY_A 0x01
#define KEY_B 0x02
#define KEY_L 0x04
#define KEY_R 0x08

void keys_init(void);

// Returns keys that went down since the previous call (debounced). Safe to call
// from a periodic task.
int keys_poll(void);

// Debounced state of the keys held right now (bit per KEY_*), for press-time
// measurements such as long-press actions.
int keys_down(void);

