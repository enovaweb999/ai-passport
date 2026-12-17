// main/main.c - 台灣電台: Taiwan internet radio for the FoloToy AI Passport.
//
// Keys (player): UP / DOWN = previous / next station, hold UP / DOWN = volume,
// OK = pause / resume, long OK = menu (Wi-Fi setup, about).
// First boot (no saved Wi-Fi): the badge opens the open hotspot 台灣電台-XXXX
// with a web form for the home Wi-Fi; nothing else leaves the badge.
//
// Threads: button callbacks, timers, Wi-Fi / web form / player events only
// enqueue; one input task runs rl_handle(), redraws under bsp_lvgl_lock() and
// then starts the slow work (network, player, NVS) without holding the lock.
//
// Build variants (CMake -D): TW_RADIO_PREVIEW=1 cycles fake screens on any key
// for simulator screenshots (no network, no audio); TW_RADIO_SIM=1 joins the
// simulator's virtual Wi-Fi when nothing is saved (see settings.c).
#include <string.h>

#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "key_guard.h"
#include "net.h"
#include "player.h"
#include "radio_logic.h"
#include "settings.h"
#include "stations.h"
#include "ui.h"

static const char *TAG = "twradio";

#define QUEUE_DEPTH 16
#define TICK_MS 500
#define REPEAT_MS 220
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)

typedef struct {
    uint8_t in;        // rl_in_t
    uint32_t session;  // player events only
} msg_t;

static QueueHandle_t s_queue;
static volatile bool s_input_ready;
static key_guard_t s_key_guard;
static rl_t s_rl;
static esp_timer_handle_t s_tick;
static esp_timer_handle_t s_repeat;
static volatile int s_repeat_btn = -1;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void enqueue(rl_in_t in, uint32_t session) {
    if (!s_queue) return;
    const msg_t m = { .in = (uint8_t)in, .session = session };
    (void)xQueueSend(s_queue, &m, 0);
}

// ------------------------------------------------------------------ inputs

static void on_repeat(void *arg) {
    (void)arg;
    const int b = s_repeat_btn;
    if (b == BSP_BTN_UP) enqueue(RL_IN_UP_HOLD, 0);
    else if (b == BSP_BTN_DOWN) enqueue(RL_IN_DOWN_HOLD, 0);
}

// Runs on the shared esp_timer task: map and enqueue only.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    const bool was_armed = s_key_guard.armed;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) {
        if (was_armed && !s_key_guard.armed) ESP_LOGI(TAG, "wake key released");
        return;
    }
    if (!s_input_ready) return;
    const rl_in_t click = btn == BSP_BTN_UP ? RL_IN_UP : (btn == BSP_BTN_DOWN ? RL_IN_DOWN : RL_IN_OK);
    switch (ev) {
    case BSP_BTN_CLICK:
        enqueue(click, 0);
        break;
    case BSP_BTN_DOUBLE:
        // Two quick presses on UP / DOWN move two stations; a double OK is one OK.
        enqueue(click, 0);
        if (btn != BSP_BTN_OK) enqueue(click, 0);
        break;
    case BSP_BTN_LONG:
        if (btn == BSP_BTN_OK) {
            enqueue(RL_IN_OK_LONG, 0);
        } else {
            // Volume: one step now, then repeat until the key is released.
            enqueue(btn == BSP_BTN_UP ? RL_IN_UP_HOLD : RL_IN_DOWN_HOLD, 0);
            s_repeat_btn = btn;
            esp_timer_stop(s_repeat);
            esp_timer_start_periodic(s_repeat, REPEAT_MS * 1000);
        }
        break;
    case BSP_BTN_RELEASE:
        if ((int)btn == s_repeat_btn) {
            esp_timer_stop(s_repeat);
            s_repeat_btn = -1;
        }
        break;
    default:
        break;
    }
}

static void on_tick(void *arg) {
    (void)arg;
    enqueue(RL_IN_TICK, 0);
}

// ------------------------------------------------------------- the radio

#ifndef TW_RADIO_PREVIEW

static rl_out_t s_boot_out;
static volatile uint32_t s_session;

static void on_net(net_event_t ev) {
    static const rl_in_t MAP[] = {
        [NET_EV_UP] = RL_IN_NET_UP,
        [NET_EV_LOST] = RL_IN_NET_LOST,
        [NET_EV_FAILED] = RL_IN_NET_FAILED,
        [NET_EV_PHONE_JOINED] = RL_IN_PHONE_JOINED,
        [NET_EV_SUBMIT] = RL_IN_SETUP_SUBMIT,
    };
    if ((size_t)ev < sizeof(MAP) / sizeof(MAP[0])) enqueue(MAP[ev], 0);
}

static void on_player(player_event_t ev, uint32_t session) {
    if (session != s_session) return;  // from a stream that was already replaced
    const rl_in_t in = ev == PLAYER_EV_PLAYING ? RL_IN_PLAYER_PLAYING
                       : ev == PLAYER_EV_BUFFERING ? RL_IN_PLAYER_BUFFERING
                                                   : RL_IN_PLAYER_ERROR;
    enqueue(in, session);
}

