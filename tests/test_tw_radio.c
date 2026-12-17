// tests/test_tw_radio.c - host tests for the Taiwan radio app's pure logic:
// station list, screen/playback state machine, setup form parsing, stream format.
#include "form.h"
#include "radio_logic.h"
#include "stations.h"
#include "stream_fmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_fail;
static int s_pass;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (cond) {                                                                 \
            s_pass++;                                                               \
        } else {                                                                    \
            s_fail++;                                                               \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                           \
    } while (0)

// ---------------------------------------------------------------- stations
static void test_stations(void) {
    CHECK(STATION_COUNT == 12);
    CHECK(strcmp(STATIONS[STATION_DEFAULT].name, "IC之音竹科廣播") == 0);
    for (size_t i = 0; i < STATION_COUNT; i++) {
        CHECK(strncmp(STATIONS[i].url, "http://", 7) == 0);  // plain HTTP: no TLS memory
        CHECK(STATIONS[i].codec == STATION_CODEC_MP3 || STATIONS[i].codec == STATION_CODEC_AAC);
        CHECK(strlen(STATIONS[i].name) > 0 && strlen(STATIONS[i].group) > 0);
        for (size_t j = i + 1; j < STATION_COUNT; j++) CHECK(strcmp(STATIONS[i].url, STATIONS[j].url) != 0);
    }
    CHECK(station_wrap(-1) == STATION_COUNT - 1);
    CHECK(station_wrap((int)STATION_COUNT) == 0);
    CHECK(station_wrap(-25) == station_wrap(-1));
    CHECK(station_sanitize(3) == 3);
    CHECK(station_sanitize(99) == STATION_DEFAULT);
}

// ------------------------------------------------------------- radio_logic
static rl_t s_rl;

static rl_out_t boot_to_player(uint32_t now) {
    rl_out_t o = rl_init(&s_rl, 12, 0, 60, true);
    CHECK(s_rl.screen == RL_SCREEN_CONNECTING && o.net_connect && o.redraw && o.volume);
    o = rl_handle(&s_rl, RL_IN_NET_UP, now);
    CHECK(s_rl.screen == RL_SCREEN_PLAYER && o.play && o.redraw);
    CHECK(s_rl.play == RL_PLAY_BUFFERING);
    return o;
}

static void test_logic_boot(void) {
    rl_out_t o = rl_init(&s_rl, 12, 5, 60, false);
    CHECK(s_rl.screen == RL_SCREEN_SETUP && o.portal_start && !o.net_connect);
    CHECK(s_rl.station == 5);
    // Out-of-range station / volume from old NVS data are repaired.
    o = rl_init(&s_rl, 12, 40, 250, true);
    CHECK(s_rl.station == 0 && s_rl.volume == RL_VOLUME_DEFAULT);
    CHECK(rl_volume_sanitize(63) == 60);
    boot_to_player(1000);
    o = rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 1500);
    CHECK(s_rl.play == RL_PLAY_PLAYING && o.refresh);
}

static void test_logic_station_and_volume(void) {
    boot_to_player(0);
    rl_out_t o = rl_handle(&s_rl, RL_IN_DOWN, 100);
    CHECK(s_rl.station == 1 && o.play && s_rl.dirty);
    o = rl_handle(&s_rl, RL_IN_UP, 200);
    o = rl_handle(&s_rl, RL_IN_UP, 300);
    CHECK(s_rl.station == 11 && o.play);
    // Hold DOWN: volume steps down, overlay shown, applied immediately.
    o = rl_handle(&s_rl, RL_IN_DOWN_HOLD, 400);
    CHECK(s_rl.volume == 55 && o.volume && s_rl.volume_shown);
    for (int i = 0; i < 30; i++) o = rl_handle(&s_rl, RL_IN_DOWN_HOLD, 450);
    CHECK(s_rl.volume == 0);
    o = rl_handle(&s_rl, RL_IN_DOWN_HOLD, 460);
    CHECK(!o.volume && s_rl.volume == 0);  // already at the floor
    for (int i = 0; i < 30; i++) o = rl_handle(&s_rl, RL_IN_UP_HOLD, 470);
    CHECK(s_rl.volume == 100);
    // Overlay hides and settings save only after a quiet period.
    o = rl_handle(&s_rl, RL_IN_TICK, 470 + RL_VOLUME_SHOW_MS - 1);
    CHECK(s_rl.volume_shown && !o.save);
    o = rl_handle(&s_rl, RL_IN_TICK, 470 + RL_VOLUME_SHOW_MS);
    CHECK(!s_rl.volume_shown && o.refresh);
    o = rl_handle(&s_rl, RL_IN_TICK, 470 + RL_SAVE_DELAY_MS);
    CHECK(o.save && !s_rl.dirty);
    o = rl_handle(&s_rl, RL_IN_TICK, 470 + RL_SAVE_DELAY_MS + 5000);
    CHECK(!o.save);
}

