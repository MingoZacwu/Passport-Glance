#include "glance_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void ancs_initial_sync(void)
{
    // Notification Source can send additions before the subscribe write is acknowledged.
    assert(glance_ancs_is_history(0, false, 10 * GLANCE_ANCS_SYNC_US));
    assert(glance_ancs_is_history(0, true, 0));
    assert(glance_ancs_is_history(0, true, GLANCE_ANCS_SYNC_US - 1));
    assert(!glance_ancs_is_history(0, true, GLANCE_ANCS_SYNC_US));
    assert(!glance_ancs_is_history(0, true, 10 * GLANCE_ANCS_SYNC_US));
    // ANCS-marked history stays quiet even outside the fallback window.
    assert(glance_ancs_is_history(GLANCE_ANCS_PRE_EXISTING, true, 10 * GLANCE_ANCS_SYNC_US));
    // Other bits (Important, Negative Action) don't make an event historical.
    assert(!glance_ancs_is_history(0x02 | GLANCE_ANCS_NEGATIVE, true, GLANCE_ANCS_SYNC_US));
    // A fresh subscription re-arms the window, regardless of time since the last one.
    assert(glance_ancs_is_history(0, false, 100 * GLANCE_ANCS_SYNC_US));
    assert(glance_ancs_is_history(0, true, 1));
}

static void inbox_navigation(void)
{
    assert(glance_notice_step(0, -1, 1) == -1);
    for (int dir = -1; dir <= 1; ++dir) assert(glance_notice_step(1, 0, dir) == 0);
    assert(glance_notice_step(4, 3, 1) == 0);
    assert(glance_notice_step(4, 0, -1) == 3);
    assert(glance_notice_step(4, 1, -1) == 0);
    assert(glance_notice_step(4, 1, 1) == 2);
    assert(glance_notice_step(4, 2, 0) == 2);
    assert(glance_notice_step(4, -1, -1) == 3);
    assert(glance_notice_step(4, -1, 1) == 1);
    assert(glance_notice_step(4, -1, 0) == 0);
}

static void inbox_order(void)
{
    glance_inbox_t b = {.limit=2};
    glance_notice_t n = {.uid=10, .unread=true};
    glance_upsert(&b, &n);
    n.uid = 11; glance_upsert(&b, &n);
    n.uid = 12; glance_upsert(&b, &n);
    assert(b.count == 2 && b.items[0].uid == 12 && b.items[1].uid == 11);
    assert(glance_find(&b, 10) == -1);
    n.uid = 11; n.unread = false; glance_upsert(&b, &n);
    assert(b.items[0].uid == 12 && !b.items[1].unread);
    glance_remove(&b, 12);
    assert(b.count == 1 && b.items[0].uid == 11 && b.items[1].uid == 0);
    glance_limit(&b, 0);
    glance_upsert(&b, &n);
    assert(b.count == 0 && !b.items[0].uid);
}

static void fragments(void)
{
    const uint8_t n[] = {0, 0x78, 0x56, 0x34, 0x12, 0, 3, 0, 'a','p','p',
                         1, 3, 0, 0xe4,0xbd,0xa0, 3, 0, 0};
    glance_notice_t x = {0};
    glance_frame_t f = {0};
    for (size_t i = 0; i < sizeof(n); ++i) {
        assert(glance_frame_add(&f, n+i, 1) == 0);
        assert(glance_decode_notice(&f, 0x12345678, &x) == (i+1 == sizeof(n)));
    }
    assert(glance_decode_notice(&f, 1, &x) == -1);
    assert(!strcmp(x.app, "app") && !strcmp(x.title, "\xe4\xbd\xa0") && !*x.body);
    assert(glance_frame_add(&f, n, 1) == 0);
    assert(glance_decode_notice(&f, 0x12345678, &x) == -1);
    assert(glance_frame_add(&f, n, GLANCE_ANCS_CAP) == -1);
    const uint8_t a[] = {1,'a','p','p',0,0,4,0,'N','a','m','e'};
    char name[GLANCE_NAME];
    f.len = 0;
    assert(glance_frame_add(&f, a, 6) == 0 && glance_decode_name(&f, "app", name) == 0);
    assert(glance_frame_add(&f, a+6, sizeof(a)-6) == 0);
    assert(glance_decode_name(&f, "app", name) == 1 && !strcmp(name, "Name"));
    assert(glance_decode_name(&f, "abc", name) == -1);
    f.bytes[7] = 0xff;
    assert(glance_decode_name(&f, "app", name) == -1);
}

