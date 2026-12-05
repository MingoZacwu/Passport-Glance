#include "glance_ui.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_pins.h"
#include "bsp_display.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "glance";
enum { LOW_TONE = GLANCE_TONE_DISCONNECT + 1, CALL_TONE };
static glance_settings_t config;
static glance_inbox_t inbox;
static SemaphoreHandle_t model_lock;
static QueueHandle_t keys;
static TaskHandle_t audio_task, app_task;
static bool display_paused;
static glance_link_t link = GLANCE_PAIR;
static unsigned bars, revision, alerts, arrivals;
static uint32_t latest_arrival_uid;
static glance_distance_t distance;
static glance_media_t media;
static bool shutter_ready;
static glance_call_t live_call;
// The link state and finder page flag are shared with the NimBLE callback under model_lock.
static glance_disconnect_t disconnect_alert;
static bool in_finder, shown_disconnect;
static atomic_bool ring_allowed, disconnect_sound_allowed;
static uint32_t ring_token, muted_token, shown_call;
static glance_key_gesture_t gestures[BSP_BTN_COUNT];
static bool nvs_ready;

typedef struct { bsp_btn_t key; bsp_btn_ev_t event; } key_event_t;
static glance_view_t view = {.battery = -1};
static uint32_t focus_uid;
static bool focus, dark, notification_wake;
// Temporary reveal belongs to the focused notice, not the saved preview setting.
static bool preview_revealed;
static int64_t last_use;
static uint8_t backlight_level;
static enum glance_page before_warning;
static uint8_t battery_latched;

static void lock(void) { xSemaphoreTake(model_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(model_lock); }

// Called with the model mutex held; wake the app only on a real UI change.
static void changed(void)
{
    ++revision;
    xTaskNotifyGive(app_task);
}

static void cancel_disconnect(void)
{
    if (glance_disconnect_dismiss(&disconnect_alert)) {
        atomic_store(&disconnect_sound_allowed, false);
        changed();
    }
}

void glance_phone_link(bool connected, bool intentional)
{
    lock();
    if (glance_disconnect_link(&disconnect_alert, connected, intentional || in_finder || !config.disconnect_alert,
                               esp_timer_get_time())) {
        atomic_store(&disconnect_sound_allowed, false);
        changed();
    }
    unlock();
}

void glance_link(glance_link_t state, unsigned signal, bool new_session)
{
    lock();
    if (new_session) {
        memset(inbox.items, 0, sizeof(inbox.items));
        inbox.count = 0;
    }
    if (link != state || signal != bars || new_session) changed();
    link = state;
    bars = signal;
    unlock();
}

void glance_signal(glance_distance_t signal)
{
    lock();
    if (signal.steps != distance.steps || signal.trend != distance.trend) changed();
    distance = signal;
    unlock();
}

void glance_media_changed(const glance_media_t *info, bool camera_ready)
{
    lock();
    if (memcmp(&media, info, sizeof(media)) || shutter_ready != camera_ready) {
        media = *info;
        shutter_ready = camera_ready;
        changed();
    }
    unlock();
}

void glance_call_changed(const glance_call_t *call)
{
    lock();
    if (call->token != live_call.token || !call->audible) atomic_store(&ring_allowed, false);
    live_call = *call;
    changed();
    unlock();
}

static uint32_t uptime_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000) + 1; }

void glance_arrived(uint32_t uid, uint8_t category, bool added, bool alert, bool existing)
{
    lock();
    int i = glance_find(&inbox, uid);
    if (i < 0 && !added) { unlock(); return; }
    if (i < 0) {
        const glance_notice_t n = {.uid = uid, .received_s = existing ? 0 : uptime_s(),
                                  .category = category, .unread = !existing};
        glance_upsert(&inbox, &n);
        // Silent live notices should update the preview without triggering a wake or tone.
        if (!existing) {
            latest_arrival_uid = uid;
            ++arrivals;
        }
        if (alert) ++alerts;
    } else inbox.items[i].category = category;
    changed();
    unlock();
}