static void test_logic_pause(void) {
    boot_to_player(0);
    rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 10);
    rl_out_t o = rl_handle(&s_rl, RL_IN_OK, 20);
    CHECK(s_rl.play == RL_PLAY_PAUSED && o.stop && !o.play);
    // A late event from the stopped stream must not un-pause.
    o = rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 30);
    CHECK(s_rl.play == RL_PLAY_PAUSED);
    o = rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 30);
    CHECK(s_rl.play == RL_PLAY_PAUSED && !o.stop);
    o = rl_handle(&s_rl, RL_IN_OK, 40);
    CHECK(s_rl.play == RL_PLAY_BUFFERING && o.play);
}

static void test_logic_retry_backoff(void) {
    boot_to_player(0);
    rl_out_t o = rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 1000);
    CHECK(s_rl.play == RL_PLAY_RETRY_WAIT && o.stop && s_rl.retry_at == 1000 + RL_RETRY_FIRST_MS);
    o = rl_handle(&s_rl, RL_IN_TICK, 1000 + RL_RETRY_FIRST_MS - 1);
    CHECK(!o.play);
    o = rl_handle(&s_rl, RL_IN_TICK, 1000 + RL_RETRY_FIRST_MS);
    CHECK(o.play && s_rl.play == RL_PLAY_BUFFERING);
    // Second failure waits twice as long; the wait is capped.
    o = rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 5000);
    CHECK(s_rl.retry_at == 5000 + 2 * RL_RETRY_FIRST_MS && s_rl.fail_streak == 2);
    for (int i = 0; i < 10; i++) {
        rl_handle(&s_rl, RL_IN_TICK, s_rl.retry_at);
        rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 100000);
    }
    CHECK(s_rl.retry_at - 100000 == RL_RETRY_MAX_MS);
    // Success resets the backoff; changing station resets it too.
    rl_handle(&s_rl, RL_IN_TICK, s_rl.retry_at);
    rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 200000);
    CHECK(s_rl.backoff_ms == RL_RETRY_FIRST_MS && s_rl.fail_streak == 0);
    rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 300000);
    o = rl_handle(&s_rl, RL_IN_DOWN, 300001);
    CHECK(o.play && s_rl.fail_streak == 0 && s_rl.play == RL_PLAY_BUFFERING);
}

static void test_logic_network_drop(void) {
    boot_to_player(0);
    rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 10);
    rl_out_t o = rl_handle(&s_rl, RL_IN_NET_LOST, 20);
    CHECK(s_rl.play == RL_PLAY_NO_NET && o.stop);
    // Changing station without network just records the choice.
    o = rl_handle(&s_rl, RL_IN_DOWN, 30);
    CHECK(!o.play && s_rl.station == 1 && s_rl.play == RL_PLAY_NO_NET);
    // Player errors while offline are ignored (no retry storm).
    o = rl_handle(&s_rl, RL_IN_PLAYER_ERROR, 40);
    CHECK(s_rl.play == RL_PLAY_NO_NET);
    o = rl_handle(&s_rl, RL_IN_NET_UP, 50);
    CHECK(o.play && s_rl.play == RL_PLAY_BUFFERING && s_rl.screen == RL_SCREEN_PLAYER);
    // A paused radio stays paused across a reconnect.
    rl_handle(&s_rl, RL_IN_OK, 60);
    rl_handle(&s_rl, RL_IN_NET_LOST, 70);
    o = rl_handle(&s_rl, RL_IN_NET_UP, 80);
    CHECK(!o.play && s_rl.play == RL_PLAY_PAUSED);
}

