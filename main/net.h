// main/net.h - Wi-Fi station + setup hotspot (SoftAP, APSTA while the form is up).
//
// Events are delivered through the callback from the default event-loop task or
// the HTTP server task: the callback must only enqueue.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    NET_EV_UP = 0,       // got an IP (credentials saved if they came from the form)
    NET_EV_LOST,         // dropped after being up; reconnecting in the background
    NET_EV_FAILED,       // could not join with the current credentials
    NET_EV_PHONE_JOINED, // a client joined the setup hotspot
    NET_EV_SUBMIT,       // the web form delivered credentials; trying them
} net_event_t;

typedef void (*net_event_cb_t)(net_event_t ev);

typedef enum {
    NET_SETUP_WAITING = 0,
    NET_SETUP_TRYING,
    NET_SETUP_FAILED,
    NET_SETUP_OK,
} net_setup_state_t;

#define NET_SCAN_MAX 16

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool open;
} net_ap_t;

esp_err_t net_init(net_event_cb_t cb);

// Join the Wi-Fi saved in NVS. ESP_ERR_NOT_FOUND when none is saved.
esp_err_t net_connect_saved(void);

// Scan nearby networks, then start the hotspot, DHCP captive URI, DNS and web form.
esp_err_t net_portal_start(void);

// Stop the hotspot. After a successful form submission the hotspot lingers a few
// seconds so the phone can read the "connected" status.
void net_portal_stop(void);

// Called by the web form (HTTP server task).
esp_err_t net_try_credentials(const char *ssid, const char *pass);

// For the web form / status endpoint.
net_setup_state_t net_setup_state(void);
const char *net_trying_ssid(void);
size_t net_scan_results(const net_ap_t **list);

// Setup hotspot name, e.g. "台灣電台-1A2B" (valid after net_init).
const char *net_ap_ssid(void);

// Current station-side connection details; false when not connected.
bool net_sta_info(char *ssid, size_t ssid_cap, char *ip, size_t ip_cap, int *rssi);