void glance_gone(uint32_t uid)
{
    lock();
    if (glance_find(&inbox, uid) >= 0) {
        glance_remove(&inbox, uid);
        changed();
    }
    unlock();
}

void glance_attributes(const glance_notice_t *n)
{
    lock();
    int i = glance_find(&inbox, n->uid);
    if (i >= 0) {
        glance_notice_t *old = &inbox.items[i];
        memcpy(old->app, n->app, sizeof(old->app));
        memcpy(old->name, n->name, sizeof(old->name));
        memcpy(old->title, n->title, sizeof(old->title));
        memcpy(old->body, n->body, sizeof(old->body));
        old->show_charset_hint = n->show_charset_hint;
        changed();
    }
    unlock();
}

void glance_app_name(const char *app, const char *name)
{
    lock();
    for (int i = 0; i < inbox.count; ++i) {
        if (!strcmp(inbox.items[i].app, app)) {
            strcpy(inbox.items[i].name, name);
            changed();
        }
    }
    unlock();
}

static bool read_settings(nvs_handle_t h, const char *key, size_t min_len, size_t max_len)
{
    uint8_t bytes[sizeof(config)];
    size_t len = sizeof(bytes);
    return nvs_get_blob(h, key, bytes, &len) == ESP_OK && len >= min_len && len <= max_len &&
        glance_settings_decode(&config, bytes, len);
}

static void load_settings(void)
{
    nvs_ready = nvs_flash_init() == ESP_OK; // Never erase NVS as an initialization fallback.
    config = glance_settings_defaults;
    if (!nvs_ready) {
        ESP_LOGW(TAG, "NVS unavailable; retaining defaults, BLE not started");
        return;
    }
    nvs_handle_t h;
    if (nvs_open("passport_glance", NVS_READONLY, &h) == ESP_OK) {
        const size_t v2_size = offsetof(glance_settings_t, disconnect_alert);
        if (!read_settings(h, "prefs_v3", sizeof(config), sizeof(config)) &&
            !read_settings(h, "prefs_v2", v2_size, v2_size))
            read_settings(h, "prefs_v1", 5, 6);
        nvs_close(h);
    }
}

static bool save_settings(const glance_settings_t *next)
{
    nvs_handle_t h;
    if (!nvs_ready || nvs_open("passport_glance", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, "prefs_v3", next, sizeof(*next)) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) {
        lock();
        const bool limit_changed = config.limit != next->limit;
        config = *next;
        if (!config.disconnect_alert) cancel_disconnect();
        if (limit_changed) {
            glance_limit(&inbox, config.limit);
            changed();
        }
        unlock();
    }
    return ok;
}

static void key_cb(bsp_btn_t key, bsp_btn_ev_t event, void *user)
{
    if (event != BSP_BTN_RELEASE) {
        key_event_t msg = {key, event};
        if (xQueueSend(keys, &msg, 0) == pdPASS) xTaskNotifyGive(app_task);
    }
}

