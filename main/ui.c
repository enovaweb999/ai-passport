// main/ui.c - Taiwan radio screens: a night-blue "tuner" look with an amber
// needle. Designed for this app (no baseline demo shell). Every screen is rebuilt
// from rl_t; ui_refresh() only touches the parts that change.
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp_battery.h"
#include "lvgl.h"
#include "stations.h"

LV_FONT_DECLARE(tw_font_16);
LV_FONT_DECLARE(tw_font_20);
LV_FONT_DECLARE(tw_font_28);
#define F16 (&tw_font_16)
#define F20 (&tw_font_20)
#define F28 (&tw_font_28)

#define W 240
#define H 320
#define M 24        // side margin (the panel has 30 px rounded corners)
#define FOOT_Y 284
#define NONE 0xFFFFFFFFu

#define C_BG_TOP 0x0B1426
#define C_BG_BOT 0x18305A
#define C_CARD 0x1C2F52
#define C_LINE 0x324A73
#define C_INK 0xF4EAD8
#define C_MUTED 0x93A7C4
#define C_FAINT 0x3A4F75
#define C_AMBER 0xFFB547
#define C_RED 0xFF8070
#define C_GREEN 0x7BE0A4
#define C_DARK 0x2A1A00
#define C_WHITE 0xFFFFFF

#define EQ_BARS 11
#define EQ_W 8
#define EQ_GAP 6
#define EQ_H 48
#define EQ_Y 166
#define DIAL_X0 32
#define DIAL_X1 208
#define DIAL_Y 240
#define VOL_TRACK 144

static lv_obj_t *s_scr;
static rl_screen_t s_shown = RL_SCREEN_BOOT;
// status bar (every screen)
static lv_obj_t *s_bat_shell, *s_bat_nub, *s_bat_fill, *s_bat_lbl;
static lv_obj_t *s_wifi[4];
// player
static lv_obj_t *s_group, *s_name, *s_status, *s_eq[EQ_BARS], *s_needle, *s_index, *s_hint;
static lv_obj_t *s_vol, *s_vol_fill, *s_vol_lbl;
static bool s_eq_running;
static int32_t s_needle_x;
// other screens
static lv_obj_t *s_line1, *s_line2;
static lv_obj_t *s_menu_row[RL_MENU_COUNT], *s_menu_lbl[RL_MENU_COUNT];
static char s_buf[320];
static char s_ssid[33 * 3];

// ------------------------------------------------------------------ helpers

static lv_obj_t *box(lv_obj_t *p, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t bg, int32_t r) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    if (bg != NONE) {
        lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    }
    lv_obj_set_style_radius(o, r, 0);
    return o;
}

