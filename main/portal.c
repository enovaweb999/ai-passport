// main/portal.c - see portal.h.
//
// The page (portal.html, embedded) holds all of its own text; this file only
// fills in the scanned network list and answers JSON. Phones probe well-known
// URLs to detect a captive portal: those, and every unknown path, redirect to the
// form so the system "sign in to network" sheet opens it.
#include "portal.h"

#include <stdio.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "form.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "net.h"

static const char *TAG = "portal";

#define PORTAL_FORM_MAX 1024
#define DNS_PORT 53
#define AP_IP_BYTES { 192, 168, 4, 1 }

extern const char portal_html_start[] asm("_binary_portal_html_start");
extern const char portal_html_end[] asm("_binary_portal_html_end");

static httpd_handle_t s_httpd;
static TaskHandle_t s_dns_task;
static volatile bool s_dns_run;
static int s_dns_sock = -1;

// ------------------------------------------------------------------ HTTP

static esp_err_t send_page(httpd_req_t *req) {
    static const char MARK[] = "<!--OPTIONS-->";
    const size_t total = (size_t)(portal_html_end - portal_html_start);
    const char *mark = NULL;
    for (size_t i = 0; i + sizeof(MARK) - 1 <= total; i++) {
        if (memcmp(portal_html_start + i, MARK, sizeof(MARK) - 1) == 0) {
            mark = portal_html_start + i;
            break;
        }
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (!mark) return httpd_resp_send(req, portal_html_start, (ssize_t)total);

    esp_err_t e = httpd_resp_send_chunk(req, portal_html_start, mark - portal_html_start);
    const net_ap_t *aps = NULL;
    const size_t n = net_scan_results(&aps);
    char esc[33 * 6 + 1];
    char line[sizeof(esc) * 2 + 80];
    for (size_t i = 0; i < n && e == ESP_OK; i++) {
        if (!form_html_escape(aps[i].ssid, esc, sizeof(esc))) continue;
        const int bars = aps[i].rssi >= -55 ? 3 : (aps[i].rssi >= -70 ? 2 : 1);
        snprintf(line, sizeof(line), "<option value=\"%s\" data-open=\"%d\" data-bars=\"%d\">%s</option>", esc,
                 aps[i].open ? 1 : 0, bars, esc);
        e = httpd_resp_send_chunk(req, line, HTTPD_RESP_USE_STRLEN);
    }
    const char *tail = mark + sizeof(MARK) - 1;
    if (e == ESP_OK) e = httpd_resp_send_chunk(req, tail, portal_html_end - tail);
    if (e == ESP_OK) e = httpd_resp_send_chunk(req, NULL, 0);
    return e;
}

static esp_err_t h_root(httpd_req_t *req) {
    return send_page(req);
}

static esp_err_t send_json(httpd_req_t *req, const char *json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t h_save(httpd_req_t *req) {
    if (req->content_len == 0 || req->content_len > PORTAL_FORM_MAX) {
        return send_json(req, "{\"ok\":false,\"err\":\"size\"}");
    }
    char body[PORTAL_FORM_MAX + 1];
    size_t got = 0;
    while (got < req->content_len) {
        const int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) return ESP_FAIL;
        got += (size_t)r;
    }
    body[got] = '\0';

    char ssid[FORM_SSID_MAX + 1], pass[FORM_PASS_MAX + 1];
    const form_result_t fr = form_parse_wifi(body, got, ssid, pass);
    memset(body, 0, sizeof(body));
    static const char *ERR[] = { "", "no_ssid", "ssid_long", "pass_short", "pass_long", "encoding" };
    if (fr != FORM_OK) {
        char json[64];
        snprintf(json, sizeof(json), "{\"ok\":false,\"err\":\"%s\"}", ERR[fr]);
        return send_json(req, json);
    }
    const esp_err_t e = net_try_credentials(ssid, pass);
    memset(pass, 0, sizeof(pass));
    return send_json(req, e == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"busy\"}");
}

static esp_err_t h_status(httpd_req_t *req) {
    static const char *STATE[] = { "waiting", "trying", "failed", "ok" };
    char ssid[33 * 6 + 1];
    if (!form_json_escape(net_trying_ssid(), ssid, sizeof(ssid))) ssid[0] = '\0';
    char json[sizeof(ssid) + 64];
    snprintf(json, sizeof(json), "{\"state\":\"%s\",\"ssid\":\"%s\"}", STATE[net_setup_state()], ssid);
    return send_json(req, json);
}

static esp_err_t redirect_home(httpd_req_t *req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t h_probe(httpd_req_t *req) {
    return redirect_home(req);
}

static esp_err_t h_not_found(httpd_req_t *req, httpd_err_code_t err) {
    (void)err;
    return redirect_home(req);
}

static esp_err_t http_start(void) {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 16;
    cfg.max_open_sockets = 5;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 6144;
    esp_err_t e = httpd_start(&s_httpd, &cfg);
    if (e != ESP_OK) return e;
    const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_root },
        { .uri = "/save", .method = HTTP_POST, .handler = h_save },
        { .uri = "/status", .method = HTTP_GET, .handler = h_status },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) httpd_register_uri_handler(s_httpd, &uris[i]);
    static const char *PROBES[] = {
        "/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html",
        "/ncsi.txt", "/connecttest.txt", "/redirect", "/canonical.html", "/success.txt",
    };
    for (size_t i = 0; i < sizeof(PROBES) / sizeof(PROBES[0]); i++) {
        const httpd_uri_t u = { .uri = PROBES[i], .method = HTTP_GET, .handler = h_probe };
        httpd_register_uri_handler(s_httpd, &u);
    }
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, h_not_found);
    return ESP_OK;
}

