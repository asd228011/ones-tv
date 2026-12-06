#pragma once

// Current conditions for the configured city, refreshed in the background.
// Text is ASCII because the panel font has no CJK glyphs.
// Location announced by the network server; falls back to the build default.
void weather_set_location(double lat, double lon, const char *city);

void weather_start(void);

// "taiyuan 12C CLOUD" once fetched; a placeholder before that.
const char *weather_line(void);