static void text(void)
{
    char out[12];
    const uint8_t s[] = {'a', 0xe4, 0xbd, 0xa0, 0xf4, 0x90, 0x80, 0x80, 0, '\n', 0xe4};
    glance_utf8(out, sizeof(out), s, sizeof(s));
    assert(!strcmp(out, "a\xe4\xbd\xa0???? \n"));
    glance_utf8(out, 4, s, sizeof(s));
    assert(!strcmp(out, "a"));
    assert(glance_bars(-95) == 1 && glance_bars(-80) == 2 && glance_bars(-69) == 3 && glance_bars(-58) == 4);
}

static void emoji_text(void)
{
    char mixed[] = "  \U0001F44B\U0001F3FD\n\u4eca\u665a\u89c1 \U0001F469\u200d\U0001F4BB";
    assert(glance_strip_emoji(mixed));
    assert(!strcmp(mixed, "\u4eca\u665a\u89c1"));
    char only[] = "\u3000\U0001F1E8\U0001F1F3 1\ufe0f\u20e3\U0001FAE9\n\u2764\ufe0f ";
    assert(glance_strip_emoji(only) && !*only);
    char keycap[] = "# 123 * \u00a9 \u2122 #\u20e3";
    assert(glance_strip_emoji(keycap) && !strcmp(keycap, "# 123 * \u00a9 \u2122"));
    char no_emoji[] = "3.14 - \u4f60\u597d!";
    assert(!glance_strip_emoji(no_emoji) && !strcmp(no_emoji, "3.14 - \u4f60\u597d!"));
    const uint8_t payload[] = {0, 1,0,0,0, 0,0,0, 1,0,0, 3,4,0, 0xf0,0x9f,0x98,0x80};
    glance_frame_t f = {0};
    glance_notice_t n = {0};
    assert(glance_frame_add(&f, payload, sizeof(payload)) == 0);
    assert(glance_decode_notice(&f, 1, &n) == 1 && n.show_charset_hint && !*n.title && !*n.body);
    // A real title must not suppress the warning for an emoji-only body.
    const uint8_t titled[] = {0, 1,0,0,0, 0,0,0, 1,1,0,'T', 3,4,0, 0xf0,0x9f,0x98,0x80};
    f.len = 0;
    assert(glance_frame_add(&f, titled, sizeof(titled)) == 0);
    assert(glance_decode_notice(&f, 1, &n) == 1 && n.show_charset_hint && !strcmp(n.title, "T") && !*n.body);
    // A genuinely empty body with a normal title is not a filtering failure.
    f.len = sizeof(titled) - 4;
    f.bytes[13] = 0;
    assert(glance_decode_notice(&f, 1, &n) == 1 && !n.show_charset_hint && !*n.body);
    // Mixed body keeps its text and shows no warning.
    f.len = 0;
    assert(glance_frame_add(&f, titled, sizeof(titled)) == 0);
    f.bytes[13] = 5;
    assert(glance_frame_add(&f, (const uint8_t *)"X", 1) == 0);
    assert(glance_decode_notice(&f, 1, &n) == 1 && !n.show_charset_hint && !strcmp(n.body, "X"));
}

static void proximity(void)
{
    glance_proximity_t p = {0};
    assert(glance_bars(GLANCE_RSSI_UNKNOWN) == 0);
    assert(glance_bars(-128) == 0);
    for (int i = 0; i < 8; ++i) {
        glance_distance_t weak = glance_proximity_sample(&p, -86);
        assert(weak.steps == 3 && weak.trend == 0);
    }
    glance_distance_t strong = glance_proximity_sample(&p, -50);
    assert(strong.trend == 1 && strong.steps > 3);
    for (int i = 0; i < 45; ++i) strong = glance_proximity_sample(&p, -50);
    assert(strong.steps == 10 && strong.trend == 0);
    assert(glance_proximity_sample(&p, -92).trend == -1);
    assert(!glance_proximity_sample(&p, GLANCE_RSSI_UNKNOWN).steps && !p.samples);
    assert(glance_proximity_sample(&p, -127).steps == 1);
}