static lv_obj_t *text(lv_obj_t *p, const char *s, const lv_font_t *f, uint32_t color, int32_t x, int32_t y,
                      int32_t w, lv_text_align_t align) {
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_pos(l, x, y);
    if (w > 0) {
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    }
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *center_text(const char *s, const lv_font_t *f, uint32_t color, int32_t y) {
    return text(s_scr, s, f, color, M, y, W - 2 * M, LV_TEXT_ALIGN_CENTER);
}

static void set_color(lv_obj_t *l, uint32_t color) {
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
}

// Avoid restarting a scrolling label when its text did not change.
static void set_text(lv_obj_t *l, const char *s) {
    if (strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

void ui_sanitize(const char *in, char *out, size_t cap) {
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)(in ? in : "");
    if (cap == 0) return;
    while (*p && n + 1 < cap) {
        uint32_t cp = 0;
        size_t len = 1;
        if (p[0] < 0x80) {
            cp = p[0];
        } else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            len = 2;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            len = 3;
        } else if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
                   (p[3] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            len = 4;
        }
        bool ok = cp >= 0x20 && cp != 0x7F;
        if (ok && cp >= 0x80) {
            lv_font_glyph_dsc_t d;
            ok = lv_font_get_glyph_dsc(F16, &d, cp, 0) && !d.is_placeholder;
        }
        if (ok && n + len < cap) {
            memcpy(out + n, p, len);
            n += len;
        } else {
            out[n++] = '?';
        }
        p += len;
    }
    out[n] = '\0';
}

// ------------------------------------------------------------- status bar

static void status_bar(bool wifi) {
    s_bat_lbl = text(s_scr, "", F16, C_MUTED, 120, 11, 60, LV_TEXT_ALIGN_RIGHT);
    s_bat_shell = box(s_scr, 184, 15, 22, 12, NONE, 3);
    lv_obj_set_style_border_color(s_bat_shell, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_border_width(s_bat_shell, 1, 0);
    s_bat_nub = box(s_scr, 206, 18, 2, 6, C_MUTED, 1);
    s_bat_fill = box(s_scr, 186, 17, 18, 8, C_INK, 1);
    for (int i = 0; i < 4; i++) {
        const int32_t h = 4 + i * 3;
        s_wifi[i] = wifi ? box(s_scr, 32 + i * 6, 27 - h, 4, h, C_FAINT, 1) : NULL;
    }
}

static void status_bar_update(const ui_info_t *info) {
    if (s_bat_shell) {
        const int soc = bsp_battery_soc();
        const bool ok = soc >= 0 && soc <= 100;
        lv_obj_t *parts[] = { s_bat_shell, s_bat_nub, s_bat_fill, s_bat_lbl };
        for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
            lv_obj_set_hidden(parts[i], !ok);
        }
        if (ok) {
            lv_obj_set_width(s_bat_fill, LV_MAX(1, soc * 18 / 100));
            lv_obj_set_style_bg_color(s_bat_fill, lv_color_hex(soc <= 15 ? C_RED : C_INK), 0);
            lv_label_set_text_fmt(s_bat_lbl, "%d%%", soc);
        }
    }
    if (s_wifi[0]) {
        int bars = 0;
        if (info->sta_ok) bars = info->rssi >= -55 ? 4 : (info->rssi >= -65 ? 3 : (info->rssi >= -75 ? 2 : 1));
        for (int i = 0; i < 4; i++) lv_obj_set_style_bg_color(s_wifi[i], lv_color_hex(i < bars ? C_INK : C_FAINT), 0);
    }
}

// ------------------------------------------------------------------ player

static void eq_exec(void *var, int32_t v) {
    lv_obj_t *bar = var;
    lv_obj_set_height(bar, v);
    lv_obj_set_y(bar, EQ_H - v);
}

static void eq_run(bool on) {
    if (on == s_eq_running) return;
    s_eq_running = on;
    static const uint16_t DUR[EQ_BARS] = { 420, 310, 530, 260, 470, 350, 610, 290, 440, 380, 500 };
    static const uint8_t TOP[EQ_BARS] = { 22, 34, 28, 46, 32, 42, 26, 44, 30, 36, 20 };
    for (int i = 0; i < EQ_BARS; i++) {
        lv_anim_delete(s_eq[i], eq_exec);
        lv_obj_set_style_bg_color(s_eq[i], lv_color_hex(on ? C_AMBER : C_FAINT), 0);
        if (!on) {
            eq_exec(s_eq[i], 4);
            continue;
        }
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_eq[i]);
        lv_anim_set_exec_cb(&a, eq_exec);
        lv_anim_set_values(&a, 6, TOP[i]);
        lv_anim_set_duration(&a, DUR[i]);
        lv_anim_set_reverse_duration(&a, DUR[i] + 70);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_set_delay(&a, (uint32_t)i * 37);
        lv_anim_start(&a);
    }
}

static int32_t dial_x(size_t station) {
    const size_t n = STATION_COUNT > 1 ? STATION_COUNT - 1 : 1;
    return DIAL_X0 + (int32_t)((DIAL_X1 - DIAL_X0) * station / n);
}

static void needle_exec(void *var, int32_t v) {
    lv_obj_set_x(var, v);
}

static void needle_to(size_t station) {
    const int32_t x = dial_x(station) - 2;
    if (x == s_needle_x) return;
    lv_anim_delete(s_needle, needle_exec);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_needle);
    lv_anim_set_exec_cb(&a, needle_exec);
    lv_anim_set_values(&a, s_needle_x, x);
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    s_needle_x = x;
}

