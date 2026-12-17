// main/radio_logic.h - screen / playback state machine (pure C, host-tested).
//
// Keys (player screen): UP = previous station, DOWN = next station,
// hold UP / DOWN = volume up / down (repeats while held), OK = pause / resume,
// long OK = menu. Menu: UP / DOWN move, OK choose, long OK = back.
// Setup screen: long OK = cancel and retry the saved Wi-Fi (only if one exists).
//
// The caller feeds inputs with a monotonic millisecond clock and carries out the
// returned actions (network, player, NVS, LVGL). Nothing here blocks or allocates.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    RL_SCREEN_BOOT = 0,
    RL_SCREEN_SETUP,       // SoftAP + web form are up
    RL_SCREEN_CONNECTING,  // joining the saved Wi-Fi
    RL_SCREEN_PLAYER,
    RL_SCREEN_MENU,
    RL_SCREEN_ABOUT,
} rl_screen_t;

typedef enum {
    RL_PLAY_IDLE = 0,    // nothing requested (no network yet, or in setup)
    RL_PLAY_BUFFERING,
    RL_PLAY_PLAYING,
    RL_PLAY_PAUSED,
    RL_PLAY_RETRY_WAIT,  // the stream failed; a retry is scheduled
    RL_PLAY_NO_NET,      // Wi-Fi dropped; the network layer is reconnecting
} rl_play_t;

typedef enum {
    RL_SETUP_WAITING = 0,  // waiting for a phone to join / submit
    RL_SETUP_TRYING,       // the phone sent credentials; joining that network
    RL_SETUP_FAILED,       // the last attempt failed; the form is still up
} rl_setup_t;

typedef enum {
    RL_IN_UP = 0,
    RL_IN_DOWN,
    RL_IN_OK,
    RL_IN_UP_HOLD,    // one volume step; repeated by the caller while UP is held
    RL_IN_DOWN_HOLD,
    RL_IN_OK_LONG,
    RL_IN_TICK,
    RL_IN_NET_UP,        // got an IP address
    RL_IN_NET_LOST,      // was up, dropped; the network layer keeps reconnecting
    RL_IN_NET_FAILED,    // could not join with the current credentials
    RL_IN_PHONE_JOINED,  // a client joined the setup hotspot
    RL_IN_SETUP_SUBMIT,  // the web form delivered new credentials
    RL_IN_PLAYER_BUFFERING,
    RL_IN_PLAYER_PLAYING,
    RL_IN_PLAYER_ERROR,
} rl_in_t;

typedef struct {
    bool redraw;        // rebuild the current screen
    bool refresh;       // update dynamic text / indicators only
    bool play;          // (re)start STATIONS[station]
    bool stop;          // stop the stream
    bool volume;        // apply rl_t.volume to the codec
    bool portal_start;  // start hotspot + web form
    bool portal_stop;   // stop hotspot + web form
    bool net_connect;   // join the saved Wi-Fi
    bool save;          // persist station + volume
} rl_out_t;

#define RL_MENU_WIFI 0
#define RL_MENU_ABOUT 1
#define RL_MENU_BACK 2
#define RL_MENU_COUNT 3

#define RL_VOLUME_STEP 5
#define RL_VOLUME_DEFAULT 60
#define RL_VOLUME_MIN 0
#define RL_VOLUME_MAX 100
#define RL_VOLUME_SHOW_MS 2000
#define RL_SAVE_DELAY_MS 4000
#define RL_RETRY_FIRST_MS 2000
#define RL_RETRY_MAX_MS 30000

typedef struct {
    rl_screen_t screen;
    rl_play_t play;
    rl_setup_t setup;
    size_t station_count;
    size_t station;
    uint8_t volume;
    uint8_t menu_sel;
    bool have_creds;      // a saved Wi-Fi exists, so setup can be cancelled
    bool net_up;
    bool phone_joined;
    bool volume_shown;
    uint32_t volume_hide_at;
    bool dirty;
    uint32_t dirty_at;
    uint32_t retry_at;
    uint32_t backoff_ms;
    uint8_t fail_streak;  // consecutive stream failures on the current station
} rl_t;

// Decide the first screen: saved Wi-Fi -> connecting, otherwise setup.
rl_out_t rl_init(rl_t *rl, size_t station_count, size_t station, uint8_t volume, bool have_creds);

rl_out_t rl_handle(rl_t *rl, rl_in_t in, uint32_t now_ms);

// Clamp a stored volume to a valid step.
uint8_t rl_volume_sanitize(uint32_t stored);
