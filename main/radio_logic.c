// main/radio_logic.c - see radio_logic.h.
#include "radio_logic.h"

#include <string.h>

static size_t wrap(const rl_t *rl, int index) {
    const int n = (int)rl->station_count;
    int r = index % n;
    if (r < 0) r += n;
    return (size_t)r;
}

static void mark_dirty(rl_t *rl, uint32_t now) {
    rl->dirty = true;
    rl->dirty_at = now;
}

static void start_play(rl_t *rl, rl_out_t *o) {
    if (!rl->net_up) {
        rl->play = RL_PLAY_NO_NET;
        o->stop = true;
        return;
    }
    rl->play = RL_PLAY_BUFFERING;
    o->play = true;
}

static void reset_backoff(rl_t *rl) {
    rl->backoff_ms = RL_RETRY_FIRST_MS;
    rl->fail_streak = 0;
}

static void change_station(rl_t *rl, int delta, uint32_t now, rl_out_t *o) {
    rl->station = wrap(rl, (int)rl->station + delta);
    reset_backoff(rl);
    mark_dirty(rl, now);
    start_play(rl, o);
    o->refresh = true;
}

static void change_volume(rl_t *rl, int delta, uint32_t now, rl_out_t *o) {
    int v = (int)rl->volume + delta;
    if (v < RL_VOLUME_MIN) v = RL_VOLUME_MIN;
    if (v > RL_VOLUME_MAX) v = RL_VOLUME_MAX;
    if (v != rl->volume) {
        rl->volume = (uint8_t)v;
        o->volume = true;
        mark_dirty(rl, now);
    }
    rl->volume_shown = true;
    rl->volume_hide_at = now + RL_VOLUME_SHOW_MS;
    o->refresh = true;
}

static void go_screen(rl_t *rl, rl_screen_t s, rl_out_t *o) {
    rl->screen = s;
    o->redraw = true;
}

static void enter_setup(rl_t *rl, rl_out_t *o) {
    rl->setup = RL_SETUP_WAITING;
    rl->phone_joined = false;
    if (rl->play != RL_PLAY_IDLE) o->stop = true;
    rl->play = RL_PLAY_IDLE;
    o->portal_start = true;
    go_screen(rl, RL_SCREEN_SETUP, o);
}

static void enter_player(rl_t *rl, rl_out_t *o) {
    go_screen(rl, RL_SCREEN_PLAYER, o);
    reset_backoff(rl);
    start_play(rl, o);
}

uint8_t rl_volume_sanitize(uint32_t stored) {
    if (stored > RL_VOLUME_MAX) return RL_VOLUME_DEFAULT;
    return (uint8_t)(stored / RL_VOLUME_STEP * RL_VOLUME_STEP);
}

rl_out_t rl_init(rl_t *rl, size_t station_count, size_t station, uint8_t volume, bool have_creds) {
    rl_out_t o;
    memset(&o, 0, sizeof(o));
    memset(rl, 0, sizeof(*rl));
    rl->station_count = station_count ? station_count : 1;
    rl->station = station < rl->station_count ? station : 0;
    rl->volume = rl_volume_sanitize(volume);
    rl->have_creds = have_creds;
    reset_backoff(rl);
    o.volume = true;
    if (have_creds) {
        go_screen(rl, RL_SCREEN_CONNECTING, &o);
        o.net_connect = true;
    } else {
        enter_setup(rl, &o);
    }
    return o;
}

static void handle_player_keys(rl_t *rl, rl_in_t in, uint32_t now, rl_out_t *o) {
    switch (in) {
    case RL_IN_UP:
        change_station(rl, -1, now, o);
        break;
    case RL_IN_DOWN:
        change_station(rl, +1, now, o);
        break;
    case RL_IN_UP_HOLD:
        change_volume(rl, +RL_VOLUME_STEP, now, o);
        break;
    case RL_IN_DOWN_HOLD:
        change_volume(rl, -RL_VOLUME_STEP, now, o);
        break;
    case RL_IN_OK:
        if (rl->play == RL_PLAY_PAUSED) {
            reset_backoff(rl);
            start_play(rl, o);
        } else {
            rl->play = RL_PLAY_PAUSED;
            o->stop = true;
        }
        o->refresh = true;
        break;
    case RL_IN_OK_LONG:
        rl->menu_sel = 0;
        go_screen(rl, RL_SCREEN_MENU, o);
        break;
    default:
        break;
    }
}

static void handle_menu_keys(rl_t *rl, rl_in_t in, rl_out_t *o) {
    switch (in) {
    case RL_IN_UP:
        rl->menu_sel = (uint8_t)((rl->menu_sel + RL_MENU_COUNT - 1) % RL_MENU_COUNT);
        o->refresh = true;
        break;
    case RL_IN_DOWN:
        rl->menu_sel = (uint8_t)((rl->menu_sel + 1) % RL_MENU_COUNT);
        o->refresh = true;
        break;
    case RL_IN_OK:
        if (rl->menu_sel == RL_MENU_WIFI) enter_setup(rl, o);
        else if (rl->menu_sel == RL_MENU_ABOUT) go_screen(rl, RL_SCREEN_ABOUT, o);
        else go_screen(rl, RL_SCREEN_PLAYER, o);
        break;
    case RL_IN_OK_LONG:
        go_screen(rl, RL_SCREEN_PLAYER, o);
        break;
    default:
        break;
    }
}

