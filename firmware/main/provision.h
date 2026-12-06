#pragma once

#include <stdbool.h>
#include <stddef.h>

// Wi-Fi with a first-run setup page.
// Credentials live in NVS; the Kconfig defaults are only a fallback. When no
// working network is found the device raises its own access point with a form,
// so changing networks never needs a rebuild.
void provision_init(void);

// Fills ssid/pass from NVS, falling back to the compiled defaults.
bool provision_load(char *ssid, size_t ssid_len, char *pass, size_t pass_len);

// Joins the network and waits for an address. Returns false on timeout.
bool provision_connect(const char *ssid, const char *pass, int timeout_ms);

// Starts the access point and the setup page (blocking, never returns).
void provision_start_portal(void);

const char *provision_ip(void);

// Wi-Fi disconnect reason of the last attempt (esp_wifi reason codes), -1 if
// the station never got as far as connecting.
int provision_last_reason(void);
int provision_err_mode(void);
int provision_associated(void);
int provision_err_cfg(void);
int provision_err_start(void);

// True when a key is held at boot, which forces the setup page.
bool provision_setup_requested(void);



