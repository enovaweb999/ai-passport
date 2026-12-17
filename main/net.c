// main/net.c - see net.h.
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "portal.h"
#include "settings.h"

static const char *TAG = "net";

typedef enum {
    MODE_OFF = 0,
    MODE_CONNECTING,    // joining saved credentials (boot / cancel setup)
    MODE_ONLINE,
    MODE_RECONNECTING,  // was online, dropped
    MODE_PORTAL,        // hotspot up, idle
    MODE_TRYING,        // hotspot up, joining credentials from the form
} net_mode_t;

#define CONNECT_TIMEOUT_US (25LL * 1000 * 1000)
#define SAVED_MAX_RETRIES 6
#define FORM_MAX_RETRIES 3
#define RECONNECT_MAX_MS 30000
#define PORTAL_LINGER_US (5LL * 1000 * 1000)

static net_event_cb_t s_cb;
static esp_netif_t *s_sta;
static esp_netif_t *s_ap;
static volatile net_mode_t s_mode;
static volatile net_setup_state_t s_setup;
static bool s_portal_up;
static char s_ssid[33];
static char s_pass[65];
static int s_retries;
static uint32_t s_backoff_ms = 1000;
static esp_timer_handle_t s_retry_timer;
static esp_timer_handle_t s_timeout_timer;
static esp_timer_handle_t s_linger_timer;
static char s_ap_ssid[33];
static net_ap_t s_scan[NET_SCAN_MAX];
static size_t s_scan_count;
// DHCP option 114 keeps this pointer for the server's lifetime (see esp_netif.h).
static char s_captive_uri[] = "http://192.168.4.1/";

static void post(net_event_t ev) {
    if (s_cb) s_cb(ev);
}

static void timers_stop(void) {
    esp_timer_stop(s_retry_timer);
    esp_timer_stop(s_timeout_timer);
}

static void sta_configure(const char *ssid, const char *pass) {
    wifi_config_t c;
    memset(&c, 0, sizeof(c));
    strncpy((char *)c.sta.ssid, ssid, sizeof(c.sta.ssid));
    strncpy((char *)c.sta.password, pass, sizeof(c.sta.password));
    c.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WEP : WIFI_AUTH_OPEN;
    c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    c.sta.pmf_cfg.capable = true;
    c.sta.pmf_cfg.required = false;
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &c);
    if (e != ESP_OK) ESP_LOGE(TAG, "set STA config: %s", esp_err_to_name(e));
}

static void start_connect(void) {
    esp_wifi_disconnect();
    esp_err_t e = esp_wifi_connect();
    if (e != ESP_OK) ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(e));
}

static void fail_attempt(void) {
    timers_stop();
    if (s_mode == MODE_TRYING) {
        s_mode = MODE_PORTAL;
        s_setup = NET_SETUP_FAILED;
        esp_wifi_disconnect();
        ESP_LOGW(TAG, "form network failed");
    } else {
        s_mode = MODE_OFF;
        esp_wifi_disconnect();
        ESP_LOGW(TAG, "saved network failed");
    }
    post(NET_EV_FAILED);
}

static void on_retry_timer(void *arg) {
    (void)arg;
    if (s_mode == MODE_CONNECTING || s_mode == MODE_TRYING || s_mode == MODE_RECONNECTING) {
        esp_err_t e = esp_wifi_connect();
        if (e != ESP_OK) ESP_LOGW(TAG, "reconnect: %s", esp_err_to_name(e));
    }
}

static void on_timeout_timer(void *arg) {
    (void)arg;
    if (s_mode == MODE_CONNECTING || s_mode == MODE_TRYING) fail_attempt();
}

static void portal_teardown(void) {
    if (!s_portal_up) return;
    portal_stop();
    esp_err_t e = esp_wifi_set_mode(WIFI_MODE_STA);
    if (e != ESP_OK) ESP_LOGW(TAG, "set STA mode: %s", esp_err_to_name(e));
    s_portal_up = false;
    ESP_LOGI(TAG, "setup hotspot stopped");
}

static void teardown_task(void *arg) {
    (void)arg;
    portal_teardown();
    vTaskDelete(NULL);
}