static void test_logic_menu(void) {
    boot_to_player(0);
    rl_out_t o = rl_handle(&s_rl, RL_IN_OK_LONG, 10);
    CHECK(s_rl.screen == RL_SCREEN_MENU && o.redraw && s_rl.menu_sel == RL_MENU_WIFI);
    o = rl_handle(&s_rl, RL_IN_UP, 20);
    CHECK(s_rl.menu_sel == RL_MENU_BACK);
    o = rl_handle(&s_rl, RL_IN_DOWN, 30);
    o = rl_handle(&s_rl, RL_IN_DOWN, 40);
    CHECK(s_rl.menu_sel == RL_MENU_ABOUT);
    // UP / DOWN in the menu must not change station; hold still changes volume.
    CHECK(s_rl.station == 0);
    o = rl_handle(&s_rl, RL_IN_UP_HOLD, 45);
    CHECK(o.volume && s_rl.volume == 65);
    o = rl_handle(&s_rl, RL_IN_OK, 50);
    CHECK(s_rl.screen == RL_SCREEN_ABOUT && o.redraw);
    o = rl_handle(&s_rl, RL_IN_OK, 60);
    CHECK(s_rl.screen == RL_SCREEN_MENU);
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 70);
    CHECK(s_rl.screen == RL_SCREEN_PLAYER && o.redraw && !o.play);  // audio kept playing
}

static void test_logic_setup_from_menu(void) {
    boot_to_player(0);
    rl_handle(&s_rl, RL_IN_PLAYER_PLAYING, 5);
    rl_handle(&s_rl, RL_IN_OK_LONG, 10);
    rl_out_t o = rl_handle(&s_rl, RL_IN_OK, 20);  // 重新設定 Wi-Fi
    CHECK(s_rl.screen == RL_SCREEN_SETUP && o.portal_start && o.stop && s_rl.play == RL_PLAY_IDLE);
    o = rl_handle(&s_rl, RL_IN_NET_LOST, 25);  // the portal drops the old network
    CHECK(s_rl.screen == RL_SCREEN_SETUP && !o.play);
    o = rl_handle(&s_rl, RL_IN_PHONE_JOINED, 30);
    CHECK(s_rl.phone_joined && o.refresh);
    o = rl_handle(&s_rl, RL_IN_SETUP_SUBMIT, 40);
    CHECK(s_rl.setup == RL_SETUP_TRYING);
    // Cancel is refused while a submitted network is being tried.
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 45);
    CHECK(s_rl.screen == RL_SCREEN_SETUP && !o.portal_stop);
    o = rl_handle(&s_rl, RL_IN_NET_FAILED, 50);
    CHECK(s_rl.setup == RL_SETUP_FAILED && s_rl.screen == RL_SCREEN_SETUP);
    // Long OK now cancels and retries the saved Wi-Fi.
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 60);
    CHECK(s_rl.screen == RL_SCREEN_CONNECTING && o.portal_stop && o.net_connect);
    o = rl_handle(&s_rl, RL_IN_NET_UP, 70);
    CHECK(s_rl.screen == RL_SCREEN_PLAYER && o.play);
}

static void test_logic_first_setup(void) {
    rl_out_t o = rl_init(&s_rl, 12, 0, 60, false);
    CHECK(o.portal_start);
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 10);  // nothing saved: cannot cancel
    CHECK(s_rl.screen == RL_SCREEN_SETUP && !o.portal_stop);
    o = rl_handle(&s_rl, RL_IN_UP, 15);
    CHECK(!o.play && !o.redraw);
    rl_handle(&s_rl, RL_IN_SETUP_SUBMIT, 20);
    o = rl_handle(&s_rl, RL_IN_NET_UP, 30);
    CHECK(s_rl.screen == RL_SCREEN_PLAYER && o.portal_stop && o.play && s_rl.have_creds);
}