static void battery_icon_levels(void)
{
    const struct {
        int percent;
        glance_battery_icon_t expected;
    } cases[] = {
        {-1, {0, false, false}},
        {0,  {0, true, true}},
        {9,  {0, true, true}},
        {10, {1, true, false}},
        {20, {1, true, false}},
        {21, {2, false, false}},
        {50, {2, false, false}},
        {51, {3, false, false}},
        {89, {3, false, false}},
        {90, {4, false, false}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const glance_battery_icon_t icon = glance_battery_icon(cases[i].percent);
        assert(icon.segments == cases[i].expected.segments);
        assert(icon.low == cases[i].expected.low);
        assert(icon.critical == cases[i].expected.critical);
    }
}

static void battery_warnings(void)
{
    uint8_t latch = 0;
    assert(!glance_battery_warning(&latch, -1));
    assert(!glance_battery_warning(&latch, 21));
    assert(glance_battery_warning(&latch, 20) == 20);
    assert(!glance_battery_warning(&latch, 19));
    assert(!glance_battery_warning(&latch, 22));
    assert(!glance_battery_warning(&latch, 20));
    assert(glance_battery_warning(&latch, 10) == 10);
    assert(!glance_battery_warning(&latch, 9));
    assert(!glance_battery_warning(&latch, 14));
    assert(glance_battery_warning(&latch, 10) == 10);
    assert(!glance_battery_warning(&latch, 24));
    assert(glance_battery_warning(&latch, 8) == 10);
    assert(!glance_battery_warning(&latch, 18));
}

static void incoming_call(void)
{
    const uint8_t data[] = {0, 9,0,0,0, 0,0,0, 1,3,0,'A','d','a', 3,0,0,
                            7,7,0,'D','e','c','l','i','n','e'};
    glance_frame_t f = {0};
    glance_notice_t n = {0};
    char label[GLANCE_CALL_LABEL];
    assert(glance_frame_add(&f, data, sizeof(data)-1) == 0);
    assert(glance_decode_call(&f, 9, &n, label) == 0);
    assert(glance_frame_add(&f, data + sizeof(data)-1, 1) == 0);
    assert(glance_decode_call(&f, 9, &n, label) == 1);
    assert(!strcmp(n.title, "Ada") && glance_decline_label(label));
    assert(glance_decode_call(&f, 8, &n, label) == -1);
    assert(glance_decline_label("\u62d2\u63a5") && glance_decline_label("\u62d2\u7edd") &&
           glance_decline_label("\u62d2\u63a5\u6765\u7535") && glance_decline_label("  DECLINE Call "));
    assert(!glance_decline_label("") && !glance_decline_label("Dismiss") && !glance_decline_label("Decline later") &&
           !glance_decline_label("End Call"));
    glance_call_t call = {.token=9,.action=CALL_CAN_DECLINE};
    assert(glance_call_can_decline(&call, 9));
    assert(!glance_call_can_decline(&call, 8) && !glance_call_can_decline(&call, 0));
    call.action = CALL_SENDING;
    assert(!glance_call_can_decline(&call, 9));
}

static void test_disconnect(void)
{
    glance_disconnect_t loss = {0};
    const int64_t delay = GLANCE_DISCONNECT_DELAY_US;
    // Offline at startup and an unverified connection that never encrypted do not alert.
    assert(!glance_disconnect_link(&loss, false, false, 0));
    assert(!glance_disconnect_present(&loss, true, delay));
    assert(glance_disconnect_link(&loss, true, false, delay));

    assert(glance_disconnect_link(&loss, false, false, 2 * delay));
    assert(!glance_disconnect_present(&loss, true, 3 * delay - 1));
    // A quick reconnect cancels the pending alarm, even if notifications are not ready.
    assert(glance_disconnect_link(&loss, true, false, 3 * delay - 1));
    assert(!glance_disconnect_present(&loss, true, 3 * delay));

    assert(glance_disconnect_link(&loss, false, false, 4 * delay));
    assert(!glance_disconnect_link(&loss, false, false, 5 * delay - 1)); // Not another loss.
    assert(!glance_disconnect_present(&loss, false, 5 * delay)); // Respect a higher priority alert.
    assert(glance_disconnect_present(&loss, true, 5 * delay));
    assert(loss.phase == GLANCE_LOSS_VISIBLE && !glance_disconnect_present(&loss, true, 6 * delay));
    assert(glance_disconnect_link(&loss, true, false, 6 * delay) && loss.phase == GLANCE_ONLINE);

    // Finder, settings off, or deliberate re-pair suppress the entire outage, not just its timer.
    assert(glance_disconnect_link(&loss, false, true, 7 * delay));
    assert(!glance_disconnect_link(&loss, false, false, 8 * delay));
    assert(!glance_disconnect_present(&loss, true, 9 * delay));
    assert(glance_disconnect_link(&loss, true, true, 9 * delay));
    assert(!glance_disconnect_dismiss(&loss)); // Entering the finder while online still tracks the link.
    assert(glance_disconnect_link(&loss, false, false, 10 * delay));
    assert(glance_disconnect_dismiss(&loss)); // Enter finder or turn off the master while pending.
    assert(!glance_disconnect_present(&loss, true, 11 * delay));
    assert(glance_disconnect_link(&loss, true, false, 12 * delay));
    assert(glance_disconnect_link(&loss, false, false, 13 * delay));
    assert(glance_disconnect_present(&loss, true, 14 * delay));
    assert(glance_disconnect_dismiss(&loss)); // OK; stays dismissed until another verified connection.
    assert(!glance_disconnect_present(&loss, true, 15 * delay));
    assert(!glance_disconnect_link(&loss, false, false, 16 * delay));
}

static void test_key_wake_after_call(void)
{
    glance_key_gesture_t key = {0};
    // An ordinary auto-off consumes the wake gesture, not the next press.
    assert(glance_key_route(&key, false, true, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, true, false, 0, 0, false) == GLANCE_KEY_WAKE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_PAGE);

    // An incoming call woke the screen. A long press can go to that call.
    assert(glance_key_route(&key, true, false, false, 11, 11, false) == GLANCE_KEY_CALL);
    assert(glance_key_route(&key, false, false, false, 11, 11, false) == GLANCE_KEY_CALL);
    // Rejection ends the call and restores darkness without a new LVGL frame.
    assert(glance_key_route(&key, false, true, false, 0, 11, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, true, false, 0, 11, false) == GLANCE_KEY_WAKE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 0, 0, false) == GLANCE_KEY_PAGE);

    // Never send a held key to a replacement call or to an underlying page.
    assert(glance_key_route(&key, true, false, false, 11, 11, false) == GLANCE_KEY_CALL);
    assert(glance_key_route(&key, false, false, false, 12, 12, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 12, 11, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, false, false, false, 12, 12, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 0, 12, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);

    // Returning from a notification overlay only restores the prior tool page.
    assert(glance_key_route(&key, true, false, true, 0, 0, false) == GLANCE_KEY_PAGE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
}

static void test_key_single_action_per_press(void)
{
    glance_key_gesture_t key = {0};
    // Two consecutive taps both finish on release. Duplicate finishes never repeat an action.
    for (unsigned i = 0; i < 2; ++i) {
        assert(glance_key_route(&key, true, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
        assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
        assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    }
    // A hold routes before release; the release cannot act on the destination page.
    assert(glance_key_route(&key, true, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
    assert(glance_key_route(&key, false, false, false, 0, 0, true) == GLANCE_KEY_IGNORE);
}

static void test_disconnect_keys(void)
{
    glance_key_gesture_t key = {0};
    assert(glance_key_route(&key, true, false, false, 0, 0, true) == GLANCE_KEY_DISCONNECT);
    assert(glance_key_route(&key, false, false, false, 0, 0, true) == GLANCE_KEY_DISCONNECT);
    // The click must not leak into the previous page if reconnect closed the alert mid-gesture.
    assert(glance_key_route(&key, true, false, false, 0, 0, true) == GLANCE_KEY_DISCONNECT);
    assert(glance_key_route(&key, false, false, false, 0, 0, false) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 0, 0, false) == GLANCE_KEY_PAGE);
    assert(glance_key_route(&key, false, false, false, 0, 0, true) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, true, false, 0, 0, true) == GLANCE_KEY_WAKE);
    assert(glance_key_route(&key, false, false, false, 0, 0, true) == GLANCE_KEY_IGNORE);
    assert(glance_key_route(&key, true, false, false, 1, 0, true) == GLANCE_KEY_IGNORE);
}

static void test_settings(void)
{
    glance_settings_t prefs = glance_settings_defaults;
    assert(glance_settings_valid(&prefs));
    const uint8_t timeout_sequence[] = {30, 60, 0, 10, 20};
    for (unsigned i = 0; i < sizeof(timeout_sequence); ++i) {
        assert(glance_settings_advance(&prefs, TIMEOUT) && prefs.timeout == timeout_sequence[i]);
    }
    const uint8_t limit_sequence[] = {40, 10, 20};
    for (unsigned i = 0; i < sizeof(limit_sequence); ++i) {
        assert(glance_settings_advance(&prefs, LIMIT) && prefs.limit == limit_sequence[i]);
    }
    assert(!glance_setting_enabled(&prefs, RINGTONE) && !glance_setting_enabled(&prefs, VOLUME));
    assert(glance_setting_step(&prefs, SOUND, 1) == DISCONNECT_ALERT);
    assert(glance_setting_step(&prefs, DISCONNECT_ALERT, -1) == SOUND);
    assert(glance_setting_step(&prefs, DISCONNECT_ALERT, 1) == BRIGHTNESS);
    assert(glance_setting_step(&prefs, BRIGHTNESS, -1) == DISCONNECT_ALERT);
    assert(glance_setting_step(&prefs, SOUND, -1) == OPEN_ABOUT);
    assert(glance_setting_step(&prefs, OPEN_ABOUT, 1) == SOUND);
    const glance_settings_t muted = prefs;
    assert(!glance_settings_advance(&prefs, RINGTONE) && !glance_settings_advance(&prefs, VOLUME));
    assert(!memcmp(&muted, &prefs, sizeof(prefs)));
    assert(glance_settings_advance(&prefs, SOUND) && prefs.sound == 1);
    assert(glance_setting_step(&prefs, SOUND, 1) == RINGTONE);
    assert(glance_setting_step(&prefs, RINGTONE, 1) == VOLUME);
    assert(glance_setting_step(&prefs, DISCONNECT_ALERT, -1) == VOLUME);
    for (unsigned i = 1; i <= GLANCE_TONE_COUNT; ++i) {
        assert(glance_settings_advance(&prefs, RINGTONE) && prefs.ringtone == i % GLANCE_TONE_COUNT);
    }
    assert(glance_settings_advance(&prefs, SOUND) && prefs.sound == 0);
    assert(glance_settings_advance(&prefs, WAKE) && prefs.wake == 0);
    assert(glance_settings_advance(&prefs, PREVIEW) && prefs.preview == 1);
    const glance_settings_t saved = prefs;
    assert(!glance_settings_advance(&prefs, PAIR) &&
           !glance_settings_advance(&prefs, OPEN_ABOUT) && !memcmp(&saved, &prefs, sizeof(saved)));
    prefs.timeout = 99;
    assert(!glance_settings_valid(&prefs));
}

static void test_quick_controls(void)
{
    glance_settings_t prefs = glance_settings_defaults;
    const enum glance_setting settings[] = {SOUND, SETTING_COUNT, BRIGHTNESS, VOLUME, WAKE, SETTING_COUNT};
    for (enum glance_quick_item item = QUICK_MUTE; item < QUICK_COUNT; ++item)
        assert(glance_quick_setting(item) == settings[item]);

    for (int sound = 0; sound <= 1; ++sound) {
        prefs.sound = sound;
        for (int password = 0; password <= 1; ++password) {
            enum glance_quick_item order[QUICK_COUNT] = {QUICK_MUTE};
            unsigned count = 1;
            if (password) order[count++] = QUICK_LOCK;
            order[count++] = QUICK_BRIGHTNESS;
            if (sound) order[count++] = QUICK_VOLUME;
            order[count++] = QUICK_WAKE;
            order[count++] = QUICK_SETTINGS;
            assert(glance_quick_enabled(&prefs, password, QUICK_LOCK) == (bool)password);
            assert(glance_quick_enabled(&prefs, password, QUICK_VOLUME) == (bool)sound);
            for (unsigned i = 0; i < count; ++i) {
                assert(glance_quick_enabled(&prefs, password, order[i]));
                assert(glance_quick_step(&prefs, password, order[i], 1) == order[(i + 1) % count]);
                assert(glance_quick_step(&prefs, password, order[i], -1) == order[(i + count - 1) % count]);
            }
        }
    }

    for (unsigned i = 0; i < GLANCE_BRIGHTNESS_COUNT; ++i) {
        const glance_level_meter_t meter = glance_setting_meter(&prefs, BRIGHTNESS);
        assert(meter.count == GLANCE_BRIGHTNESS_COUNT && meter.lit == prefs.brightness + 1);
        assert(glance_settings_advance(&prefs, glance_quick_setting(QUICK_BRIGHTNESS)));
    }
    assert(prefs.brightness == glance_settings_defaults.brightness);
    for (unsigned i = 0; i < GLANCE_VOLUME_COUNT; ++i) {
        const glance_level_meter_t meter = glance_setting_meter(&prefs, VOLUME);
        assert(meter.count == GLANCE_VOLUME_COUNT && meter.lit == prefs.volume + 1);
        assert(glance_settings_advance(&prefs, VOLUME));
    }
    assert(prefs.volume == glance_settings_defaults.volume);
    assert(glance_settings_advance(&prefs, glance_quick_setting(QUICK_MUTE)) && !prefs.sound);
    const glance_level_meter_t muted = glance_setting_meter(&prefs, VOLUME);
    assert(muted.count == GLANCE_VOLUME_COUNT && !muted.lit);
    assert(!glance_settings_advance(&prefs, glance_quick_setting(QUICK_VOLUME)));
    assert(glance_settings_advance(&prefs, glance_quick_setting(QUICK_MUTE)) && prefs.sound);
    assert(glance_setting_meter(&prefs, VOLUME).lit == glance_settings_defaults.volume + 1);
    assert(glance_settings_advance(&prefs, glance_quick_setting(QUICK_WAKE)) && !prefs.wake);
    assert(!glance_setting_meter(&prefs, WAKE).count);
}

static void test_disconnect_settings(void)
{
    glance_settings_t prefs = glance_settings_defaults;
    assert(prefs.disconnect_alert && !prefs.disconnect_sound && !prefs.sound);
    assert(!glance_setting_enabled(&prefs, DISCONNECT_SOUND));
    assert(!glance_settings_advance(&prefs, DISCONNECT_SOUND));
    assert(glance_settings_advance(&prefs, SOUND));
    assert(glance_setting_enabled(&prefs, DISCONNECT_SOUND));
    assert(glance_setting_step(&prefs, DISCONNECT_ALERT, 1) == DISCONNECT_SOUND);
    assert(glance_setting_step(&prefs, BRIGHTNESS, -1) == DISCONNECT_SOUND);
    assert(glance_settings_advance(&prefs, DISCONNECT_SOUND) && glance_disconnect_sound_enabled(&prefs));
    // Muting suppresses audio and locks its row, without changing the visual alert or the saved choice.
    assert(glance_settings_advance(&prefs, SOUND));
    assert(prefs.disconnect_alert && prefs.disconnect_sound && !glance_disconnect_sound_enabled(&prefs));
    assert(!glance_setting_enabled(&prefs, DISCONNECT_SOUND));
    assert(!glance_settings_advance(&prefs, DISCONNECT_SOUND));
    assert(glance_settings_advance(&prefs, SOUND) && glance_disconnect_sound_enabled(&prefs));
    // Turning the disconnect alert off independently also locks the row.
    assert(glance_settings_advance(&prefs, DISCONNECT_ALERT));
    assert(!glance_setting_enabled(&prefs, DISCONNECT_SOUND));
    assert(!glance_settings_advance(&prefs, DISCONNECT_SOUND));
    assert(prefs.disconnect_sound && !glance_disconnect_sound_enabled(&prefs));
    assert(glance_setting_step(&prefs, DISCONNECT_ALERT, 1) == BRIGHTNESS);
    assert(glance_setting_step(&prefs, BRIGHTNESS, -1) == DISCONNECT_ALERT);
    assert(glance_settings_advance(&prefs, DISCONNECT_ALERT) && glance_disconnect_sound_enabled(&prefs));
}

static void test_settings_upgrade_and_display(void)
{
    glance_settings_t prefs;
    const uint8_t legacy[] = {1, 30, 40, 0, 1, 2};
    assert(glance_settings_decode(&prefs, legacy, 5) && prefs.ringtone == glance_settings_defaults.ringtone);
    assert(glance_settings_decode(&prefs, legacy, sizeof(legacy)) && !memcmp(&prefs, legacy, sizeof(legacy)));
    assert(prefs.hide_wake_body == 1 && glance_tone_volume(&prefs) == 100);
    assert(glance_settings_advance(&prefs, HIDE_WAKE_BODY) && !prefs.hide_wake_body);

    const uint8_t volumes[] = {70, 85, 100};
    for (unsigned i = 0; i < sizeof(volumes); ++i) {
        assert(glance_settings_advance(&prefs, VOLUME) && glance_tone_volume(&prefs) == volumes[i]);
    }
    const uint8_t levels[] = {100, 25, 50, 72};
    for (unsigned i = 0; i < sizeof(levels); ++i) {
        assert(glance_settings_advance(&prefs, BRIGHTNESS));
        assert(glance_screen_level(&prefs, 0, 60000000) == levels[i]); // Always on or live call
        assert(glance_screen_level(&prefs, 10, 6999999) == levels[i]);
        assert(glance_screen_level(&prefs, 10, 7000000) == levels[i] / 3);
        assert(glance_screen_level(&prefs, 10, 9999999) == levels[i] / 3);
        assert(glance_screen_level(&prefs, 10, 10000000) == 0);
        assert(glance_screen_level(&prefs, 10, 0) == levels[i]); // Activity restores normal level
    }
    const uint8_t v2[] = {1, 60, 10, 1, 0, 1, 0, 1, 3};
    assert(glance_settings_decode(&prefs, v2, sizeof(v2)) && !memcmp(&prefs, v2, sizeof(v2)));
    assert(prefs.disconnect_alert && !prefs.disconnect_sound);
    const uint8_t current[] = {1, 60, 10, 1, 0, 1, 0, 1, 3, 0, 1};
    assert(glance_settings_decode(&prefs, current, sizeof(current)) && !memcmp(&prefs, current, sizeof(current)));
    assert(!glance_settings_decode(&prefs, current, 8) && !memcmp(&prefs, current, sizeof(current)));
    assert(!glance_settings_decode(&prefs, current, 10) && !memcmp(&prefs, current, sizeof(current)));
    const uint8_t invalid[] = {1, 60, 10, 1, 0, 1, 0, 1, 4};
    assert(!glance_settings_decode(&prefs, invalid, sizeof(invalid)) && !memcmp(&prefs, current, sizeof(current)));
    const uint8_t invalid_v3[] = {1, 60, 10, 1, 0, 1, 0, 1, 3, 0, 2};
    assert(!glance_settings_decode(&prefs, invalid_v3, sizeof(invalid_v3)) && !memcmp(&prefs, current, sizeof(current)));
}

static void test_home_preview(void)
{
    glance_settings_t prefs = glance_settings_defaults;
    assert(glance_home_preview(&prefs, false, false) == GLANCE_PREVIEW_SOURCE);
    assert(glance_home_preview(&prefs, true, false) == GLANCE_PREVIEW_PRIVATE);
    // An explicit reveal shows content even in source-only mode, without changing preferences.
    assert(glance_home_preview(&prefs, false, true) == GLANCE_PREVIEW_CONTENT);
    assert(glance_home_preview(&prefs, false, false) == GLANCE_PREVIEW_SOURCE);
    assert(glance_home_preview(&prefs, true, true) == GLANCE_PREVIEW_PRIVATE);

    assert(glance_settings_advance(&prefs, PREVIEW));
    assert(glance_home_preview(&prefs, false, false) == GLANCE_PREVIEW_CONTENT);
    assert(glance_home_preview(&prefs, true, false) == GLANCE_PREVIEW_PRIVATE);
    assert(glance_settings_advance(&prefs, HIDE_WAKE_BODY));
    assert(glance_home_preview(&prefs, true, false) == GLANCE_PREVIEW_CONTENT);
    assert(glance_settings_advance(&prefs, PREVIEW));
    assert(glance_home_preview(&prefs, true, false) == GLANCE_PREVIEW_SOURCE);
}

static void test_notification_rules(void)
{
    glance_rules_t rules = {0};
    const size_t empty_size = glance_rules_size(&rules);
    assert(glance_rules_valid(&rules, empty_size));
    assert(glance_rule_set(&rules, "com.example.chat", "Chat", RULE_DEFAULT));
    assert(!rules.count && glance_rules_size(&rules) == empty_size);
    const glance_notice_policy_t ordinary = glance_notice_policy(&rules, 4, "com.example.chat", 0, false);
    assert(ordinary.collect && ordinary.alert && !ordinary.rule_silent);
    const glance_notice_policy_t history = glance_notice_policy(&rules, 4, "com.example.chat", 0, true);
    assert(history.collect && !history.alert && !history.rule_silent);
    const glance_notice_policy_t ios_silent = glance_notice_policy(&rules, 4, NULL,
        GLANCE_ANCS_SILENT | GLANCE_ANCS_IMPORTANT, false);
    assert(ios_silent.collect && !ios_silent.alert && !ios_silent.rule_silent);
    const glance_notice_policy_t synced_silent = glance_notice_policy(&rules, 4, "com.example.chat",
        GLANCE_ANCS_SILENT | GLANCE_ANCS_PRE_EXISTING, true);
    assert(synced_silent.collect && !synced_silent.alert && !synced_silent.rule_silent);

    rules.important_only = 1;
    const glance_notice_policy_t not_important = glance_notice_policy(&rules, 4, "com.example.chat", 0, false);
    assert(not_important.collect && !not_important.alert && !not_important.rule_silent);
    assert(glance_notice_policy(&rules, 4, "com.example.chat", GLANCE_ANCS_IMPORTANT, false).alert);
    rules.category[4] = RULE_BLOCK;
    assert(!glance_rule_needs_attributes(&rules, 4));
    assert(!glance_notice_policy(&rules, 4, NULL, GLANCE_ANCS_IMPORTANT, false).collect);
    assert(glance_rule_set(&rules, "com.example.chat", "Chat", RULE_SILENT));
    assert(glance_rule_needs_attributes(&rules, 4));
    const glance_notice_policy_t silent = glance_notice_policy(&rules, 4, "com.example.chat", GLANCE_ANCS_IMPORTANT, false);
    assert(silent.collect && !silent.alert && silent.rule_silent); // Explicit App exception beats a blocked category.
    const glance_notice_policy_t ruled_history = glance_notice_policy(&rules, 4, "com.example.chat",
        GLANCE_ANCS_SILENT | GLANCE_ANCS_PRE_EXISTING, true);
    assert(ruled_history.collect && !ruled_history.alert && ruled_history.rule_silent);
    assert(!glance_notice_policy(&rules, 4, "com.example.other", 0, false).collect);
    assert(glance_rule_set(&rules, "com.example.chat", "", RULE_BLOCK));
    assert(!strcmp(rules.apps[0].name, "Chat"));
    const glance_notice_policy_t blocked = glance_notice_policy(&rules, 5, "com.example.chat", GLANCE_ANCS_SILENT, false);
    assert(!blocked.collect && !blocked.alert && !blocked.rule_silent);
    assert(glance_rule_set(&rules, "com.example.chat", NULL, RULE_DEFAULT));
    assert(!rules.count && !rules.apps[0].app[0] && glance_rules_size(&rules) == empty_size);
    assert(!glance_rule_set(&rules, "", NULL, RULE_BLOCK));
    rules.category[0] = RULE_SILENT;
    assert(glance_category(255) == 0);
    const glance_notice_policy_t category_silent = glance_notice_policy(&rules, 255, NULL, GLANCE_ANCS_IMPORTANT, false);
    assert(category_silent.collect && !category_silent.alert && category_silent.rule_silent);

    for (unsigned i = 0; i < GLANCE_APP_RULE_MAX; ++i) {
        char app[GLANCE_APP];
        snprintf(app, sizeof(app), "com.example.app%u", i);
        assert(glance_rule_set(&rules, app, NULL, RULE_BLOCK));
    }
    const size_t full_size = glance_rules_size(&rules);
    assert(glance_rules_valid(&rules, full_size));
    assert(!glance_rules_valid(&rules, full_size - 1));
    assert(!glance_rule_set(&rules, "com.example.extra", NULL, RULE_BLOCK));
    assert(glance_rule_find(&rules, "com.example.app1") == 1);
    assert(glance_rule_set(&rules, "com.example.app1", NULL, RULE_DEFAULT));
    assert(glance_rule_find(&rules, "com.example.app2") == 1);
    assert(glance_rule_set(&rules, "com.example.extra", NULL, RULE_SILENT));
    rules.apps[1].rule = RULE_DEFAULT;
    assert(!glance_rules_valid(&rules, full_size));
    rules.apps[1] = rules.apps[0];
    assert(!glance_rules_valid(&rules, full_size));
}

static void test_app_attribute(void)
{
    const uint8_t app_response[] = {0, 42, 0, 0, 0, 0, 5, 0, 'a', '.', 'a', 'p', 'p'};
    glance_frame_t f = {0};
    char app[GLANCE_APP];
    assert(glance_frame_add(&f, app_response, 9) == 0);
    assert(glance_decode_app(&f, 42, app) == 0);
    assert(glance_frame_add(&f, app_response + 9, sizeof(app_response) - 9) == 0);
    assert(glance_decode_app(&f, 42, app) == 1 && !strcmp(app, "a.app"));
    assert(glance_decode_app(&f, 43, app) < 0);
    f.bytes[8] = ' ';
    assert(glance_decode_app(&f, 42, app) == 1 && !app[0]);
    f.bytes[6] = GLANCE_APP;
    memset(f.bytes + 8, 'a', GLANCE_APP);
    f.len = 8 + GLANCE_APP;
    assert(glance_decode_app(&f, 42, app) == 1 && !app[0]);
}

int main(void)
{
    test_notification_rules();
    test_app_attribute();
    test_key_wake_after_call();
    test_key_single_action_per_press();
    test_disconnect_keys();
    test_disconnect();
    test_settings();
    test_quick_controls();
    test_disconnect_settings();
    test_settings_upgrade_and_display();
    test_home_preview();
    ancs_initial_sync();
    inbox_order(); inbox_navigation(); fragments(); text(); emoji_text(); proximity();
    battery_icon_levels(); battery_warnings(); incoming_call();
    puts("Glance model: PASS");
}
