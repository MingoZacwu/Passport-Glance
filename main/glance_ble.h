#pragma once
#include "glance_model.h"
#include "esp_err.h"

typedef enum { GLANCE_PAIR, GLANCE_CONNECT, GLANCE_AUTHORIZE, GLANCE_READY, GLANCE_BT_ERROR } glance_link_t;

esp_err_t glance_ble_start(void);
void glance_ble_battery(int percent);
void glance_ble_repair(void);
void glance_ble_find_phone(bool enabled);
void glance_ble_screen_visible(bool visible);
void glance_ble_decline(uint32_t token);

// Delivered by the NimBLE host task. These callbacks must not touch LVGL.
void glance_link(glance_link_t link, unsigned bars, bool new_session);
// Tracks the verified BLE link independently of ANCS discovery and permissions.
void glance_phone_link(bool connected, bool intentional);
void glance_signal(glance_distance_t distance);
void glance_call_changed(const glance_call_t *call);
void glance_arrived(uint32_t uid, uint8_t category, bool added, bool alert, bool existing);
void glance_gone(uint32_t uid);
void glance_attributes(const glance_notice_t *notice);
void glance_app_name(const char *app, const char *name);
