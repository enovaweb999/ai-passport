// main/settings.h - NVS storage for Wi-Fi credentials, last station and volume.
// Namespace "twradio". The password never leaves NVS except into esp_wifi.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// nvs_flash_init(); erases the NVS partition only when it is unreadable
// (no free pages / newer layout), which a fresh flash of this app produces.
esp_err_t settings_init(void);

// ssid: 33 bytes, pass: 65 bytes. False when nothing complete is stored.
bool settings_load_wifi(char *ssid, char *pass);
esp_err_t settings_save_wifi(const char *ssid, const char *pass);

void settings_load_player(uint32_t *station, uint32_t *volume);
esp_err_t settings_save_player(uint32_t station, uint32_t volume);
