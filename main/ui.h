// main/ui.h - Taiwan radio screens on the 240x320 portrait LCD (own design; no
// baseline demo shell). Callers must hold bsp_lvgl_lock().
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "radio_logic.h"

#define TW_RADIO_VERSION "0.1.0"

typedef struct {
    const char *ap_ssid;      // setup hotspot name
    const char *trying_ssid;  // network being joined (setup / connecting screens)
    bool sta_ok;              // station connected
    char sta_ssid[33];
    char sta_ip[16];
    int rssi;                 // dBm, valid when sta_ok
    char codec[8];            // "MP3" / "AAC" / ""
    uint32_t kbps;
    uint32_t sample_rate;
} ui_info_t;

void ui_init(void);

// Rebuild the whole screen for rl->screen.
void ui_render(const rl_t *rl, const ui_info_t *info);

// Update dynamic parts (status, volume, battery, Wi-Fi, selection) only.
void ui_refresh(const rl_t *rl, const ui_info_t *info);

// Copy UTF-8 text, replacing every character tw_font_16 cannot draw with '?'.
// Used for names that come from outside the app (Wi-Fi SSIDs).
void ui_sanitize(const char *in, char *out, size_t cap);