static void render_player(const rl_t *rl) {
    status_bar(true);

    s_group = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_group, F16, 0);
    lv_obj_set_style_text_color(s_group, lv_color_hex(C_AMBER), 0);
    lv_obj_set_style_border_color(s_group, lv_color_hex(C_AMBER), 0);
    lv_obj_set_style_border_width(s_group, 1, 0);
    lv_obj_set_style_radius(s_group, 12, 0);
    lv_obj_set_style_pad_hor(s_group, 12, 0);
    lv_obj_set_style_pad_ver(s_group, 2, 0);
    lv_label_set_text(s_group, "");
    lv_obj_align(s_group, LV_ALIGN_TOP_MID, 0, 48);

    s_name = text(s_scr, "", F28, C_INK, 16, 84, W - 32, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    s_status = center_text("", F16, C_MUTED, 132);

    lv_obj_t *eq = box(s_scr, (W - (EQ_BARS * EQ_W + (EQ_BARS - 1) * EQ_GAP)) / 2, EQ_Y,
                       EQ_BARS * EQ_W + (EQ_BARS - 1) * EQ_GAP, EQ_H, NONE, 0);
    for (int i = 0; i < EQ_BARS; i++) s_eq[i] = box(eq, i * (EQ_W + EQ_GAP), EQ_H - 4, EQ_W, 4, C_FAINT, 2);
    s_eq_running = false;

    // Tuning dial: one tick per station, the needle marks the current one.
    box(s_scr, DIAL_X0, DIAL_Y, DIAL_X1 - DIAL_X0, 2, C_LINE, 1);
    for (size_t i = 0; i < STATION_COUNT; i++) {
        const bool major = i == 0 || i + 1 == STATION_COUNT;
        box(s_scr, dial_x(i) - 1, DIAL_Y - (major ? 10 : 6), 2, major ? 12 : 8, C_FAINT, 1);
    }
    s_needle_x = dial_x(rl->station) - 2;
    s_needle = box(s_scr, s_needle_x, DIAL_Y - 16, 4, 26, C_AMBER, 2);
    s_index = center_text("", F16, C_MUTED, DIAL_Y + 14);
    s_hint = center_text("", F16, C_MUTED, FOOT_Y);

    s_vol = box(s_scr, 32, 112, 176, 82, C_CARD, 16);
    lv_obj_set_style_border_color(s_vol, lv_color_hex(C_AMBER), 0);
    lv_obj_set_style_border_width(s_vol, 1, 0);
    text(s_vol, "音量", F16, C_MUTED, 16, 12, 0, LV_TEXT_ALIGN_LEFT);
    s_vol_lbl = text(s_vol, "", F20, C_INK, 94, 9, 64, LV_TEXT_ALIGN_RIGHT);
    box(s_vol, 15, 50, VOL_TRACK, 10, C_FAINT, 5);
    s_vol_fill = box(s_vol, 15, 50, VOL_TRACK, 10, C_AMBER, 5);
    lv_obj_set_hidden(s_vol, true);
}