// esp_timer callbacks share a task with the button driver: never block there.
static void on_linger_timer(void *arg) {
    (void)arg;
    if (xTaskCreate(teardown_task, "portal_off", 3072, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "cannot stop the setup hotspot (no memory)");
    }
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)base;
    switch (id) {
    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *d = data;
        ESP_LOGI(TAG, "STA disconnected, reason %d (mode %d)", d ? d->reason : -1, (int)s_mode);
        if (s_mode == MODE_CONNECTING || s_mode == MODE_TRYING) {
            const int max = s_mode == MODE_TRYING ? FORM_MAX_RETRIES : SAVED_MAX_RETRIES;
            if (++s_retries >= max) fail_attempt();
            else esp_timer_start_once(s_retry_timer, 1000 * 1000);
        } else if (s_mode == MODE_ONLINE || s_mode == MODE_RECONNECTING) {
            if (s_mode == MODE_ONLINE) {
                s_mode = MODE_RECONNECTING;
                s_backoff_ms = 1000;
                post(NET_EV_LOST);
            }
            esp_timer_stop(s_retry_timer);
            esp_timer_start_once(s_retry_timer, (uint64_t)s_backoff_ms * 1000);
            s_backoff_ms = s_backoff_ms * 2 > RECONNECT_MAX_MS ? RECONNECT_MAX_MS : s_backoff_ms * 2;
        }
        break;
    }
    case WIFI_EVENT_AP_STACONNECTED:
        ESP_LOGI(TAG, "phone joined the setup hotspot");
        post(NET_EV_PHONE_JOINED);
        break;
    default:
        break;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)base;
    if (id != IP_EVENT_STA_GOT_IP) return;
    const ip_event_got_ip_t *e = data;
    ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&e->ip_info.ip));
    timers_stop();
    if (s_mode == MODE_TRYING) {
        if (settings_save_wifi(s_ssid, s_pass) != ESP_OK) ESP_LOGE(TAG, "credentials not saved");
        s_setup = NET_SETUP_OK;
    }
    s_mode = MODE_ONLINE;
    s_backoff_ms = 1000;
    s_retries = 0;
    // Streaming wants low latency more than modem sleep savings.
    esp_wifi_set_ps(WIFI_PS_NONE);
    post(NET_EV_UP);
}

esp_err_t net_init(net_event_cb_t cb) {
    s_cb = cb;
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK) return e;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    if (!s_sta || !s_ap) return ESP_FAIL;
    esp_netif_set_hostname(s_sta, "tw-radio");

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if ((e = esp_wifi_init(&cfg)) != ESP_OK) return e;
    // Credentials live in our own NVS namespace, not the Wi-Fi driver's.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL, NULL));

    const esp_timer_create_args_t rt = { .callback = on_retry_timer, .name = "net_retry" };
    const esp_timer_create_args_t tt = { .callback = on_timeout_timer, .name = "net_timeout" };
    const esp_timer_create_args_t lt = { .callback = on_linger_timer, .name = "net_linger" };
    if (esp_timer_create(&rt, &s_retry_timer) != ESP_OK || esp_timer_create(&tt, &s_timeout_timer) != ESP_OK ||
        esp_timer_create(&lt, &s_linger_timer) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }

    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "台灣電台-%02X%02X", mac[4], mac[5]);

    if ((e = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) return e;
    return esp_wifi_start();
}

esp_err_t net_connect_saved(void) {
    char ssid[33], pass[65];
    if (!settings_load_wifi(ssid, pass)) return ESP_ERR_NOT_FOUND;
    esp_timer_stop(s_linger_timer);
    portal_teardown();
    timers_stop();
    memcpy(s_ssid, ssid, sizeof(s_ssid));
    memcpy(s_pass, pass, sizeof(s_pass));
    memset(pass, 0, sizeof(pass));
    s_retries = 0;
    s_mode = MODE_CONNECTING;
    ESP_LOGI(TAG, "joining saved Wi-Fi \"%s\"", s_ssid);
    sta_configure(s_ssid, s_pass);
    start_connect();
    esp_timer_start_once(s_timeout_timer, CONNECT_TIMEOUT_US);
    return ESP_OK;
}

static int by_rssi(const void *a, const void *b) {
    return ((const net_ap_t *)b)->rssi - ((const net_ap_t *)a)->rssi;
}

