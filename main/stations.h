// main/stations.h - Taiwan internet radio station list (pure data, host-tested).
//
// Every URL was checked from a desktop on 2026-12-16: the revma.com AAC streams
// answer plain HTTP with a 302 to a short-lived tokenised URL (follow it, do not
// store it); the others are direct Icecast/SHOUTcast MP3 streams.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    STATION_CODEC_AUTO = 0,  // decide from Content-Type, then from the first bytes
    STATION_CODEC_MP3,
    STATION_CODEC_AAC,       // ADTS AAC (LC or HE-AAC with implicit SBR)
} station_codec_t;

typedef struct {
    const char *name;   // shown large on the player screen
    const char *group;  // short tag: 新竹 / 新聞 / 音樂 / 綜合 / 英語 / 客家
    const char *url;    // plain http:// stream URL
    station_codec_t codec;
} station_t;

extern const station_t STATIONS[];
extern const size_t STATION_COUNT;

// Index of the station the first boot starts on (IC之音竹科廣播).
#define STATION_DEFAULT 0

// Wrap any (possibly negative) index into [0, STATION_COUNT).
size_t station_wrap(int index);

// A stored index from NVS may come from an older firmware with a longer list.
size_t station_sanitize(uint32_t stored);
