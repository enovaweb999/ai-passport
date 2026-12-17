// main/form.c - see form.h.
#include "form.h"

#include <string.h>

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int form_url_decode(const char *in, size_t in_len, char *out, size_t cap) {
    if (!out || cap == 0) return -1;
    size_t n = 0;
    for (size_t i = 0; i < in_len; i++) {
        char c = in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= in_len) {
                out[0] = '\0';
                return -1;
            }
            int hi = hexval(in[i + 1]);
            int lo = hexval(in[i + 2]);
            if (hi < 0 || lo < 0) {
                out[0] = '\0';
                return -1;
            }
            c = (char)(hi * 16 + lo);
            i += 2;
        }
        if (c == '\0' || n + 1 >= cap) {
            out[0] = '\0';
            return -1;
        }
        out[n++] = c;
    }
    out[n] = '\0';
    return (int)n;
}

// Find key's raw value in body; returns pointer + length, or NULL.
static const char *find_field(const char *body, size_t len, const char *key, size_t *vlen) {
    const size_t klen = strlen(key);
    size_t i = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && body[end] != '&') end++;
        if (end - i > klen && memcmp(body + i, key, klen) == 0 && body[i + klen] == '=') {
            *vlen = end - (i + klen + 1);
            return body + i + klen + 1;
        }
        i = end + 1;
    }
    return NULL;
}

form_result_t form_parse_wifi(const char *body, size_t len, char *ssid, char *pass) {
    char tmp[3 * FORM_PASS_MAX + 1];
    ssid[0] = '\0';
    pass[0] = '\0';

    size_t vlen = 0;
    const char *v = find_field(body, len, "ssid_text", &vlen);
    int n = -1;
    if (v && vlen > 0) {
        n = form_url_decode(v, vlen, tmp, sizeof(tmp));
        if (n < 0) return FORM_ERR_BAD_ENCODING;
    }
    if (n <= 0) {
        v = find_field(body, len, "ssid", &vlen);
        if (!v || vlen == 0) return FORM_ERR_NO_SSID;
        n = form_url_decode(v, vlen, tmp, sizeof(tmp));
        if (n < 0) return FORM_ERR_BAD_ENCODING;
    }
    if (n == 0) return FORM_ERR_NO_SSID;
    if (n > FORM_SSID_MAX) return FORM_ERR_SSID_LONG;
    memcpy(ssid, tmp, (size_t)n + 1);

    v = find_field(body, len, "pass", &vlen);
    if (v && vlen > 0) {
        n = form_url_decode(v, vlen, tmp, sizeof(tmp));
        if (n < 0) {
            ssid[0] = '\0';
            return FORM_ERR_BAD_ENCODING;
        }
        if (n > FORM_PASS_MAX) {
            ssid[0] = '\0';
            return FORM_ERR_PASS_LONG;
        }
        if (n > 0 && n < 8) {
            ssid[0] = '\0';
            return FORM_ERR_PASS_SHORT;
        }
        memcpy(pass, tmp, (size_t)n + 1);
    }
    return FORM_OK;
}

bool form_html_escape(const char *in, char *out, size_t cap) {
    size_t n = 0;
    for (const char *p = in; *p; p++) {
        const char *rep = NULL;
        switch (*p) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&#39;"; break;
        default: break;
        }
        const size_t add = rep ? strlen(rep) : 1;
        if (n + add + 1 > cap) {
            if (cap) out[0] = '\0';
            return false;
        }
        if (rep) memcpy(out + n, rep, add);
        else out[n] = *p;
        n += add;
    }
    if (cap == 0) return false;
    out[n] = '\0';
    return true;
}

bool form_json_escape(const char *in, char *out, size_t cap) {
    static const char HEX[] = "0123456789abcdef";
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        char buf[7];
        size_t add;
        if (*p == '"' || *p == '\\') {
            buf[0] = '\\';
            buf[1] = (char)*p;
            add = 2;
        } else if (*p < 0x20) {
            memcpy(buf, "\\u00", 4);
            buf[4] = HEX[*p >> 4];
            buf[5] = HEX[*p & 15];
            add = 6;
        } else {
            buf[0] = (char)*p;
            add = 1;
        }
        if (n + add + 1 > cap) {
            if (cap) out[0] = '\0';
            return false;
        }
        memcpy(out + n, buf, add);
        n += add;
    }
    if (cap == 0) return false;
    out[n] = '\0';
    return true;
}
