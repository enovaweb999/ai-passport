// main/stream_fmt.h - pick the audio decoder for a stream (pure C, host-tested).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "stations.h"

typedef enum {
    STREAM_FMT_UNKNOWN = 0,
    STREAM_FMT_MP3,
    STREAM_FMT_AAC,   // ADTS
    STREAM_FMT_HLS,   // playlist; not supported in phase 1
    STREAM_FMT_TEXT,  // an HTML / JSON error page instead of audio
} stream_fmt_t;

// From a Content-Type header value (may be NULL); parameters are ignored.
stream_fmt_t stream_fmt_from_content_type(const char *content_type);

// From the first bytes of the body: ID3 / MPEG frame sync, ADTS sync, #EXTM3U,
// or '<' / '{' for error pages. Needs two consecutive frame headers to accept
// MP3 or AAC, so random bytes rarely match.
stream_fmt_t stream_fmt_sniff(const uint8_t *data, size_t len);

// Final choice: a decisive Content-Type wins, then the sniffed bytes, then the
// station's declared codec.
stream_fmt_t stream_fmt_choose(stream_fmt_t from_header, stream_fmt_t sniffed, station_codec_t hint);
