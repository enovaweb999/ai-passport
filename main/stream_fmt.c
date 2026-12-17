// main/stream_fmt.c - see stream_fmt.h.
#include "stream_fmt.h"

#include <ctype.h>
#include <string.h>

static int ci_prefix(const char *s, const char *prefix) {
    for (; *prefix; s++, prefix++) {
        if (tolower((unsigned char)*s) != *prefix) return 0;
    }
    return 1;
}

stream_fmt_t stream_fmt_from_content_type(const char *ct) {
    if (!ct) return STREAM_FMT_UNKNOWN;
    while (*ct == ' ') ct++;
    static const struct { const char *prefix; stream_fmt_t fmt; } MAP[] = {
        { "audio/mpegurl", STREAM_FMT_HLS },
        { "audio/x-mpegurl", STREAM_FMT_HLS },
        { "application/vnd.apple.mpegurl", STREAM_FMT_HLS },
        { "application/x-mpegurl", STREAM_FMT_HLS },
        { "audio/mpeg", STREAM_FMT_MP3 },
        { "audio/mp3", STREAM_FMT_MP3 },
        { "audio/x-mp3", STREAM_FMT_MP3 },
        { "audio/aacp", STREAM_FMT_AAC },
        { "audio/aac", STREAM_FMT_AAC },
        { "audio/x-aac", STREAM_FMT_AAC },
        { "text/", STREAM_FMT_TEXT },
        { "application/json", STREAM_FMT_TEXT },
    };
    for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
        if (ci_prefix(ct, MAP[i].prefix)) return MAP[i].fmt;
    }
    return STREAM_FMT_UNKNOWN;
}

// MPEG audio layer III frame length, or 0 if the header is not valid.
static size_t mp3_frame_len(const uint8_t *h) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
    const int ver = (h[1] >> 3) & 3;    // 0 = 2.5, 2 = 2, 3 = 1
    const int layer = (h[1] >> 1) & 3;  // 1 = layer III
    const int bri = h[2] >> 4;
    const int sri = (h[2] >> 2) & 3;
    const int pad = (h[2] >> 1) & 1;
    if (ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) return 0;
    static const int BR_V1[] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
    static const int BR_V2[] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };
    static const int SR[3][3] = { { 11025, 12000, 8000 }, { 0, 0, 0 }, { 22050, 24000, 16000 } };
    static const int SR_V1[] = { 44100, 48000, 32000 };
    const int br = (ver == 3 ? BR_V1[bri] : BR_V2[bri]) * 1000;
    const int sr = ver == 3 ? SR_V1[sri] : SR[ver][sri];
    if (sr == 0) return 0;
    const int coef = ver == 3 ? 144 : 72;
    return (size_t)(coef * br / sr + pad);
}

// ADTS frame length, or 0 if the header is not valid.
static size_t adts_frame_len(const uint8_t *h) {
    if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0) return 0;
    const int sri = (h[2] >> 2) & 0xF;
    if (sri > 12) return 0;
    const size_t len = ((size_t)(h[3] & 3) << 11) | ((size_t)h[4] << 3) | (h[5] >> 5);
    return len > 7 ? len : 0;
}

stream_fmt_t stream_fmt_sniff(const uint8_t *d, size_t len) {
    if (!d || len < 4) return STREAM_FMT_UNKNOWN;
    size_t start = 0;
    while (start < len && (d[start] == ' ' || d[start] == '\r' || d[start] == '\n' || d[start] == '\t')) start++;
    if (len - start >= 7 && memcmp(d + start, "#EXTM3U", 7) == 0) return STREAM_FMT_HLS;
    if (start < len && (d[start] == '<' || d[start] == '{')) return STREAM_FMT_TEXT;

    size_t i = 0;
    if (len >= 10 && memcmp(d, "ID3", 3) == 0) {
        // Skip the ID3v2 tag (synchsafe size) to reach the first frame.
        const size_t tag = ((size_t)(d[6] & 0x7F) << 21) | ((size_t)(d[7] & 0x7F) << 14) |
                           ((size_t)(d[8] & 0x7F) << 7) | (size_t)(d[9] & 0x7F);
        i = 10 + tag;
        if (i >= len) return STREAM_FMT_MP3;  // a tag this large only precedes MPEG audio here
    }
    for (; i + 6 < len; i++) {
        if (d[i] != 0xFF) continue;
        size_t fl = adts_frame_len(d + i);
        if (fl && i + fl + 1 < len && adts_frame_len(d + i + fl)) return STREAM_FMT_AAC;
        fl = mp3_frame_len(d + i);
        if (fl && i + fl + 3 < len && mp3_frame_len(d + i + fl)) return STREAM_FMT_MP3;
    }
    return STREAM_FMT_UNKNOWN;
}

stream_fmt_t stream_fmt_choose(stream_fmt_t from_header, stream_fmt_t sniffed, station_codec_t hint) {
    // Text / playlists from either source are never decodable audio.
    if (from_header == STREAM_FMT_TEXT || sniffed == STREAM_FMT_TEXT) return STREAM_FMT_TEXT;
    if (from_header == STREAM_FMT_HLS || sniffed == STREAM_FMT_HLS) return STREAM_FMT_HLS;
    if (from_header == STREAM_FMT_MP3 || from_header == STREAM_FMT_AAC) return from_header;
    if (sniffed == STREAM_FMT_MP3 || sniffed == STREAM_FMT_AAC) return sniffed;
    if (hint == STATION_CODEC_MP3) return STREAM_FMT_MP3;
    if (hint == STATION_CODEC_AAC) return STREAM_FMT_AAC;
    return STREAM_FMT_UNKNOWN;
}