static bool is_player_event(rl_in_t in) {
    return in == RL_IN_PLAYER_BUFFERING || in == RL_IN_PLAYER_PLAYING || in == RL_IN_PLAYER_ERROR;
}

static void gather(ui_info_t *ui) {
    memset(ui, 0, sizeof(*ui));
    ui->ap_ssid = net_ap_ssid();
    ui->trying_ssid = net_trying_ssid();
    ui->sta_ok = net_sta_info(ui->sta_ssid, sizeof(ui->sta_ssid), ui->sta_ip, sizeof(ui->sta_ip), &ui->rssi);
    player_stats_t st;
    player_get_stats(&st);
    memcpy(ui->codec, st.codec, sizeof(ui->codec));
    ui->kbps = st.kbps;
    ui->sample_rate = st.sample_rate;
}

// Carry out what rl_handle() asked for. Called without the LVGL lock.
static void apply(const rl_out_t *o) {
    if (o->volume) player_set_volume(s_rl.volume);
    if (o->play) {
        player_play(s_rl.station, ++s_session);
    } else if (o->stop) {
        player_stop(++s_session);
    }
    if (o->save && settings_save_player(s_rl.station, s_rl.volume) != ESP_OK) ESP_LOGW(TAG, "settings not saved");
    if (o->portal_stop) net_portal_stop();
    if (o->net_connect && net_connect_saved() != ESP_OK) enqueue(RL_IN_NET_FAILED, 0);
    if (o->portal_start && net_portal_start() != ESP_OK) ESP_LOGE(TAG, "setup hotspot failed to start");
}

static void draw(const rl_out_t *o, bool periodic) {
    if (!(o->redraw || o->refresh || periodic)) return;
    ui_info_t info;
    gather(&info);
    if (!bsp_lvgl_lock(500)) return;
    if (o->redraw) ui_render(&s_rl, &info);
    else ui_refresh(&s_rl, &info);
    bsp_lvgl_unlock();
}

static void input_task(void *arg) {
    (void)arg;
    draw(&s_boot_out, true);
    apply(&s_boot_out);
    uint32_t ticks = 0;
    msg_t m;
    for (;;) {
        if (xQueueReceive(s_queue, &m, portMAX_DELAY) != pdTRUE) continue;
        const rl_in_t in = (rl_in_t)m.in;
        if (is_player_event(in) && m.session != s_session) continue;
        const rl_out_t o = rl_handle(&s_rl, in, now_ms());
        // Battery, Wi-Fi bars and the hint line refresh every two seconds.
        const bool periodic = in == RL_IN_TICK && (++ticks % 4) == 0;
        draw(&o, periodic);
        apply(&o);
        if (periodic && ticks % 40 == 0) {  // every 20 s
            ESP_LOGI(TAG, "heap free %u, largest block %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        }
    }
}

static void radio_start(void) {
    char ssid[33], pass[65];
    const bool have_creds = settings_load_wifi(ssid, pass);
    memset(pass, 0, sizeof(pass));
    uint32_t station, volume;
    settings_load_player(&station, &volume);
    ESP_LOGI(TAG, "saved Wi-Fi: %s, station %lu, volume %lu", have_creds ? "yes" : "no", (unsigned long)station,
             (unsigned long)volume);

    if (bsp_audio_init() != ESP_OK) ESP_LOGE(TAG, "audio init failed; the radio will be silent");
    if (player_init(on_player) != ESP_OK) ESP_LOGE(TAG, "player init failed");
    if (net_init(on_net) != ESP_OK) ESP_LOGE(TAG, "Wi-Fi init failed");

    s_boot_out = rl_init(&s_rl, STATION_COUNT, station_sanitize(station), rl_volume_sanitize(volume), have_creds);
    s_boot_out.redraw = true;
}

#else  // TW_RADIO_PREVIEW ------------------------------------------------

typedef struct {
    rl_screen_t screen;
    rl_play_t play;
    rl_setup_t setup;
    bool joined;
    uint8_t station;
    bool volume;
    uint8_t menu;
    uint8_t fails;
} preview_t;

static const preview_t PREVIEW[] = {
    { .screen = RL_SCREEN_BOOT },
    { .screen = RL_SCREEN_SETUP, .setup = RL_SETUP_WAITING },
    { .screen = RL_SCREEN_SETUP, .setup = RL_SETUP_WAITING, .joined = true },
    { .screen = RL_SCREEN_SETUP, .setup = RL_SETUP_TRYING, .joined = true },
    { .screen = RL_SCREEN_SETUP, .setup = RL_SETUP_FAILED, .joined = true },
    { .screen = RL_SCREEN_CONNECTING },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_BUFFERING, .station = 0 },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_PLAYING, .station = 0 },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_PLAYING, .station = 3, .volume = true },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_PAUSED, .station = 8 },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_RETRY_WAIT, .station = 6, .fails = 3 },
    { .screen = RL_SCREEN_PLAYER, .play = RL_PLAY_NO_NET, .station = 11 },
    { .screen = RL_SCREEN_MENU, .menu = 0 },
    { .screen = RL_SCREEN_MENU, .menu = 1 },
    { .screen = RL_SCREEN_ABOUT, .play = RL_PLAY_PLAYING, .station = 3 },
};

