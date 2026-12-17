// main/player.c - see player.h.
//
// Memory budget (no PSRAM): stream buffer 20 KiB, decoder input 4 KiB, PCM grows
// to what the decoder asks for (MP3 4.5 KiB, HE-AAC 8 KiB), reader stack 5 KiB,
// player stack 7 KiB, plus the decoder's own state. All of it is allocated per
// stream and freed when the stream stops.
#include "player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_audio.h"
#include "esp_aac_dec.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "stations.h"
#include "stream_fmt.h"

static const char *TAG = "player";

#define SB_SIZE (20 * 1024)
#define PREBUFFER_BYTES (8 * 1024)
#define REBUFFER_BYTES (6 * 1024)
#define IN_CAP 4096
#define READ_CHUNK 1536
#define PCM_START 4608
#define PCM_MAX (16 * 1024)
#define HTTP_TIMEOUT_MS 4000
#define CONNECT_WAIT_MS 15000
#define STALL_BUFFERING_MS 800
#define STALL_FAIL_MS 15000
#define DECODE_ERR_MAX 40
#define READER_STACK 5120
#define PLAYER_STACK 7168
#define READER_PRIO 5
#define PLAYER_PRIO 6
#define USER_AGENT "TWRadio/1.0 (FoloToy AI Passport)"

typedef enum { CMD_PLAY = 0, CMD_STOP } cmd_kind_t;

typedef struct {
    cmd_kind_t kind;
    size_t station;
    uint32_t session;
} cmd_t;

typedef struct {
    const station_t *st;
    StreamBufferHandle_t sb;
    SemaphoreHandle_t exited;
    volatile bool stop;
    volatile bool done;     // reader finished (ended, failed or stopped)
    volatile bool failed;   // reader hit an error or the stream ended
    volatile bool headers;  // a 200 response arrived
    char content_type[48];
} reader_ctx_t;

static player_event_cb_t s_cb;
static QueueHandle_t s_cmdq;
static volatile int s_volume_pending = -1;
static player_stats_t s_stats;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;

static void post(player_event_t ev, uint32_t session) {
    if (s_cb) s_cb(ev, session);
}

static bool cmd_pending(void) {
    cmd_t c;
    return xQueuePeek(s_cmdq, &c, 0) == pdTRUE;
}

static void apply_volume(void) {
    const int v = s_volume_pending;
    if (v >= 0) {
        s_volume_pending = -1;
        bsp_audio_set_volume((uint8_t)v);
    }
}

static void note_heap(void) {
    const uint32_t f = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    taskENTER_CRITICAL(&s_stats_lock);
    if (s_stats.min_free_heap == 0 || f < s_stats.min_free_heap) s_stats.min_free_heap = f;
    taskEXIT_CRITICAL(&s_stats_lock);
}

// ------------------------------------------------------------------ reader

static esp_err_t on_http_event(esp_http_client_event_t *e) {
    reader_ctx_t *c = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value &&
        strcasecmp(e->header_key, "Content-Type") == 0) {
        snprintf(c->content_type, sizeof(c->content_type), "%s", e->header_value);
    }
    return ESP_OK;
}

static bool open_stream(esp_http_client_handle_t h, reader_ctx_t *c) {
    for (int hop = 0; hop < 5 && !c->stop; hop++) {
        c->content_type[0] = '\0';
        esp_err_t e = esp_http_client_open(h, 0);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "connect failed: %s", esp_err_to_name(e));
            return false;
        }
        esp_http_client_fetch_headers(h);
        const int status = esp_http_client_get_status_code(h);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            e = esp_http_client_set_redirection(h);
            esp_http_client_close(h);
            if (e != ESP_OK) return false;
            continue;
        }
        if (status != 200) {
            ESP_LOGW(TAG, "HTTP %d", status);
            esp_http_client_close(h);
            return false;
        }
        return true;
    }
    return false;
}

