#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "glance_chime.h"

#pragma once

#define GLANCE_MAX 40
#define GLANCE_APP 64
#define GLANCE_TITLE 73
#define GLANCE_BODY 193
#define GLANCE_NAME 49
#define GLANCE_ANCS_CAP 640
#define GLANCE_RSSI_UNKNOWN 127
#define GLANCE_PROXIMITY_STEPS 10
#define GLANCE_CALL_LABEL 49
#define GLANCE_INCOMING_CALL 1
#define GLANCE_ANCS_NEGATIVE 0x10
#define GLANCE_VOLUME_COUNT 3
#define GLANCE_BRIGHTNESS_COUNT 4

enum glance_setting {
    SOUND, RINGTONE, VOLUME, BRIGHTNESS, TIMEOUT, LIMIT, WAKE, HIDE_WAKE_BODY, PREVIEW,
    PAIR, OPEN_ABOUT, SETTING_COUNT
};

// prefs_v2 appends three fields to the legacy 5/6-byte prefs_v1 layout.
typedef struct {
    uint8_t sound, timeout, limit, wake, preview, ringtone;
    uint8_t hide_wake_body, volume, brightness;
} glance_settings_t;

extern const glance_settings_t glance_settings_defaults;
bool glance_settings_valid(const glance_settings_t *prefs);
bool glance_settings_decode(glance_settings_t *out, const uint8_t *bytes, size_t len);
bool glance_setting_enabled(const glance_settings_t *prefs, enum glance_setting item);
// Move one selectable row in direction -1 or +1, wrapping at the ends.
enum glance_setting glance_setting_step(const glance_settings_t *prefs, enum glance_setting item, int direction);
bool glance_settings_advance(glance_settings_t *prefs, enum glance_setting item);
typedef enum { GLANCE_PREVIEW_SOURCE, GLANCE_PREVIEW_PRIVATE, GLANCE_PREVIEW_CONTENT } glance_preview_t;

glance_preview_t glance_home_preview(const glance_settings_t *prefs, bool notification_wake, bool revealed);
uint8_t glance_tone_volume(const glance_settings_t *prefs);
// Returns the normal/dimmed PWM level or 0 once the sleep deadline is reached.
uint8_t glance_screen_level(const glance_settings_t *prefs, uint8_t timeout_s, int64_t idle_us);

typedef enum {
    CALL_CHECKING, CALL_NO_ACTION, CALL_UNCONFIRMED, CALL_CAN_DECLINE, CALL_SENDING, CALL_FAILED, CALL_SENT
} glance_call_action_t;
typedef struct {
    uint32_t token, uid;
    bool audible;
    glance_call_action_t action;
    char caller[GLANCE_TITLE];
} glance_call_t;

typedef struct {
    uint32_t call_token;
    bool consume;
} glance_key_gesture_t;

typedef enum { GLANCE_KEY_IGNORE, GLANCE_KEY_PAGE, GLANCE_KEY_WAKE, GLANCE_KEY_CALL } glance_key_route_t;

glance_key_route_t glance_key_route(glance_key_gesture_t *gesture, bool press, bool dark,
                                    bool resume_page, uint32_t live_call, uint32_t drawn_call);

typedef struct {
    uint32_t uid;
    uint32_t received_s; // Monotonic seconds + 1; zero for an iOS pre-existing notification.
    uint8_t category;
    bool unread, show_charset_hint;
    char app[GLANCE_APP];
    char name[GLANCE_NAME];
    char title[GLANCE_TITLE];
    char body[GLANCE_BODY];
} glance_notice_t;

typedef struct {
    glance_notice_t items[GLANCE_MAX];
    uint8_t count, limit;
} glance_inbox_t;

int glance_find(const glance_inbox_t *inbox, uint32_t uid);
// An absent selection starts at the newest item. Use -1/0/+1 for up/OK/down.
int glance_notice_step(unsigned count, int selected, int direction);
void glance_upsert(glance_inbox_t *inbox, const glance_notice_t *notice);
void glance_remove(glance_inbox_t *inbox, uint32_t uid);
void glance_limit(glance_inbox_t *inbox, uint8_t limit);
void glance_utf8(char *out, size_t cap, const uint8_t *in, size_t len);
bool glance_strip_emoji(char *text); // In-place, UTF-8; reports whether anything was filtered.
unsigned glance_bars(int rssi);
// Battery warnings arm again only after crossing the respective recovery band.
uint8_t glance_battery_warning(uint8_t *latched, int percent);

typedef struct {
    int fast_q, baseline_q;
    unsigned samples;
} glance_proximity_t;

typedef struct {
    uint8_t steps;
    int8_t trend; // -1 weaker, 0 stable/learning, +1 stronger
} glance_distance_t;

// Call at a fixed interval (500 ms in the finder). Invalid samples clear the
// previous baseline; a reconnection cannot inherit the old phone's signal.
glance_distance_t glance_proximity_sample(glance_proximity_t *p, int rssi);

typedef struct {
    uint8_t bytes[GLANCE_ANCS_CAP];
    size_t len;
} glance_frame_t;

// A result is published only when every requested tuple is present. A negative
// result means a malformed response or a response to an older command.
int glance_frame_add(glance_frame_t *f, const uint8_t *data, size_t len);
int glance_decode_notice(const glance_frame_t *f, uint32_t uid, glance_notice_t *out);
int glance_decode_call(const glance_frame_t *f, uint32_t uid, glance_notice_t *out, char *negative_label);
bool glance_decline_label(const char *label);
bool glance_call_can_decline(const glance_call_t *call, uint32_t token);
int glance_decode_name(const glance_frame_t *f, const char *app, char name[GLANCE_NAME]);
