// main/form.h - setup web form helpers (pure C, host-tested).
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define FORM_SSID_MAX 32  // bytes, IEEE 802.11 limit
#define FORM_PASS_MAX 64  // bytes, WPA2 passphrase limit (63 chars) or 64 hex

typedef enum {
    FORM_OK = 0,
    FORM_ERR_NO_SSID,      // ssid missing or empty
    FORM_ERR_SSID_LONG,
    FORM_ERR_PASS_SHORT,   // 1..7 characters: WPA2 needs 8+, open networks use none
    FORM_ERR_PASS_LONG,
    FORM_ERR_BAD_ENCODING, // broken %xx escape or embedded NUL
} form_result_t;

// Decode application/x-www-form-urlencoded "a=b&c=d". The manual "ssid_text"
// field wins over the "ssid" select when it is not empty. Outputs are NUL
// terminated; ssid needs FORM_SSID_MAX + 1 bytes, pass FORM_PASS_MAX + 1 bytes.
form_result_t form_parse_wifi(const char *body, size_t len, char *ssid, char *pass);

// Decode one urlencoded value into out (cap includes the NUL). Returns the
// decoded length, or -1 on a bad escape, embedded NUL, or overflow.
int form_url_decode(const char *in, size_t in_len, char *out, size_t cap);

// Escape &, <, >, ", ' for HTML text / attribute values. Returns false (and an
// empty string) when out is too small.
bool form_html_escape(const char *in, char *out, size_t cap);

// Escape for a JSON string body: \" \\ and control characters as \u00XX.
// UTF-8 passes through. Returns false (and an empty string) when out is too small.
bool form_json_escape(const char *in, char *out, size_t cap);
