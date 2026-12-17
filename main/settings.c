// main/settings.c - see settings.h.
#include "settings.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "radio_logic.h"
#include "stations.h"

static const char *TAG = "settings";
static const char *NS = "twradio";

esp_err_t settings_init(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS unreadable (%s); erasing the NVS partition", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    return err;
}

bool settings_load_wifi(char *ssid, char *pass) {
    ssid[0] = '\0';
    pass[0] = '\0';
    nvs_handle_t h;
    bool good = false;
    // On the first boot the namespace does not exist yet and nvs_open() fails.
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t ok = 0;
        size_t slen = 33, plen = 65;
        good = nvs_get_u8(h, "wifi_ok", &ok) == ESP_OK && ok == 1 &&
               nvs_get_str(h, "ssid", ssid, &slen) == ESP_OK && ssid[0] != '\0' &&
               nvs_get_str(h, "pass", pass, &plen) == ESP_OK;
        nvs_close(h);
    }
    if (!good) {
        ssid[0] = '\0';
        pass[0] = '\0';
#ifdef TW_RADIO_SIM
        // Simulator build only: join the emulator's open virtual network.
        strcpy(ssid, "Emulator Host Bridge");
        ESP_LOGW(TAG, "SIM build: using the simulator's virtual Wi-Fi");
        return true;
#endif
    }
    return good;
}

esp_err_t settings_save_wifi(const char *ssid, const char *pass) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    // Mark incomplete first so a power cut mid-write cannot leave a half pair.
    err = nvs_set_u8(h, "wifi_ok", 0);
    if (err == ESP_OK) err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK) err = nvs_set_str(h, "pass", pass);
    if (err == ESP_OK) err = nvs_set_u8(h, "wifi_ok", 1);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE(TAG, "saving Wi-Fi failed: %s", esp_err_to_name(err));
    return err;
}

void settings_load_player(uint32_t *station, uint32_t *volume) {
    *station = STATION_DEFAULT;
    *volume = RL_VOLUME_DEFAULT;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "station", &v) == ESP_OK) *station = v;
    if (nvs_get_u8(h, "volume", &v) == ESP_OK) *volume = v;
    nvs_close(h);
}

esp_err_t settings_save_player(uint32_t station, uint32_t volume) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "station", (uint8_t)station);
    if (err == ESP_OK) err = nvs_set_u8(h, "volume", (uint8_t)volume);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