static void test_logic_saved_wifi_fails(void) {
    rl_init(&s_rl, 12, 0, 60, true);
    rl_out_t o = rl_handle(&s_rl, RL_IN_NET_FAILED, 10);
    CHECK(s_rl.screen == RL_SCREEN_SETUP && o.portal_start);
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 20);  // "try the saved one again"
    CHECK(s_rl.screen == RL_SCREEN_CONNECTING && o.net_connect && o.portal_stop);
    // Long OK while connecting jumps to setup.
    o = rl_handle(&s_rl, RL_IN_OK_LONG, 30);
    CHECK(s_rl.screen == RL_SCREEN_SETUP && o.portal_start);
}

// --------------------------------------------------------------------- form
static void test_form(void) {
    char ssid[FORM_SSID_MAX + 1], pass[FORM_PASS_MAX + 1], out[64];
    const char *b = "ssid=MyHome&pass=secret123";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_OK);
    CHECK(strcmp(ssid, "MyHome") == 0 && strcmp(pass, "secret123") == 0);
    // Chinese SSID (UTF-8 percent-encoded), '+' as space, typed SSID wins.
    b = "ssid=Other&ssid_text=%E5%A7%9C%E5%AE%B6+5G&pass=a%26b%3Dc%25dddd";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_OK);
    CHECK(strcmp(ssid, "姜家 5G") == 0 && strcmp(pass, "a&b=c%dddd") == 0);
    // Empty typed SSID falls back to the select.
    b = "ssid_text=&ssid=Cafe&pass=";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_OK);
    CHECK(strcmp(ssid, "Cafe") == 0 && pass[0] == '\0');
    b = "pass=12345678";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_NO_SSID);
    b = "ssid=x&pass=1234567";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_PASS_SHORT && ssid[0] == '\0');
    b = "ssid=123456789012345678901234567890123&pass=";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_SSID_LONG);
    b = "ssid=ab%2&pass=";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_BAD_ENCODING);
    b = "ssid=ab%00c&pass=";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_BAD_ENCODING);
    b = "ssid=ok&pass=%zz345678";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_ERR_BAD_ENCODING);
    // A field name that only starts with "ssid" is not "ssid".
    b = "ssidx=evil&ssid=good&pass=";
    CHECK(form_parse_wifi(b, strlen(b), ssid, pass) == FORM_OK && strcmp(ssid, "good") == 0);
    // Not NUL-terminated input is bounded by len.
    char raw[] = { 's', 's', 'i', 'd', '=', 'a', 'b', 'c', 'X', 'X' };
    CHECK(form_parse_wifi(raw, 8, ssid, pass) == FORM_OK && strcmp(ssid, "abc") == 0);
    // 64 hex digits is a valid raw PSK; 65 is too long.
    char big[200];
    strcpy(big, "ssid=n&pass=");
    for (int i = 0; i < 64; i++) strcat(big, "a");
    CHECK(form_parse_wifi(big, strlen(big), ssid, pass) == FORM_OK && strlen(pass) == 64);
    strcat(big, "a");
    CHECK(form_parse_wifi(big, strlen(big), ssid, pass) == FORM_ERR_PASS_LONG);

    CHECK(form_url_decode("a%41", 4, out, sizeof(out)) == 2 && strcmp(out, "aA") == 0);
    CHECK(form_url_decode("abc", 3, out, 3) == -1);  // no room for NUL
    CHECK(form_url_decode("%4", 2, out, sizeof(out)) == -1);

    CHECK(form_html_escape("<b>\"Tom's\" & co</b>", out, sizeof(out)));
    CHECK(strcmp(out, "&lt;b&gt;&quot;Tom&#39;s&quot; &amp; co&lt;/b&gt;") == 0);
    CHECK(!form_html_escape("<<<<", out, 8) && out[0] == '\0');

    CHECK(form_json_escape("a\"b\\c\n姜", out, sizeof(out)));
    CHECK(strcmp(out, "a\\\"b\\\\c\\u000a姜") == 0);
    CHECK(!form_json_escape("\"\"\"", out, 6) && out[0] == '\0');
    CHECK(form_json_escape("", out, 1) && out[0] == '\0');
}