static void reader_task(void *arg) {
    reader_ctx_t *c = arg;
    esp_http_client_config_t cfg = {
        .url = c->st->url,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .user_agent = USER_AGENT,
        .disable_auto_redirect = true,
        .keep_alive_enable = false,
        .event_handler = on_http_event,
        .user_data = c,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    char *buf = malloc(READ_CHUNK);
    bool ok = h && buf;
    if (ok) {
        esp_http_client_set_header(h, "Accept", "*/*");
        ok = open_stream(h, c);
    }
    c->headers = ok;
    int idle_ms = 0;
    while (ok && !c->stop) {
        const int n = esp_http_client_read(h, buf, READ_CHUNK);
        if (n > 0) {
            idle_ms = 0;
            size_t off = 0;
            while (off < (size_t)n && !c->stop) {
                off += xStreamBufferSend(c->sb, buf + off, (size_t)n - off, pdMS_TO_TICKS(200));
            }
        } else if (n == -ESP_ERR_HTTP_EAGAIN) {
            idle_ms += HTTP_TIMEOUT_MS;
            if (idle_ms >= STALL_FAIL_MS) {
                ESP_LOGW(TAG, "no data for %d ms", idle_ms);
                ok = false;
            }
        } else {
            if (n == 0) ESP_LOGW(TAG, "stream ended");
            else ESP_LOGW(TAG, "read error %d", n);
            ok = false;
        }
    }
    if (h) {
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
    }
    free(buf);
    c->failed = !ok && !c->stop;
    c->done = true;
    SemaphoreHandle_t exited = c->exited;
    xSemaphoreGive(exited);
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ player

typedef struct {
    reader_ctx_t *rc;  // heap: a reader that fails to stop must never write into a stack frame
    TaskHandle_t reader;
    esp_audio_simple_dec_handle_t dec;
    uint8_t *in;
    size_t in_len;
    uint8_t *pcm;
    size_t pcm_cap;
    uint32_t rate;
    uint8_t out_ch;  // format currently set on the codec (always mono)
    bool playing;
} session_t;

static void session_free(session_t *s) {
    bool reader_gone = true;
    if (s->reader) {
        s->rc->stop = true;
        // The reader blocks at most one HTTP timeout (or one stream-buffer send).
        reader_gone = xSemaphoreTake(s->rc->exited, pdMS_TO_TICKS(HTTP_TIMEOUT_MS + 3000)) == pdTRUE;
        // Never free memory a live task may still touch: leak it instead.
        if (!reader_gone) ESP_LOGE(TAG, "reader did not stop; leaking its buffers");
    }
    if (s->dec) esp_audio_simple_dec_close(s->dec);
    free(s->in);
    free(s->pcm);
    if (s->rc && reader_gone) {
        if (s->rc->sb) vStreamBufferDelete(s->rc->sb);
        if (s->rc->exited) vSemaphoreDelete(s->rc->exited);
        free(s->rc);
    }
    memset(s, 0, sizeof(*s));
}

// Wait until the stream buffer holds `want` bytes. False on a new command, a
// finished reader with nothing left, or timeout.
static bool wait_fill(session_t *s, size_t want, int timeout_ms) {
    for (int t = 0; t < timeout_ms; t += 50) {
        if (cmd_pending()) return false;
        apply_volume();
        const size_t have = xStreamBufferBytesAvailable(s->rc->sb);
        if (have >= want) return true;
        if (s->rc->done) return have > 0;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}

static bool open_decoder(session_t *s, stream_fmt_t fmt) {
    esp_audio_simple_dec_cfg_t cfg = { .use_frame_dec = false };
    esp_aac_dec_cfg_t aac = ESP_AAC_DEC_CONFIG_DEFAULT();
    if (fmt == STREAM_FMT_AAC) {
        // The revma streams are HE-AAC (22.05 / 24 kHz AAC-LC core + implicit SBR).
        // Measured in the simulator: 77 KB free before opening, 30 KB after the
        // AAC-LC decoder and I2S are up; the SBR part needs about 30 KB more, so
        // decode the core band only (treble up to ~10 kHz, beyond the badge's
        // small speaker anyway) and keep the headroom for Wi-Fi bursts.
        aac.aac_plus_enable = false;
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
        cfg.dec_cfg = &aac;
        cfg.cfg_size = sizeof(aac);
    } else {
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    }
    ESP_LOGI(TAG, "before decoder: heap free %u, largest block %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    const esp_audio_err_t r = esp_audio_simple_dec_open(&cfg, &s->dec);
    if (r != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "decoder open failed: %d", r);
        s->dec = NULL;
        return false;
    }
    taskENTER_CRITICAL(&s_stats_lock);
    snprintf(s_stats.codec, sizeof(s_stats.codec), "%s", fmt == STREAM_FMT_AAC ? "AAC" : "MP3");
    taskEXIT_CRITICAL(&s_stats_lock);
    return true;
}

// Downmix interleaved stereo to mono in place; returns the mono byte count.
static size_t to_mono(int16_t *pcm, size_t bytes, uint8_t ch) {
    if (ch != 2) return bytes;
    const size_t frames = bytes / 4;
    for (size_t i = 0; i < frames; i++) pcm[i] = (int16_t)(((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2);
    return frames * 2;
}

static bool output(session_t *s, uint32_t session, uint8_t *pcm, size_t bytes) {
    esp_audio_simple_dec_info_t info;
    if (esp_audio_simple_dec_get_info(s->dec, &info) != ESP_AUDIO_ERR_OK || info.bits_per_sample != 16) {
        return false;
    }
    if (info.sample_rate != s->rate || s->out_ch != 1) {
        if (bsp_audio_set_format(info.sample_rate, 16, 1) != ESP_OK) {
            ESP_LOGE(TAG, "codec format %lu Hz failed", (unsigned long)info.sample_rate);
            return false;
        }
        s->rate = info.sample_rate;
        s->out_ch = 1;
        ESP_LOGI(TAG, "output %lu Hz (source %u ch, %lu kbps); heap free %u, largest block %u",
                 (unsigned long)info.sample_rate, info.channel, (unsigned long)(info.bitrate / 1000),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        taskENTER_CRITICAL(&s_stats_lock);
        s_stats.sample_rate = info.sample_rate;
        s_stats.channels = info.channel;
        s_stats.kbps = info.bitrate / 1000;
        taskEXIT_CRITICAL(&s_stats_lock);
    }
    const size_t mono = to_mono((int16_t *)pcm, bytes, info.channel);
    if (bsp_audio_write(pcm, mono) != ESP_OK) return false;
    if (!s->playing) {
        s->playing = true;
        note_heap();
        post(PLAYER_EV_PLAYING, session);
    }
    return true;
}

// Feed everything in s->in to the decoder. False on a fatal decode problem.
// *progress tells whether any input was consumed or any audio produced.
static bool decode_input(session_t *s, uint32_t session, int *errors, bool *progress) {
    *progress = false;
    esp_audio_simple_dec_raw_t raw = { .buffer = s->in, .len = (uint32_t)s->in_len };
    while (raw.len > 0) {
        if (cmd_pending()) break;
        esp_audio_simple_dec_out_t out = { .buffer = s->pcm, .len = (uint32_t)s->pcm_cap };
        const esp_audio_err_t r = esp_audio_simple_dec_process(s->dec, &raw, &out);
        if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            if (out.needed_size > PCM_MAX) return false;
            uint8_t *bigger = realloc(s->pcm, out.needed_size);
            if (!bigger) return false;
            s->pcm = bigger;
            s->pcm_cap = out.needed_size;
            continue;
        }
        if (r != ESP_AUDIO_ERR_OK) {
            // A damaged frame: skip one byte so the parser can resync.
            if (++*errors > DECODE_ERR_MAX) {
                ESP_LOGW(TAG, "too many decode errors (%d)", r);
                return false;
            }
            raw.consumed = raw.consumed ? raw.consumed : 1;
        } else if (out.decoded_size) {
            *errors = 0;
            if (!output(s, session, out.buffer, out.decoded_size)) return false;
        }
        if (raw.consumed == 0 && out.decoded_size == 0) break;  // needs more input
        *progress = true;
        if (raw.consumed > raw.len) raw.consumed = raw.len;
        raw.buffer += raw.consumed;
        raw.len -= raw.consumed;
        apply_volume();
    }
    // Keep whatever was not consumed for the next round.
    const size_t left = raw.len;
    if (left && raw.buffer != s->in) memmove(s->in, raw.buffer, left);
    s->in_len = left;
    return true;
}

// Returns when a new command is queued (true) or the stream failed (false).
static bool play_session(size_t station, uint32_t session) {
    session_t s;
    memset(&s, 0, sizeof(s));
    s.rc = calloc(1, sizeof(*s.rc));
    if (!s.rc) {
        ESP_LOGE(TAG, "out of memory starting the stream");
        post(PLAYER_EV_ERROR, session);
        return false;
    }
    s.rc->st = &STATIONS[station_wrap((int)station)];
    s.rc->sb = xStreamBufferCreate(SB_SIZE, 1);
    s.rc->exited = xSemaphoreCreateBinary();
    s.in = malloc(IN_CAP);
    s.pcm = malloc(PCM_START);
    s.pcm_cap = PCM_START;
    bool ok = s.rc->sb && s.rc->exited && s.in && s.pcm;
    ESP_LOGI(TAG, "play %s (%s)", s.rc->st->name, s.rc->st->url);
    post(PLAYER_EV_BUFFERING, session);
    if (ok && xTaskCreate(reader_task, "radio_rx", READER_STACK, s.rc, READER_PRIO, &s.reader) != pdPASS) {
        s.reader = NULL;
        ok = false;
    }
    if (!ok) ESP_LOGE(TAG, "out of memory starting the stream");

    // Wait for the first data, then sniff it to pick the decoder.
    if (ok) ok = wait_fill(&s, PREBUFFER_BYTES, CONNECT_WAIT_MS) && s.rc->headers;
    stream_fmt_t fmt = STREAM_FMT_UNKNOWN;
    if (ok) {
        s.in_len = xStreamBufferReceive(s.rc->sb, s.in, IN_CAP, 0);
        fmt = stream_fmt_choose(stream_fmt_from_content_type(s.rc->content_type),
                                stream_fmt_sniff(s.in, s.in_len), s.rc->st->codec);
        ESP_LOGI(TAG, "Content-Type \"%s\" -> format %d", s.rc->content_type, (int)fmt);
        ok = (fmt == STREAM_FMT_MP3 || fmt == STREAM_FMT_AAC) && open_decoder(&s, fmt);
        note_heap();
    }

    int errors = 0;
    int stall_ms = 0;
    bool rebuffering = false;
    bool progress = true;
    while (ok && !cmd_pending()) {
        apply_volume();
        if (!progress && s.in_len == IN_CAP) {
            // The decoder will not take a full buffer: drop it rather than spin.
            s.in_len = 0;
            if (++errors > DECODE_ERR_MAX) {
                ok = false;
                break;
            }
        }
        if (s.in_len < IN_CAP) {
            // Block briefly unless the decoder still has work, so a stuck parser never spins.
            const size_t n = xStreamBufferReceive(s.rc->sb, s.in + s.in_len, IN_CAP - s.in_len,
                                                  (s.in_len && progress) ? 0 : pdMS_TO_TICKS(50));
            s.in_len += n;
            // Nothing new arrived and the decoder cannot use what it holds: a stall.
            if (n == 0 && (s.in_len == 0 || !progress)) {
                if (s.rc->done) {
                    ok = false;
                    break;
                }
                stall_ms += 50;
                if (stall_ms >= STALL_FAIL_MS) {
                    ESP_LOGW(TAG, "no playable audio for %d ms", stall_ms);
                    ok = false;
                    break;
                }
                if (stall_ms >= STALL_BUFFERING_MS && s.playing && !rebuffering) {
                    // Ran dry: say so, then refill before playing again.
                    rebuffering = true;
                    taskENTER_CRITICAL(&s_stats_lock);
                    s_stats.underruns++;
                    taskEXIT_CRITICAL(&s_stats_lock);
                    post(PLAYER_EV_BUFFERING, session);
                    if (!wait_fill(&s, REBUFFER_BYTES, STALL_FAIL_MS)) {
                        ok = cmd_pending();  // a new command is not a failure
                        break;
                    }
                    s.playing = false;  // the next decoded frame reports PLAYING again
                    rebuffering = false;
                    stall_ms = 0;
                }
                continue;
            }
            stall_ms = 0;
        }
        if (!decode_input(&s, session, &errors, &progress)) ok = false;
    }

    // The loop only ends with ok == true when a new command arrived.
    const bool replaced = cmd_pending();
    session_free(&s);
    if (!replaced) {
        ESP_LOGW(TAG, "stream stopped with an error");
        post(PLAYER_EV_ERROR, session);
    }
    return replaced;
}

static void player_task(void *arg) {
    (void)arg;
    cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_cmdq, &cmd, pdMS_TO_TICKS(200)) != pdTRUE) {
            apply_volume();
            continue;
        }
        cmd_t newer;
        while (xQueueReceive(s_cmdq, &newer, 0) == pdTRUE) cmd = newer;
        while (cmd.kind == CMD_PLAY) {
            if (!play_session(cmd.station, cmd.session)) break;  // failed: wait for a command
            if (xQueueReceive(s_cmdq, &cmd, 0) != pdTRUE) break;
            while (xQueueReceive(s_cmdq, &newer, 0) == pdTRUE) cmd = newer;
        }
        ESP_LOGI(TAG, "idle; stack left %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t));
    }
}

esp_err_t player_init(player_event_cb_t cb) {
    s_cb = cb;
    if (esp_audio_dec_register_default() != ESP_AUDIO_ERR_OK ||
        esp_audio_simple_dec_register_default() != ESP_AUDIO_ERR_OK) {
        return ESP_FAIL;
    }
    s_cmdq = xQueueCreate(4, sizeof(cmd_t));
    if (!s_cmdq) return ESP_ERR_NO_MEM;
    if (xTaskCreate(player_task, "radio_play", PLAYER_STACK, NULL, PLAYER_PRIO, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void send_cmd(cmd_t c) {
    if (xQueueSend(s_cmdq, &c, 0) != pdTRUE) {
        // Full: the newest command matters most, so make room for it.
        cmd_t drop;
        xQueueReceive(s_cmdq, &drop, 0);
        xQueueSend(s_cmdq, &c, 0);
    }
}

void player_play(size_t station, uint32_t session) {
    send_cmd((cmd_t){ .kind = CMD_PLAY, .station = station, .session = session });
}

void player_stop(uint32_t session) {
    send_cmd((cmd_t){ .kind = CMD_STOP, .session = session });
}

void player_set_volume(uint8_t percent) {
    s_volume_pending = percent;
}

void player_get_stats(player_stats_t *out) {
    taskENTER_CRITICAL(&s_stats_lock);
    *out = s_stats;
    taskEXIT_CRITICAL(&s_stats_lock);
}