static void player_update(const rl_t *rl) {
    const station_t *st = &STATIONS[rl->station < STATION_COUNT ? rl->station : 0];
    set_text(s_group, st->group);
    set_text(s_name, st->name);
    lv_label_set_text_fmt(s_index, "%u / %u", (unsigned)rl->station + 1, (unsigned)STATION_COUNT);
    needle_to(rl->station);

    const char *status = "";
    uint32_t color = C_MUTED;
    switch (rl->play) {
    case RL_PLAY_PLAYING:
        status = "播放中";
        color = C_GREEN;
        break;
    case RL_PLAY_BUFFERING:
        status = "連線電台中…";
        color = C_AMBER;
        break;
    case RL_PLAY_PAUSED:
        status = "已暫停";
        break;
    case RL_PLAY_RETRY_WAIT:
        status = rl->fail_streak >= 3 ? "這台暫時收不到，稍後再試" : "訊號中斷，馬上重試";
        color = C_RED;
        break;
    case RL_PLAY_NO_NET:
        status = "Wi-Fi 斷線，重新連線中…";
        color = C_RED;
        break;
    default:
        status = "等待 Wi-Fi";
        break;
    }
    set_text(s_status, status);
    set_color(s_status, color);
    eq_run(rl->play == RL_PLAY_PLAYING);

    if (rl->play == RL_PLAY_PAUSED) {
        set_text(s_hint, "按中鍵繼續播放");
    } else {
        // Two hints take turns every four seconds.
        set_text(s_hint, (lv_tick_get() / 4000) % 2 ? "中鍵暫停・長按開選單" : "上下換台・按住調音量");
    }

    if (rl->volume_shown) {
        lv_label_set_text_fmt(s_vol_lbl, "%u", rl->volume);
        lv_obj_set_width(s_vol_fill, LV_MAX(10, VOL_TRACK * rl->volume / 100));
        lv_obj_set_style_bg_opa(s_vol_fill, rl->volume ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    lv_obj_set_hidden(s_vol, !rl->volume_shown);
}

// ------------------------------------------------------------------- setup

static void render_setup(const ui_info_t *info) {
    status_bar(false);
    center_text("設定 Wi-Fi", F20, C_AMBER, 38);

    // Scanning this joins the open hotspot (Android camera / iOS camera).
    lv_obj_t *card = box(s_scr, 62, 70, 116, 116, C_WHITE, 10);
    lv_obj_t *qr = lv_qrcode_create(card);
    lv_qrcode_set_size(qr, 100);
    lv_qrcode_set_dark_color(qr, lv_color_hex(C_BG_TOP));
    lv_qrcode_set_light_color(qr, lv_color_hex(C_WHITE));
    lv_obj_center(qr);
    snprintf(s_buf, sizeof(s_buf), "WIFI:T:nopass;S:%s;;", info->ap_ssid);
    lv_qrcode_update(qr, s_buf, (uint32_t)strlen(s_buf));

    center_text("掃描 QR 或連 Wi-Fi：", F16, C_MUTED, 192);
    center_text(info->ap_ssid, F20, C_INK, 213);
    s_line1 = text(s_scr, "", F16, C_MUTED, 16, 246, W - 32, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(s_line1, 42);
    lv_label_set_long_mode(s_line1, LV_LABEL_LONG_MODE_DOTS);
    s_line2 = center_text("", F16, C_MUTED, 292);
}

static void setup_update(const rl_t *rl, const ui_info_t *info) {
    ui_sanitize(info->trying_ssid, s_ssid, sizeof(s_ssid));
    uint32_t color = C_MUTED;
    switch (rl->setup) {
    case RL_SETUP_TRYING:
        snprintf(s_buf, sizeof(s_buf), "正在連線到「%s」…", s_ssid);
        color = C_AMBER;
        break;
    case RL_SETUP_FAILED:
        snprintf(s_buf, sizeof(s_buf), "連不上「%s」，請在手機上再試一次", s_ssid);
        color = C_RED;
        break;
    default:
        snprintf(s_buf, sizeof(s_buf), "%s",
                 rl->phone_joined ? "手機已連上。沒跳出設定頁，就用瀏覽器開 192.168.4.1"
                                  : "連上後手機會跳出設定頁");
        color = rl->phone_joined ? C_INK : C_MUTED;
        break;
    }
    set_text(s_line1, s_buf);
    set_color(s_line1, color);
    set_text(s_line2, rl->have_creds ? "長按中鍵：取消設定" : "只支援 2.4 GHz 的 Wi-Fi");
}

// ------------------------------------------------------------- connecting

static void render_connecting(void) {
    status_bar(false);
    center_text("台灣電台", F28, C_AMBER, 52);
    lv_obj_t *sp = lv_spinner_create(s_scr);
    lv_obj_set_size(sp, 60, 60);
    lv_obj_set_pos(sp, (W - 60) / 2, 112);
    lv_spinner_set_anim_params(sp, 1000, 240);
    lv_obj_set_style_arc_width(sp, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, lv_color_hex(C_FAINT), LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, lv_color_hex(C_AMBER), LV_PART_INDICATOR);
    center_text("正在連線 Wi-Fi", F20, C_INK, 196);
    s_line1 = center_text("", F16, C_MUTED, 226);
    center_text("長按中鍵：重新設定 Wi-Fi", F16, C_MUTED, FOOT_Y);
}

static void connecting_update(const ui_info_t *info) {
    ui_sanitize(info->trying_ssid, s_ssid, sizeof(s_ssid));
    set_text(s_line1, s_ssid);
}

// ------------------------------------------------------------------- menu

static const char *const MENU_ITEMS[RL_MENU_COUNT] = { "重新設定 Wi-Fi", "關於這台電台", "回到電台" };

static void render_menu(void) {
    status_bar(true);
    center_text("選單", F20, C_AMBER, 48);
    for (int i = 0; i < RL_MENU_COUNT; i++) {
        s_menu_row[i] = box(s_scr, M, 88 + i * 58, W - 2 * M, 46, C_CARD, 12);
        s_menu_lbl[i] = text(s_menu_row[i], MENU_ITEMS[i], F20, C_INK, 0, 10, W - 2 * M, LV_TEXT_ALIGN_CENTER);
    }
    center_text("上下選擇・中鍵確定", F16, C_MUTED, FOOT_Y);
}

static void menu_update(const rl_t *rl) {
    for (int i = 0; i < RL_MENU_COUNT; i++) {
        const bool sel = i == rl->menu_sel;
        lv_obj_set_style_bg_color(s_menu_row[i], lv_color_hex(sel ? C_AMBER : C_CARD), 0);
        set_color(s_menu_lbl[i], sel ? C_DARK : C_INK);
    }
}

// ------------------------------------------------------------------ about

static void render_about(void) {
    status_bar(true);
    center_text("關於台灣電台", F20, C_AMBER, 44);
    s_line1 = text(s_scr, "", F16, C_INK, 28, 80, W - 56, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_line_space(s_line1, 4, 0);
    center_text("按中鍵返回", F16, C_MUTED, FOOT_Y);
}

static void about_update(const rl_t *rl, const ui_info_t *info) {
    ui_sanitize(info->sta_ok ? info->sta_ssid : "-", s_ssid, sizeof(s_ssid));
    char audio[40] = "-";
    if (info->codec[0] && info->sample_rate) {
        // MP3 streams report no bitrate, so show the sample rate instead.
        snprintf(audio, sizeof(audio), "%s %lu.%lu kHz", info->codec, (unsigned long)(info->sample_rate / 1000),
                 (unsigned long)(info->sample_rate % 1000 / 100));
    }
    snprintf(s_buf, sizeof(s_buf),
             "版本 %s\n"
             "Wi-Fi：%s\n"
             "訊號：%s%d dBm\n"
             "位址：%s\n"
             "音訊：%s\n"
             "音量：%u\n"
             "節目來自各電台官方直播",
             TW_RADIO_VERSION, s_ssid, info->sta_ok ? "" : "- ", info->sta_ok ? info->rssi : 0,
             info->sta_ok ? info->sta_ip : "-", audio, rl->volume);
    set_text(s_line1, s_buf);
}

// ------------------------------------------------------------------- boot

static void render_boot(void) {
    center_text("台灣電台", F28, C_AMBER, 120);
    center_text("Taiwan Radio", F16, C_MUTED, 162);
}

// -------------------------------------------------------------------- API

static lv_obj_t *new_screen(void) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    return scr;
}

void ui_init(void) {
    s_scr = NULL;
}

void ui_render(const rl_t *rl, const ui_info_t *info) {
    lv_obj_t *old = s_scr;
    s_bat_shell = s_bat_nub = s_bat_fill = s_bat_lbl = NULL;
    memset(s_wifi, 0, sizeof(s_wifi));
    s_group = s_name = s_status = s_needle = s_index = s_hint = s_vol = s_vol_fill = s_vol_lbl = NULL;
    memset(s_eq, 0, sizeof(s_eq));
    s_line1 = s_line2 = NULL;
    memset(s_menu_row, 0, sizeof(s_menu_row));
    memset(s_menu_lbl, 0, sizeof(s_menu_lbl));
    s_eq_running = false;

    s_scr = new_screen();
    s_shown = rl->screen;
    switch (rl->screen) {
    case RL_SCREEN_PLAYER:
        render_player(rl);
        break;
    case RL_SCREEN_SETUP:
        render_setup(info);
        break;
    case RL_SCREEN_CONNECTING:
        render_connecting();
        break;
    case RL_SCREEN_MENU:
        render_menu();
        break;
    case RL_SCREEN_ABOUT:
        render_about();
        break;
    default:
        render_boot();
        break;
    }
    lv_screen_load(s_scr);
    // Deleting the old screen also deletes the animations attached to its objects.
    if (old) lv_obj_delete(old);
    ui_refresh(rl, info);
}

void ui_refresh(const rl_t *rl, const ui_info_t *info) {
    if (!s_scr) return;
    if (rl->screen != s_shown) {
        ui_render(rl, info);
        return;
    }
    status_bar_update(info);
    switch (rl->screen) {
    case RL_SCREEN_PLAYER:
        player_update(rl);
        break;
    case RL_SCREEN_SETUP:
        setup_update(rl, info);
        break;
    case RL_SCREEN_CONNECTING:
        connecting_update(info);
        break;
    case RL_SCREEN_MENU:
        menu_update(rl);
        break;
    case RL_SCREEN_ABOUT:
        about_update(rl, info);
        break;
    default:
        break;
    }
}