static void preview_fill(size_t step, ui_info_t *ui) {
    const preview_t *p = &PREVIEW[step % (sizeof(PREVIEW) / sizeof(PREVIEW[0]))];
    memset(&s_rl, 0, sizeof(s_rl));
    s_rl.station_count = STATION_COUNT;
    s_rl.screen = p->screen;
    s_rl.play = p->play;
    s_rl.setup = p->setup;
    s_rl.phone_joined = p->joined;
    s_rl.station = p->station;
    s_rl.volume = 65;
    s_rl.volume_shown = p->volume;
    s_rl.menu_sel = p->menu;
    s_rl.fail_streak = p->fails;
    s_rl.have_creds = p->setup == RL_SETUP_FAILED;

    memset(ui, 0, sizeof(*ui));
    ui->ap_ssid = "台灣電台-6724";
    // A Wi-Fi name with a character outside the font shows the "?" policy.
    ui->trying_ssid = p->screen == RL_SCREEN_CONNECTING ? "Home-WiFi-2G" : "我家的Wi-Fi\xF0\x9F\x93\xB6";
    ui->sta_ok = p->play != RL_PLAY_NO_NET && p->screen != RL_SCREEN_SETUP;
    strcpy(ui->sta_ssid, "Home-WiFi-2G");
    strcpy(ui->sta_ip, "192.168.1.23");
    ui->rssi = -58;
    strcpy(ui->codec, "AAC");
    ui->kbps = 48;
    ui->sample_rate = 44100;
}

static void input_task(void *arg) {
    (void)arg;
    size_t step = 0;
    ui_info_t info;
    uint32_t ticks = 0;
    preview_fill(step, &info);
    if (bsp_lvgl_lock(1000)) {
        ui_render(&s_rl, &info);
        bsp_lvgl_unlock();
    }
    msg_t m;
    for (;;) {
        if (xQueueReceive(s_queue, &m, portMAX_DELAY) != pdTRUE) continue;
        const rl_in_t in = (rl_in_t)m.in;
        const bool key = in == RL_IN_UP || in == RL_IN_DOWN || in == RL_IN_OK || in == RL_IN_OK_LONG;
        if (key) {
            step++;
            preview_fill(step, &info);
            ESP_LOGI(TAG, "preview step %u", (unsigned)(step % (sizeof(PREVIEW) / sizeof(PREVIEW[0]))));
        } else if (in != RL_IN_TICK || (++ticks % 4) != 0) {
            continue;
        }
        if (!bsp_lvgl_lock(500)) continue;
        if (key) ui_render(&s_rl, &info);
        else ui_refresh(&s_rl, &info);
        bsp_lvgl_unlock();
    }
}

static void radio_start(void) {
    ESP_LOGW(TAG, "PREVIEW build: fake screens, no network, no audio");
}

#endif  // TW_RADIO_PREVIEW

void app_main(void) {
    ESP_LOGI(TAG, "Taiwan radio %s start", TW_RADIO_VERSION);
    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
    }

    ESP_ERROR_CHECK(settings_init());
    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display init failed (MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)", BSP_LCD_MOSI, BSP_LCD_SCLK,
                 BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    if (bsp_lvgl_lock(1000)) {
        ui_init();
        bsp_lvgl_unlock();
    }
    bsp_display_backlight(100);
    if (bsp_battery_init() != ESP_OK) ESP_LOGW(TAG, "fuel gauge unavailable; battery hidden");

    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(msg_t));
    if (!s_queue) {
        ESP_LOGE(TAG, "input queue allocation failed");
        return;
    }
    radio_start();

    const esp_timer_create_args_t rargs = { .callback = on_repeat, .name = "vol_repeat" };
    if (esp_timer_create(&rargs, &s_repeat) != ESP_OK) ESP_LOGE(TAG, "volume repeat timer failed");
    if (bsp_button_init(on_key, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "button init failed");
    } else if (s_key_guard.armed) {
        key_guard_sync_released(&s_key_guard, bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
    }

    if (xTaskCreate(input_task, "radio_input", 6144, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "input task creation failed");
        return;
    }
    s_input_ready = true;

    const esp_timer_create_args_t targs = { .callback = on_tick, .name = "radio_tick" };
    if (esp_timer_create(&targs, &s_tick) == ESP_OK) esp_timer_start_periodic(s_tick, TICK_MS * 1000);
}