static void tone(void *user)
{
    bool initialized = false, paused = false;
    int applied_volume = -1;
    int16_t buf[GLANCE_TONE_BLOCK];
    static const struct { uint16_t hz, frames; } alarms[][3] = {
        {{760, 1760}, {0, 640}, {510, 2560}},
        {{880, 2560}, {0, 1120}, {1100, 2560}},
    };
    for (;;) {
        uint32_t packed;
        xTaskNotifyWait(0, UINT32_MAX, &packed, portMAX_DELAY);
        const unsigned request = packed & UINT8_MAX;
        const uint8_t volume = packed >> 8;
        if (request > CALL_TONE || (request == CALL_TONE && !atomic_load(&ring_allowed)) ||
            (request == GLANCE_TONE_DISCONNECT && !atomic_load(&disconnect_sound_allowed))) continue;
        if (!initialized) {
            if (bsp_audio_init() != ESP_OK || bsp_audio_set_format(GLANCE_TONE_RATE, 16, 1) != ESP_OK) continue;
            initialized = true;
            ESP_LOGI(TAG, "Audio enabled; internal free=%u largest=%u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        }
        if (applied_volume != volume) {
            // The BSP also retains the level while asleep and reapplies it on wake.
            bsp_audio_set_volume(volume);
            applied_volume = volume;
        }
        if (paused) {
            if (bsp_audio_wake() != ESP_OK) continue;
            paused = false;
        }
        if (request < LOW_TONE) {
            for (unsigned pos = 0;;) {
                if (request == GLANCE_TONE_DISCONNECT && !atomic_load(&disconnect_sound_allowed)) break;
                const size_t n = glance_chime_render(request, pos, buf, GLANCE_TONE_BLOCK);
                if (!n || bsp_audio_write(buf, n * sizeof(*buf)) != ESP_OK) break;
                pos += n;
            }
        } else {
            // Keep the established call and low-battery alert patterns.
            const unsigned alarm = request - LOW_TONE;
            bool ok = true;
            for (unsigned note = 0; ok && note < 3; ++note) {
                const unsigned total = alarms[alarm][note].frames, hz = alarms[alarm][note].hz;
                unsigned phase = 0;
                for (unsigned pos = 0; ok && pos < total; pos += GLANCE_TONE_BLOCK) {
                    if (request == CALL_TONE && !atomic_load(&ring_allowed)) { ok = false; break; }
                    for (unsigned j = 0; j < GLANCE_TONE_BLOCK; ++j) {
                        unsigned i = pos + j;
                        phase = (phase + hz) % GLANCE_TONE_RATE;
                        int triangle = (int)(phase < 8000 ? phase : GLANCE_TONE_RATE - phase) - 4000;
                        unsigned gain = i < 160 ? i : total - i < 320 ? (total - i)/2 : 160;
                        buf[j] = hz ? (int16_t)(triangle * (int)gain / 40) : 0;
                    }
                    ok = bsp_audio_write(buf, sizeof(buf)) == ESP_OK;
                }
            }
        }
        // The last samples may still be in the I2S DMA queue.
        vTaskDelay(pdMS_TO_TICKS(100));
        paused = bsp_audio_sleep() == ESP_OK;
    }
}

static void play(unsigned which)
{
    if (!audio_task) xTaskCreate(tone, "glance_tone", 4096, NULL, 4, &audio_task);
    const uint32_t packed = ((uint32_t)glance_tone_volume(&config) << 8) | which;
    if (audio_task) xTaskNotify(audio_task, packed, eSetValueWithOverwrite);
}

static void set_backlight(uint8_t level)
{
    if (level != backlight_level) {
        bsp_display_backlight(level);
        backlight_level = level;
    }
}

static void light(bool on, bool from_notification)
{
    dark = !on;
    notification_wake = on && from_notification;
    if (on) last_use = esp_timer_get_time();
    glance_ble_screen_visible(on);
    // Keep the panel and BLE connection initialized. Stop the render tick
    // only after the backlight is off, and render before relighting it.
    if (!on) {
        preview_revealed = false;
        set_backlight(0);
    }
    if (display_paused != !on && bsp_lvgl_lock(-1)) {
        if (!on) {
            if (lvgl_port_stop() != ESP_OK) ESP_LOGW(TAG, "Could not pause LVGL tick");
            esp_lcd_panel_disp_on_off(bsp_display_panel(), false);
        } else {
            esp_lcd_panel_disp_on_off(bsp_display_panel(), true);
            if (lvgl_port_resume() != ESP_OK) ESP_LOGW(TAG, "Could not resume LVGL tick");
        }
        display_paused = !on;
        bsp_lvgl_unlock();
    }
}

static void selection(int direction, bool reveal)
{
    lock();
    if (inbox.count) {
        const int selected = focus ? glance_find(&inbox, focus_uid) : -1;
        // Reveal the notice the user saw, even if the inbox changed since the last draw.
        const int i = reveal ? (view.count ? glance_find(&inbox, view.detail.uid) : -1) :
            glance_notice_step(inbox.count, selected, direction);
        if (i >= 0) {
            focus_uid = inbox.items[i].uid;
            focus = true;
            preview_revealed = reveal;
            if (direction == 0 && !reveal) {
                inbox.items[i].unread = false;
                view.page = DETAIL;
            }
        }
    }
    unlock();
}

static void clear_inbox(void)
{
    lock();
    glance_limit(&inbox, 0);
    glance_limit(&inbox, config.limit);
    changed();
    unlock();
    focus = false;
}

static void act(const key_event_t *msg, int *scroll)
{
    const bsp_btn_t k = msg->key;
    lock();
    const uint32_t active_token = live_call.token;
    const bool decline = glance_call_can_decline(&live_call, shown_call);
    unlock();
    const bool press = msg->event == BSP_BTN_PRESS;
    const glance_key_route_t route = glance_key_route(&gestures[k], press, dark,
        notification_wake && view.page != HOME, active_token, shown_call, shown_disconnect);
    if (route == GLANCE_KEY_IGNORE) return;
    if (route == GLANCE_KEY_CALL) {
        if (k == BSP_BTN_OK && msg->event == BSP_BTN_CLICK) {
            muted_token = active_token;
            atomic_store(&ring_allowed, false);
        } else if (k == BSP_BTN_DOWN && msg->event == BSP_BTN_LONG && decline) {
            glance_ble_decline(active_token);
        }
        return;
    }
    if (route == GLANCE_KEY_WAKE) { light(true, false); return; }
    if (route == GLANCE_KEY_DISCONNECT) {
        last_use = esp_timer_get_time();
        if (k == BSP_BTN_OK && (msg->event == BSP_BTN_CLICK || msg->event == BSP_BTN_LONG || msg->event == BSP_BTN_DOUBLE)) {
            lock();
            if (disconnect_alert.phase == GLANCE_LOSS_VISIBLE) cancel_disconnect();
            unlock();
        }
        return;
    }
    const bool reveal = view.page == HOME && k == BSP_BTN_OK &&
        glance_home_preview(&config, notification_wake, false) == GLANCE_PREVIEW_PRIVATE;
    if (press) {
        // Keep the preview hidden until the driver's single/double-click event.
        if (!reveal) notification_wake = false;
        last_use = esp_timer_get_time();
        return;
    }
    last_use = esp_timer_get_time();
    if (view.page == LOW_BATTERY) {
        if (k == BSP_BTN_OK && (msg->event == BSP_BTN_CLICK || msg->event == BSP_BTN_LONG || msg->event == BSP_BTN_DOUBLE)) {
            view.page = before_warning;
            view.low_battery = 0;
        }
        return;
    }
    if (msg->event == BSP_BTN_LONG && view.page == HOME) {
        notification_wake = false;
        preview_revealed = false;
        if (k == BSP_BTN_OK) { view.page = SETTINGS; view.setting = 0; view.save_failed = false; }
        else if (k == BSP_BTN_UP) { if (view.count) view.page = CLEAR; }
        else { view.tool = 0; view.page = TOOLBOX; }
        return;
    }
    if (msg->event == BSP_BTN_LONG && k == BSP_BTN_OK) {
        if (view.page == CONFIRM) view.page = PAIRING;
        else if (view.page == PAIRING || view.page == ABOUT) view.page = SETTINGS;
        else if (view.page == FINDER || view.page == CAMERA || view.page == MUSIC) view.page = TOOLBOX;
        else view.page = HOME;
        return;
    }
    if (view.page == MUSIC && msg->event == BSP_BTN_LONG) {
        const unsigned command = k == BSP_BTN_UP ? MEDIA_UP : MEDIA_DOWN;
        lock();
        const bool supported = media.ready && (media.commands & (1u << command));
        unlock();
        if (supported) glance_tools_command(command);
        return;
    }
    if (msg->event != BSP_BTN_CLICK && msg->event != BSP_BTN_DOUBLE) return;
    const int dir = k == BSP_BTN_DOWN ? 1 : -1;
    switch (view.page) {
    case HOME:
        if (reveal) notification_wake = false;
        selection(k == BSP_BTN_OK ? 0 : dir, reveal);
        break;
    case DETAIL:
        if (k != BSP_BTN_OK) *scroll += dir;
        break;
    case SETTINGS:
        if (k != BSP_BTN_OK) {
            view.setting = glance_setting_step(&config, view.setting, dir);
            view.save_failed = false;
        } else {
            if (view.setting == PAIR) view.page = PAIRING;
            else if (view.setting == OPEN_ABOUT) view.page = ABOUT;
            else {
                glance_settings_t next = config;
                if (glance_settings_advance(&next, view.setting)) {
                    // The button driver reports two quick taps as one double-click.
                    if (msg->event == BSP_BTN_DOUBLE) glance_settings_advance(&next, view.setting);
                    const bool changed_value = memcmp(&next, &config, sizeof(config)) != 0;
                    view.save_failed = changed_value && !save_settings(&next);
                    if (changed_value && !view.save_failed && config.sound &&
                        (view.setting == RINGTONE || view.setting == VOLUME))
                        play(config.ringtone);
                }
            }
        }
        break;
    case PAIRING:
        if (k == BSP_BTN_OK) view.page = CONFIRM;
        break;
    case CONFIRM:
        if (k == BSP_BTN_OK) { glance_ble_repair(); view.page = PAIRING; }
        break;
    case CLEAR:
        if (k == BSP_BTN_OK && msg->event == BSP_BTN_CLICK) { clear_inbox(); view.page = HOME; }
        break;
    case TOOLBOX:
        if (k == BSP_BTN_OK) {
            if (view.tool == 0) { glance_signal((glance_distance_t){0}); view.page = FINDER; }
            else view.page = view.tool == 1 ? CAMERA : MUSIC;
        } else view.tool = (view.tool + 3 + dir) % 3;
        break;
    case CAMERA:
        if (msg->event == BSP_BTN_CLICK && k == BSP_BTN_OK && view.shutter_ready) glance_tools_shutter();
        break;
    case MUSIC:
        if (msg->event != BSP_BTN_CLICK) break;
        lock();
        int command = k == BSP_BTN_OK ? glance_media_play_command(&media) : k == BSP_BTN_UP ? MEDIA_PREV : MEDIA_NEXT;
        const bool supported = media.ready && command >= 0 && (media.commands & (1u << command));
        unlock();
        if (supported) glance_tools_command(command);
        break;
    case FINDER: case LOW_BATTERY: case ABOUT: case INCOMING: case DISCONNECTED:
        break;
    }
}

static bool snapshot(void)
{
    view.settings = config;
    lock();
    view.now_s = uptime_s();
    view.link = link;
    view.bars = bars;
    view.distance = distance;
    view.media = media;
    view.shutter_ready = shutter_ready;
    view.call = live_call;
    view.call_muted = live_call.token && muted_token == live_call.token;
    view.call_sound_enabled = config.sound && live_call.audible;
    view.count = inbox.count;
    int idx = focus && !notification_wake ? glance_find(&inbox, focus_uid) : -1;
    if (idx < 0) {
        if (!notification_wake) {
            if (view.page == DETAIL) view.page = HOME;
            focus = false;
            preview_revealed = false;
        }
        idx = 0;
    }
    view.resume_on_key = notification_wake && view.page != HOME;
    view.home_preview = glance_home_preview(&config, notification_wake, preview_revealed);
    view.selected = idx;
    view.detail = idx < inbox.count ? inbox.items[idx] : (glance_notice_t){0};
    const bool show_disconnect = disconnect_alert.phase == GLANCE_LOSS_VISIBLE;
    unlock();
    return show_disconnect;
}

static TickType_t app_wait(int64_t battery_due)
{
    if (!dark) return pdMS_TO_TICKS(100);
    int64_t deadline = battery_due;
    lock();
    if (disconnect_alert.phase == GLANCE_LOSS_PENDING && !live_call.token && view.page != LOW_BATTERY &&
        disconnect_alert.deadline_us < deadline) deadline = disconnect_alert.deadline_us;
    unlock();
    const int64_t remaining = deadline - esp_timer_get_time();
    return remaining > 0 ? pdMS_TO_TICKS((remaining + 999) / 1000) : 0;
}

void app_main(void)
{
    app_task = xTaskGetCurrentTaskHandle();
    view.firmware_version = esp_app_get_description()->version;
    load_settings();
    inbox.limit = config.limit;
    model_lock = xSemaphoreCreateMutex();
    keys = xQueueCreate(12, sizeof(key_event_t));
    if (!model_lock || !keys || bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "Glance UI initialization failed");
        return;
    }
    if (bsp_lvgl_lock(-1)) { glance_ui_init(); bsp_lvgl_unlock(); }
    if (bsp_button_init(key_cb, NULL) != ESP_OK) ESP_LOGE(TAG, "Buttons unavailable");
    const bool has_battery = bsp_battery_init() == ESP_OK;
    if (has_battery) view.battery = bsp_battery_soc();
    glance_ble_battery(view.battery);
    if (!nvs_ready || glance_ble_start() != ESP_OK) glance_link(GLANCE_BT_ERROR, 0, true);
    const esp_pm_config_t power = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
                                   .min_freq_mhz = 40, .light_sleep_enable = true};
    if (esp_pm_configure(&power) != ESP_OK) ESP_LOGW(TAG, "Automatic light sleep unavailable");
    light(true, false);
    unsigned rev = 0, alarm = 0, seen_arrivals = 0;
    int64_t battery_due = esp_timer_get_time();
    int64_t tone_at = -3000000, ring_due = 0;
    bool was_dark_before_call = false;
    bool dirty = true, restore_backlight = true;
    while (true) {
        key_event_t msg;
        int scroll = 0;
        if (uxQueueMessagesWaiting(keys) == 0) ulTaskNotifyTake(pdTRUE, app_wait(battery_due));
        if (xQueueReceive(keys, &msg, 0) == pdPASS) {
            bool was_dark = dark;
            act(&msg, &scroll);
            dirty = true;
            if (was_dark && !dark) restore_backlight = true;
        }
        int64_t now = esp_timer_get_time();
        lock();
        in_finder = view.page == FINDER || (view.page == LOW_BATTERY && before_warning == FINDER);
        if (in_finder) cancel_disconnect();
        unsigned new_rev = revision, new_alarm = alerts;
        bool has_notice = inbox.count != 0;
        const uint32_t call_token = live_call.token;
        if (seen_arrivals != arrivals) {
            seen_arrivals = arrivals;
            if (!dark && view.page == HOME && !call_token) {
                int idx = glance_find(&inbox, latest_arrival_uid);
                if (idx >= 0 && inbox.items[idx].received_s) {
                    focus_uid = latest_arrival_uid;
                    focus = true;
                    preview_revealed = false;
                    dirty = true;
                }
            }
        }
        const bool ringing = call_token && config.sound && live_call.audible && muted_token != call_token &&
            live_call.action != CALL_SENT;
        atomic_store(&ring_allowed, ringing);
        unlock();
        if (ring_token != call_token) {
            if (!ring_token && call_token) was_dark_before_call = dark;
            if (call_token) {
                if (dark) restore_backlight = true;
                light(true, notification_wake);
                ring_due = 0;
            } else if (was_dark_before_call && view.page != LOW_BATTERY) light(false, false);
            else last_use = now;
            ring_token = call_token;
            dirty = true;
        }
        if (ringing && now >= ring_due) {
            play(CALL_TONE);
            ring_due = now + 2400000;
        }
        if (new_rev != rev) { rev = new_rev; dirty = true; }
        if (alarm != new_alarm) {
            alarm = new_alarm;
            if (has_notice && !call_token && config.sound && view.page != LOW_BATTERY && now - tone_at >= 1500000) {
                play(config.ringtone);
                tone_at = now;
            }
            if (has_notice && dark && config.wake) {
                if (view.page == HOME) focus = false;
                light(true, true);
                dirty = restore_backlight = true;
            }
        }
        if (now >= battery_due) {
            int battery = has_battery ? bsp_battery_soc() : -1;
            dirty |= battery != view.battery;
            view.battery = battery;
            glance_ble_battery(battery);
            uint8_t warning = glance_battery_warning(&battery_latched, battery);
            if (warning) {
                if (view.page != LOW_BATTERY) before_warning = view.page;
                view.low_battery = warning;
                view.page = LOW_BATTERY;
                if (dark) restore_backlight = true;
                light(true, false);
                if (!call_token && config.sound) play(LOW_TONE);
                dirty = true;
            }
            battery_due = now + 30000000;
        }
        lock();
        const bool show_disconnect = glance_disconnect_present(&disconnect_alert,
            !live_call.token && view.page != LOW_BATTERY, esp_timer_get_time());
        const bool sound_disconnect = show_disconnect && glance_disconnect_sound_enabled(&config);
        if (show_disconnect) atomic_store(&disconnect_sound_allowed, sound_disconnect);
        unlock();
        if (show_disconnect) {
            if (dark) restore_backlight = true;
            light(true, false);
            if (sound_disconnect) play(GLANCE_TONE_DISCONNECT);
            dirty = true;
        }
        if (!dark && !call_token && (view.page == HOME || view.page == DETAIL) && view.detail.received_s) {
            const uint32_t received = view.detail.received_s;
            dirty |= (uptime_s() - received) / 60 != (view.now_s - received) / 60;
        }
        const bool finder = view.page == FINDER && !notification_wake;
        uint8_t timeout = config.timeout;
        if (finder && timeout && timeout < 60) timeout = 60;
        const uint8_t screen_level = glance_screen_level(&config, call_token ? 0 : timeout, esp_timer_get_time() - last_use);
        if (!dark && !screen_level) light(false, false);
        glance_ble_find_phone(finder && !dark && !call_token);
        const unsigned tool = dark || notification_wake || call_token ? TOOLS_OFF :
            view.page == CAMERA ? TOOLS_CAMERA : view.page == MUSIC ? TOOLS_MUSIC : TOOLS_OFF;
        glance_tools_enable(tool);
        if (!dark && (dirty || scroll || restore_backlight) && bsp_lvgl_lock(50)) {
            if (dirty) {
                const bool show_disconnect = snapshot();
                const enum glance_page page = view.page;
                if (view.call.token) view.page = INCOMING;
                else if (show_disconnect && page != LOW_BATTERY) view.page = DISCONNECTED;
                else if (view.resume_on_key && view.page != LOW_BATTERY) view.page = HOME;
                glance_ui_draw(&view);
                shown_call = view.call.token;
                shown_disconnect = view.page == DISCONNECTED;
                view.page = page;
            }
            if (scroll) glance_ui_scroll(scroll);
            if (restore_backlight) {
                lv_obj_invalidate(lv_screen_active());
                lv_refr_now(NULL);
                restore_backlight = false;
            }
            bsp_lvgl_unlock();
            dirty = false;
        }
        if (!dark && !restore_backlight) set_backlight(screen_level);
    }
}