static void scan_networks(void) {
    s_scan_count = 0;
    wifi_scan_config_t sc = { .show_hidden = false };
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) {
        ESP_LOGW(TAG, "scan failed");
        return;
    }
    uint16_t n = 24;
    wifi_ap_record_t *recs = calloc(n, sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return;
    }
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (uint16_t i = 0; i < n && s_scan_count < NET_SCAN_MAX; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            if (!ssid[0]) continue;
            bool dup = false;
            for (size_t j = 0; j < s_scan_count; j++) {
                if (strcmp(s_scan[j].ssid, ssid) == 0) dup = true;
            }
            if (dup) continue;
            net_ap_t *ap = &s_scan[s_scan_count++];
            strncpy(ap->ssid, ssid, sizeof(ap->ssid) - 1);
            ap->ssid[sizeof(ap->ssid) - 1] = '\0';
            ap->rssi = recs[i].rssi;
            ap->open = recs[i].authmode == WIFI_AUTH_OPEN;
        }
    }
    free(recs);
    qsort(s_scan, s_scan_count, sizeof(s_scan[0]), by_rssi);
    ESP_LOGI(TAG, "scan found %u networks", (unsigned)s_scan_count);
}

esp_err_t net_portal_start(void) {
    esp_timer_stop(s_linger_timer);
    timers_stop();
    s_mode = MODE_PORTAL;
    s_setup = NET_SETUP_WAITING;
    esp_wifi_disconnect();
    if (!s_portal_up) scan_networks();

    esp_err_t e = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (e != ESP_OK) return e;
    wifi_config_t ap;
    memset(&ap, 0, sizeof(ap));
    memcpy(ap.ap.ssid, s_ap_ssid, strlen(s_ap_ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ap.ap.max_connection = 3;
    if ((e = esp_wifi_set_config(WIFI_IF_AP, &ap)) != ESP_OK) return e;

    // DHCP option 114 announces the form page to phones that support it.
    esp_netif_dhcps_stop(s_ap);
    e = esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, s_captive_uri,
                               strlen(s_captive_uri));
    if (e != ESP_OK) ESP_LOGW(TAG, "DHCP captive URI not set: %s", esp_err_to_name(e));
    esp_netif_dhcps_start(s_ap);

    if (!s_portal_up) {
        if ((e = portal_start()) != ESP_OK) return e;
        s_portal_up = true;
    }
    ESP_LOGI(TAG, "setup hotspot \"%s\" up", s_ap_ssid);
    return ESP_OK;
}

void net_portal_stop(void) {
    if (!s_portal_up) return;
    if (s_setup == NET_SETUP_OK) {
        esp_timer_stop(s_linger_timer);
        esp_timer_start_once(s_linger_timer, PORTAL_LINGER_US);
    } else {
        portal_teardown();
    }
}

esp_err_t net_try_credentials(const char *ssid, const char *pass) {
    if (s_mode != MODE_PORTAL && s_mode != MODE_TRYING) return ESP_ERR_INVALID_STATE;
    timers_stop();
    strncpy(s_ssid, ssid, sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = '\0';
    strncpy(s_pass, pass, sizeof(s_pass) - 1);
    s_pass[sizeof(s_pass) - 1] = '\0';
    s_retries = 0;
    s_mode = MODE_TRYING;
    s_setup = NET_SETUP_TRYING;
    ESP_LOGI(TAG, "trying form Wi-Fi \"%s\"", s_ssid);
    post(NET_EV_SUBMIT);
    sta_configure(s_ssid, s_pass);
    start_connect();
    esp_timer_start_once(s_timeout_timer, CONNECT_TIMEOUT_US);
    return ESP_OK;
}

net_setup_state_t net_setup_state(void) {
    return s_setup;
}

const char *net_trying_ssid(void) {
    return s_ssid;
}

size_t net_scan_results(const net_ap_t **list) {
    *list = s_scan;
    return s_scan_count;
}

const char *net_ap_ssid(void) {
    return s_ap_ssid;
}

bool net_sta_info(char *ssid, size_t ssid_cap, char *ip, size_t ip_cap, int *rssi) {
    if (s_mode != MODE_ONLINE) return false;
    wifi_ap_record_t rec;
    if (esp_wifi_sta_get_ap_info(&rec) != ESP_OK) return false;
    snprintf(ssid, ssid_cap, "%s", (const char *)rec.ssid);
    *rssi = rec.rssi;
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(s_sta, &info) == ESP_OK) snprintf(ip, ip_cap, IPSTR, IP2STR(&info.ip));
    else snprintf(ip, ip_cap, "-");
    return true;
}
