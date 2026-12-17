// main/player.h - internet radio player: HTTP stream -> MP3/AAC decoder -> ES8311.
//
// Two tasks: a reader (HTTP, follows redirects) fills a stream buffer; the player
// task decodes and writes PCM (mono) to bsp_audio. Commands are asynchronous and
// the newest one wins. Each play request carries a session number; events report
// it so the caller can drop events from a stream it already replaced.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    PLAYER_EV_BUFFERING = 0,
    PLAYER_EV_PLAYING,
    PLAYER_EV_ERROR,
} player_event_t;

typedef void (*player_event_cb_t)(player_event_t ev, uint32_t session);

typedef struct {
    char codec[8];         // "MP3" / "AAC" / ""
    uint32_t sample_rate;  // decoded output rate
    uint8_t channels;      // source channels
    uint32_t kbps;         // decoder-reported bitrate, 0 when unknown
    uint32_t underruns;    // times playback paused to rebuffer
    uint32_t min_free_heap;
} player_stats_t;

// bsp_audio_init() must have succeeded first.
esp_err_t player_init(player_event_cb_t cb);

void player_play(size_t station, uint32_t session);
void player_stop(uint32_t session);

// Applied by the player task between writes (never races a format change).
void player_set_volume(uint8_t percent);

void player_get_stats(player_stats_t *out);