// --------------------------------------------------------------- stream_fmt
static void test_stream_fmt(void) {
    CHECK(stream_fmt_from_content_type("audio/mpeg") == STREAM_FMT_MP3);
    CHECK(stream_fmt_from_content_type("Audio/MP3") == STREAM_FMT_MP3);
    CHECK(stream_fmt_from_content_type("audio/aac") == STREAM_FMT_AAC);
    CHECK(stream_fmt_from_content_type("audio/aacp; charset=x") == STREAM_FMT_AAC);
    CHECK(stream_fmt_from_content_type("application/vnd.apple.mpegurl") == STREAM_FMT_HLS);
    CHECK(stream_fmt_from_content_type("text/html; charset=utf-8") == STREAM_FMT_TEXT);
    CHECK(stream_fmt_from_content_type("application/octet-stream") == STREAM_FMT_UNKNOWN);
    CHECK(stream_fmt_from_content_type(NULL) == STREAM_FMT_UNKNOWN);

    // Two consecutive MPEG-1 layer III frames, 128 kbps 44.1 kHz: 417 bytes each.
    uint8_t mp3[900];
    memset(mp3, 0, sizeof(mp3));
    const uint8_t mh[4] = { 0xFF, 0xFB, 0x90, 0x64 };
    memcpy(mp3 + 3, mh, 4);
    memcpy(mp3 + 3 + 417, mh, 4);
    CHECK(stream_fmt_sniff(mp3, sizeof(mp3)) == STREAM_FMT_MP3);
    // A single sync word is not enough.
    memset(mp3 + 3 + 417, 0, 4);
    CHECK(stream_fmt_sniff(mp3, sizeof(mp3)) == STREAM_FMT_UNKNOWN);

    // ADTS AAC-LC 22.05 kHz stereo, frame length 300.
    uint8_t aac[700];
    memset(aac, 0, sizeof(aac));
    const uint8_t ah[7] = { 0xFF, 0xF1, 0x58, 0x80, (uint8_t)(300 >> 3), (uint8_t)((300 & 7) << 5) | 0x1F, 0xFC };
    memcpy(aac + 10, ah, 7);
    memcpy(aac + 310, ah, 7);
    CHECK(stream_fmt_sniff(aac, sizeof(aac)) == STREAM_FMT_AAC);

    const uint8_t id3[16] = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0x7F, 0x7F };
    CHECK(stream_fmt_sniff(id3, sizeof(id3)) == STREAM_FMT_MP3);
    const char *m3u = "#EXTM3U\n#EXT-X-VERSION:3\n";
    CHECK(stream_fmt_sniff((const uint8_t *)m3u, strlen(m3u)) == STREAM_FMT_HLS);
    const char *html = "\r\n<html>403</html>";
    CHECK(stream_fmt_sniff((const uint8_t *)html, strlen(html)) == STREAM_FMT_TEXT);

    CHECK(stream_fmt_choose(STREAM_FMT_MP3, STREAM_FMT_UNKNOWN, STATION_CODEC_AAC) == STREAM_FMT_MP3);
    CHECK(stream_fmt_choose(STREAM_FMT_UNKNOWN, STREAM_FMT_AAC, STATION_CODEC_MP3) == STREAM_FMT_AAC);
    CHECK(stream_fmt_choose(STREAM_FMT_UNKNOWN, STREAM_FMT_UNKNOWN, STATION_CODEC_MP3) == STREAM_FMT_MP3);
    CHECK(stream_fmt_choose(STREAM_FMT_AAC, STREAM_FMT_TEXT, STATION_CODEC_AAC) == STREAM_FMT_TEXT);
    CHECK(stream_fmt_choose(STREAM_FMT_UNKNOWN, STREAM_FMT_UNKNOWN, STATION_CODEC_AUTO) == STREAM_FMT_UNKNOWN);
}

int main(void) {
    test_stations();
    test_logic_boot();
    test_logic_station_and_volume();
    test_logic_pause();
    test_logic_retry_backoff();
    test_logic_network_drop();
    test_logic_menu();
    test_logic_setup_from_menu();
    test_logic_first_setup();
    test_logic_saved_wifi_fails();
    test_form();
    test_stream_fmt();
    printf("test_tw_radio: %d passed, %d failed\n", s_pass, s_fail);
    return s_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