// ------------------------------------------------------------------- DNS
// Answer every A query with the hotspot address; other types get an empty answer.

static size_t dns_answer(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap) {
    if (qlen < 12 || qlen > cap - 16) return 0;
    if (q[2] & 0x80) return 0;                    // a response, not a query
    if (((q[4] << 8) | q[5]) != 1) return 0;      // exactly one question
    size_t i = 12;
    while (i < qlen && q[i] != 0) {
        if (q[i] & 0xC0) return 0;                // no compression in questions
        i += (size_t)q[i] + 1;
    }
    if (i + 5 > qlen) return 0;
    const size_t qend = i + 5;                    // NUL + type + class
    const uint16_t qtype = (uint16_t)((q[i + 1] << 8) | q[i + 2]);
    memcpy(out, q, qend);
    out[2] = 0x81;                                // response, recursion desired
    out[3] = 0x80;                                // recursion available, no error
    out[6] = 0;
    out[7] = qtype == 1 ? 1 : 0;                  // answer count
    out[8] = out[9] = out[10] = out[11] = 0;
    size_t n = qend;
    if (qtype == 1) {
        static const uint8_t ip[4] = AP_IP_BYTES;
        const uint8_t ans[] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, ip[0], ip[1], ip[2], ip[3] };
        memcpy(out + n, ans, sizeof(ans));
        n += sizeof(ans);
    }
    return n;
}

static void dns_task(void *arg) {
    (void)arg;
    uint8_t in[256], out[300];
    while (s_dns_run) {
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        const int r = recvfrom(s_dns_sock, in, sizeof(in), 0, (struct sockaddr *)&from, &flen);
        if (r <= 0) continue;  // timeout: re-check s_dns_run
        const size_t n = dns_answer(in, (size_t)r, out, sizeof(out));
        if (n) sendto(s_dns_sock, out, n, 0, (struct sockaddr *)&from, flen);
    }
    close(s_dns_sock);
    s_dns_sock = -1;
    s_dns_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t dns_start(void) {
    s_dns_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_dns_sock < 0) return ESP_FAIL;
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(DNS_PORT) };
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(s_dns_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (bind(s_dns_sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s_dns_sock);
        s_dns_sock = -1;
        return ESP_FAIL;
    }
    s_dns_run = true;
    if (xTaskCreate(dns_task, "portal_dns", 3072, NULL, 4, &s_dns_task) != pdPASS) {
        s_dns_run = false;
        close(s_dns_sock);
        s_dns_sock = -1;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void dns_stop(void) {
    if (!s_dns_task) return;
    s_dns_run = false;
    for (int i = 0; i < 30 && s_dns_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_dns_task) ESP_LOGW(TAG, "DNS task did not stop");
}

esp_err_t portal_start(void) {
    esp_err_t e = http_start();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server: %s", esp_err_to_name(e));
        return e;
    }
    if (dns_start() != ESP_OK) ESP_LOGW(TAG, "DNS redirect unavailable; open http://192.168.4.1 by hand");
    return ESP_OK;
}

void portal_stop(void) {
    dns_stop();
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
}
