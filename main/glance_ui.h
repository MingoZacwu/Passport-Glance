#pragma once
#include "glance_ble.h"
#include "glance_tools.h"
#include "glance_security.h"

enum glance_page { HOME, DETAIL, QUICK_CONTROLS, SETTINGS, PAIRING, CONFIRM, FINDER, CLEAR, LOW_BATTERY, ABOUT,
                   INCOMING, TOOLBOX, CAMERA, MUSIC, DISCONNECTED, RULES, RULE_CONTEXT, RULE_CATEGORIES,
                   RULE_APPS, RULE_APP_EDIT, SECURITY, SECURITY_PIN, LOCKED_NOTICE, UNLOCK };

enum glance_toolbox_item { TOOLBOX_FIND_PHONE, TOOLBOX_CAMERA, TOOLBOX_MUSIC, TOOLBOX_ITEM_COUNT };

enum glance_security_row {
    SECURITY_SET_OR_AUTO, SECURITY_RANGE, SECURITY_LOCK_NOW, SECURITY_CHANGE, SECURITY_OFF, SECURITY_ROW_COUNT
};

typedef struct {
    enum glance_page page;
    const char *firmware_version; // Points to the immutable application descriptor.
    glance_link_t link;
    unsigned bars;
    glance_distance_t distance;
    int battery;
    uint32_t now_s;
    unsigned selected, count, setting;
    enum glance_quick_item quick_item;
    uint8_t low_battery;
    bool save_failed, resume_on_key;
    glance_preview_t home_preview;
    glance_settings_t settings;
    glance_notice_t detail;
    glance_call_t call;
    glance_media_t media;
    unsigned tool;
    bool shutter_ready;
    bool call_muted, call_sound_enabled;
    const glance_rules_t *rules; // Immutable while the app task draws.
    const glance_app_rule_t *rule_app;
    uint8_t rule_row, rule_category, app_draft, category_draft, rule_error;
    glance_guard_t guard;
    glance_pin_flow_t pin_flow;
    glance_security_message_t security_message;
    bool password_enabled, automatic_lock;
    glance_lock_range_t lock_range;
    uint8_t security_row, pin_count;
    unsigned retry_seconds;
} glance_view_t;

void glance_ui_init(void);
void glance_ui_draw(const glance_view_t *v);
void glance_ui_scroll(int direction);
