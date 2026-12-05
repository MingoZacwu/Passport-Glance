#pragma once
#include "glance_ble.h"
#include "glance_tools.h"

enum glance_page { HOME, DETAIL, SETTINGS, PAIRING, CONFIRM, FINDER, CLEAR, LOW_BATTERY, ABOUT, INCOMING, TOOLBOX,
                   CAMERA, MUSIC, DISCONNECTED };

typedef struct {
    enum glance_page page;
    const char *firmware_version; // Points to the immutable application descriptor.
    glance_link_t link;
    unsigned bars;
    glance_distance_t distance;
    int battery;
    uint32_t now_s;
    unsigned selected, count, setting;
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
} glance_view_t;

void glance_ui_init(void);
void glance_ui_draw(const glance_view_t *v);
void glance_ui_scroll(int direction);
