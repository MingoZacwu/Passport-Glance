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
#define GLANCE_CATEGORY_COUNT 12
#define GLANCE_APP_RULE_MAX 16
#define GLANCE_ANCS_SILENT 0x01
#define GLANCE_ANCS_IMPORTANT 0x02
#define GLANCE_ANCS_PRE_EXISTING 0x04
#define GLANCE_ANCS_NEGATIVE 0x10
#define GLANCE_ANCS_SYNC_US 3000000
#define GLANCE_VOLUME_COUNT 3
#define GLANCE_BRIGHTNESS_COUNT 4

enum glance_setting {
    SOUND, RINGTONE, VOLUME, DISCONNECT_ALERT, DISCONNECT_SOUND, BRIGHTNESS, TIMEOUT, LIMIT, WAKE,
    HIDE_WAKE_BODY, PREVIEW, OPEN_RULES, OPEN_SECURITY, PAIR, OPEN_ABOUT, SETTING_COUNT
};

// Append fields to preserve the legacy 5/6-byte prefs_v1 and 9-byte prefs_v2 layouts.
typedef struct {
    uint8_t sound, timeout, limit, wake, preview, ringtone;
    uint8_t hide_wake_body, volume, brightness;
    uint8_t disconnect_alert, disconnect_sound;
} glance_settings_t;

extern const glance_settings_t glance_settings_defaults;
bool glance_settings_valid(const glance_settings_t *prefs);
bool glance_settings_decode(glance_settings_t *out, const uint8_t *bytes, size_t len);
bool glance_setting_enabled(const glance_settings_t *prefs, enum glance_setting item);
// Move one selectable row in direction -1 or +1, wrapping at the ends.
enum glance_setting glance_setting_step(const glance_settings_t *prefs, enum glance_setting item, int direction);
bool glance_settings_advance(glance_settings_t *prefs, enum glance_setting item);
bool glance_disconnect_sound_enabled(const glance_settings_t *prefs);

enum glance_quick_item { QUICK_MUTE, QUICK_LOCK, QUICK_BRIGHTNESS, QUICK_VOLUME, QUICK_WAKE, QUICK_SETTINGS, QUICK_COUNT };
// Action tiles (lock and full settings) do not map to a preference.
enum glance_setting glance_quick_setting(enum glance_quick_item item);
bool glance_quick_enabled(const glance_settings_t *prefs, bool has_password, enum glance_quick_item item);
// Move one selectable tile in row-major order, in direction -1 or +1.
enum glance_quick_item glance_quick_step(const glance_settings_t *prefs, bool has_password,
                                      enum glance_quick_item item, int direction);

typedef struct { uint8_t count, lit; } glance_level_meter_t;
// Disabled level settings retain their value but do not light any segments.
glance_level_meter_t glance_setting_meter(const glance_settings_t *prefs, enum glance_setting item);

enum glance_disconnect_phase { GLANCE_OFFLINE, GLANCE_ONLINE, GLANCE_LOSS_PENDING, GLANCE_LOSS_VISIBLE };
#define GLANCE_DISCONNECT_DELAY_US 3000000

typedef struct {
    enum glance_disconnect_phase phase;
    int64_t deadline_us;
} glance_disconnect_t;

// Feed verified BLE link transitions, not ANCS authorization/service state.
// Suppression at the loss edge consumes the whole episode, even after leaving the finder.
bool glance_disconnect_link(glance_disconnect_t *loss, bool connected, bool suppressed, int64_t now_us);
// Cancels a pending or visible alert without forgetting an active connection.
bool glance_disconnect_dismiss(glance_disconnect_t *loss);
// Returns true only the first time an eligible episode is presented.
bool glance_disconnect_present(glance_disconnect_t *loss, bool can_present, int64_t now_us);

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
    bool consume, disconnect, pending;
} glance_key_gesture_t;

typedef enum {
    GLANCE_KEY_IGNORE, GLANCE_KEY_PAGE, GLANCE_KEY_WAKE, GLANCE_KEY_CALL, GLANCE_KEY_DISCONNECT
} glance_key_route_t;

// Feed press once, then release or long. The first terminating event consumes the gesture.
glance_key_route_t glance_key_route(glance_key_gesture_t *gesture, bool press, bool dark,
                                    bool resume_page, uint32_t live_call, uint32_t drawn_call,
                                    bool disconnect_drawn);

// In the App table, DEFAULT is represented by absence, never by a saved entry.
typedef enum { RULE_DEFAULT, RULE_SILENT, RULE_BLOCK, RULE_COUNT } glance_rule_t;
typedef struct {
    char app[GLANCE_APP], name[GLANCE_NAME];
    uint8_t rule;
} glance_app_rule_t;
typedef struct {
    uint8_t category[GLANCE_CATEGORY_COUNT], important_only, count;
    glance_app_rule_t apps[GLANCE_APP_RULE_MAX];
} glance_rules_t;

typedef struct { bool collect, alert, rule_silent; } glance_notice_policy_t;
uint8_t glance_category(uint8_t category);
int glance_rule_find(const glance_rules_t *rules, const char *app);
bool glance_rule_set(glance_rules_t *rules, const char *app, const char *name, glance_rule_t rule);
bool glance_rules_valid(const glance_rules_t *rules, size_t len);
size_t glance_rules_size(const glance_rules_t *rules);
// Before reading attributes, a blocked category may still have a silent App exception.
bool glance_rule_needs_attributes(const glance_rules_t *rules, uint8_t category);
glance_notice_policy_t glance_notice_policy(const glance_rules_t *rules, uint8_t category,
                                          const char *app, uint8_t flags, bool history);

// ANCS has no end-of-replay event. Treat initial additions as history even without the flag.
bool glance_ancs_is_history(uint8_t flags, bool source_ready, int64_t since_ready_us);

typedef struct {
    uint32_t uid;
    uint32_t received_s; // Monotonic seconds + 1; zero for synced history.
    uint8_t category;
    bool unread, show_charset_hint, rule_silent; // Only an explicit Passport rule, not iOS flags or global mute.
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

typedef struct {
    uint8_t segments;
    bool low, critical;
} glance_battery_icon_t;

glance_battery_icon_t glance_battery_icon(int percent);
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
int glance_decode_app(const glance_frame_t *f, uint32_t uid, char app[GLANCE_APP]);
int glance_decode_notice(const glance_frame_t *f, uint32_t uid, glance_notice_t *out);
int glance_decode_call(const glance_frame_t *f, uint32_t uid, glance_notice_t *out, char *negative_label);
bool glance_decline_label(const char *label);
bool glance_call_can_decline(const glance_call_t *call, uint32_t token);
int glance_decode_name(const glance_frame_t *f, const char *app, char name[GLANCE_NAME]);