// Volume keys keep working on the menu / about screens while audio plays.
static bool is_volume_key(rl_in_t in) {
    return in == RL_IN_UP_HOLD || in == RL_IN_DOWN_HOLD;
}

static void handle_tick(rl_t *rl, uint32_t now, rl_out_t *o) {
    if (rl->volume_shown && (int32_t)(now - rl->volume_hide_at) >= 0) {
        rl->volume_shown = false;
        o->refresh = true;
    }
    if (rl->dirty && now - rl->dirty_at >= RL_SAVE_DELAY_MS) {
        rl->dirty = false;
        o->save = true;
    }
    if (rl->play == RL_PLAY_RETRY_WAIT && (int32_t)(now - rl->retry_at) >= 0) {
        start_play(rl, o);
        o->refresh = true;
    }
}

static void handle_player_event(rl_t *rl, rl_in_t in, uint32_t now, rl_out_t *o) {
    // Events can arrive after the user paused or left for setup; ignore them then.
    if (rl->play == RL_PLAY_PAUSED || rl->play == RL_PLAY_IDLE || rl->play == RL_PLAY_NO_NET) return;
    switch (in) {
    case RL_IN_PLAYER_BUFFERING:
        if (rl->play != RL_PLAY_BUFFERING) {
            rl->play = RL_PLAY_BUFFERING;
            o->refresh = true;
        }
        break;
    case RL_IN_PLAYER_PLAYING:
        rl->play = RL_PLAY_PLAYING;
        reset_backoff(rl);
        o->refresh = true;
        break;
    case RL_IN_PLAYER_ERROR:
        if (rl->fail_streak < 255) rl->fail_streak++;
        rl->play = RL_PLAY_RETRY_WAIT;
        rl->retry_at = now + rl->backoff_ms;
        rl->backoff_ms = rl->backoff_ms * 2 > RL_RETRY_MAX_MS ? RL_RETRY_MAX_MS : rl->backoff_ms * 2;
        o->stop = true;
        o->refresh = true;
        break;
    default:
        break;
    }
}

rl_out_t rl_handle(rl_t *rl, rl_in_t in, uint32_t now) {
    rl_out_t o;
    memset(&o, 0, sizeof(o));

    switch (in) {
    case RL_IN_TICK:
        handle_tick(rl, now, &o);
        return o;
    case RL_IN_PLAYER_BUFFERING:
    case RL_IN_PLAYER_PLAYING:
    case RL_IN_PLAYER_ERROR:
        handle_player_event(rl, in, now, &o);
        return o;
    case RL_IN_NET_UP:
        rl->net_up = true;
        if (rl->screen == RL_SCREEN_SETUP) {
            // The submitted credentials worked (the network layer saved them).
            rl->have_creds = true;
            o.portal_stop = true;
            enter_player(rl, &o);
        } else if (rl->screen == RL_SCREEN_CONNECTING || rl->screen == RL_SCREEN_BOOT) {
            enter_player(rl, &o);
        } else if (rl->play == RL_PLAY_NO_NET) {
            reset_backoff(rl);
            start_play(rl, &o);
            o.refresh = true;
        } else {
            o.refresh = true;
        }
        return o;
    case RL_IN_NET_LOST:
        rl->net_up = false;
        if (rl->play != RL_PLAY_IDLE && rl->play != RL_PLAY_PAUSED) {
            rl->play = RL_PLAY_NO_NET;
            o.stop = true;
        }
        o.refresh = true;
        return o;
    case RL_IN_NET_FAILED:
        rl->net_up = false;
        if (rl->screen == RL_SCREEN_SETUP) {
            rl->setup = RL_SETUP_FAILED;
            o.refresh = true;
        } else if (rl->screen == RL_SCREEN_CONNECTING) {
            enter_setup(rl, &o);
        }
        return o;
    case RL_IN_PHONE_JOINED:
        if (rl->screen == RL_SCREEN_SETUP && !rl->phone_joined) {
            rl->phone_joined = true;
            o.refresh = true;
        }
        return o;
    case RL_IN_SETUP_SUBMIT:
        if (rl->screen == RL_SCREEN_SETUP) {
            rl->setup = RL_SETUP_TRYING;
            o.refresh = true;
        }
        return o;
    default:
        break;
    }

    switch (rl->screen) {
    case RL_SCREEN_PLAYER:
        handle_player_keys(rl, in, now, &o);
        break;
    case RL_SCREEN_MENU:
        if (is_volume_key(in)) change_volume(rl, in == RL_IN_UP_HOLD ? RL_VOLUME_STEP : -RL_VOLUME_STEP, now, &o);
        else handle_menu_keys(rl, in, &o);
        break;
    case RL_SCREEN_ABOUT:
        if (is_volume_key(in)) change_volume(rl, in == RL_IN_UP_HOLD ? RL_VOLUME_STEP : -RL_VOLUME_STEP, now, &o);
        else if (in == RL_IN_OK || in == RL_IN_OK_LONG) go_screen(rl, RL_SCREEN_MENU, &o);
        break;
    case RL_SCREEN_SETUP:
        if (in == RL_IN_OK_LONG && rl->have_creds && rl->setup != RL_SETUP_TRYING) {
            o.portal_stop = true;
            o.net_connect = true;
            go_screen(rl, RL_SCREEN_CONNECTING, &o);
        }
        break;
    case RL_SCREEN_CONNECTING:
        if (in == RL_IN_OK_LONG) enter_setup(rl, &o);
        break;
    default:
        break;
    }
    return o;
}
