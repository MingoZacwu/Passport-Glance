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
#include "esp_random.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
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
#define CALL_REPEAT_US 2650000
extern const uint8_t afterglow_start[] asm("_binary_glance_afterglow_pcm_start");
extern const uint8_t afterglow_end[] asm("_binary_glance_afterglow_pcm_end");
static glance_settings_t config;
static glance_rules_t rules, rule_write; // Only app_task edits the staging copy; BLE reads committed rules under model_lock.
static glance_inbox_t inbox;
static SemaphoreHandle_t model_lock;
static QueueHandle_t keys;
static TaskHandle_t audio_task, app_task;
static bool display_paused;
static glance_link_t link = GLANCE_PAIR;
static unsigned bars, revision, alerts, arrivals;
static uint32_t latest_arrival_uid, latest_alert_uid, alert_session, inbox_session;
static uint32_t wake_notice_uid, wake_notice_session, shown_notice_uid, shown_notice_session;
static bool shown_locked_notice;
static glance_locked_access_t locked_access;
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
static bool nvs_ready, phone_connected;
static glance_wake_check_t wake_check; // Shared by app and NimBLE tasks under model_lock.
static uint32_t wake_serial;
static glance_lock_record_t password = {.version = GLANCE_LOCK_VERSION};
static bool password_unavailable, security_redraw;
static glance_pin_t pin;
static glance_pin_key_t pin_keys[BSP_BTN_COUNT];
static int64_t retry_until;
static uint8_t new_code;
_Static_assert(BSP_BTN_UP == 0 && BSP_BTN_DOWN == 1 && BSP_BTN_OK == 2, "PIN key ordering changed");

typedef struct { bsp_btn_t key; bsp_btn_ev_t event; int64_t at_us; } key_event_t;
static glance_view_t view = {.battery = -1, .rules = &rules};
static glance_app_rule_t rule_target; // Captured from the rendered notification or the management list.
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
    phone_connected = connected;
    if (!connected && wake_check.token) {
        glance_wake_check_lost(&wake_check);
        glance_ble_wake_check(0);
        changed();
    }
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
        ++inbox_session;
        memset(inbox.items, 0, sizeof(inbox.items));
        inbox.count = 0;
    }
    if (link != state || signal != bars || new_session) changed();
    link = state;
    bars = signal;
    unlock();
}

void glance_phone_sample(uint32_t token, int rssi, int64_t now_us)
{
    lock();
    if (wake_check.token == token && wake_check.result == GLANCE_CHECK_WAIT) {
        glance_wake_check_sample(&wake_check, token, rssi, now_us);
        if (glance_wake_check_result(&wake_check, now_us) != GLANCE_CHECK_WAIT) {
            glance_ble_wake_check(0);
            changed();
        }
    }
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

bool glance_needs_attributes(uint8_t category)
{
    lock();
    const bool needed = glance_rule_needs_attributes(&rules, category);
    unlock();
    return needed;
}

bool glance_has_app_rules(void)
{
    lock();
    const bool has_rules = rules.count != 0;
    unlock();
    return has_rules;
}

bool glance_blocks_app(uint8_t category, const char *app)
{
    lock();
    const bool blocked = !glance_notice_policy(&rules, category, app, 0, false).collect;
    unlock();
    return blocked;
}

bool glance_notice_received(glance_notice_t *notice, bool added, uint8_t flags, bool existing)
{
    lock();
    const int i = glance_find(&inbox, notice->uid);
    if (i < 0 && !added) { unlock(); return false; }
    const glance_notice_policy_t policy = glance_notice_policy(&rules, notice->category, notice->app, flags, existing);
    if (!policy.collect) {
        if (i >= 0) { glance_remove(&inbox, notice->uid); changed(); }
        unlock();
        return false;
    }
    if (i >= 0) {
        notice->received_s = inbox.items[i].received_s;
        notice->unread = inbox.items[i].unread;
    } else {
        notice->received_s = existing ? 0 : uptime_s();
        notice->unread = !existing;
        if (!existing) {
            latest_arrival_uid = notice->uid;
            ++arrivals;
        }
        // When iOS omits the App ID, an App exception cannot be ruled out.
        if (policy.alert && (notice->app[0] || !rules.count)) {
            latest_alert_uid = notice->uid;
            alert_session = inbox_session;
            ++alerts;
        }
    }
    notice->rule_silent = policy.rule_silent;
    glance_upsert(&inbox, notice);
    changed();
    unlock();
    return true;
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
        password_unavailable = true;
        ESP_LOGW(TAG, "NVS unavailable; BLE not started");
        return;
    }
    nvs_handle_t h;
    const esp_err_t opened = nvs_open("passport_glance", NVS_READONLY, &h);
    if (opened == ESP_OK) {
        const size_t v2_size = offsetof(glance_settings_t, disconnect_alert);
        if (!read_settings(h, "prefs_v3", sizeof(config), sizeof(config)) &&
            !read_settings(h, "prefs_v2", v2_size, v2_size))
            read_settings(h, "prefs_v1", 5, 6);
        size_t len = sizeof(rules);
        if (nvs_get_blob(h, "rules_v1", &rules, &len) != ESP_OK || !glance_rules_valid(&rules, len))
            rules = (glance_rules_t){0};
        uint8_t saved[sizeof(password)];
        len = sizeof(saved);
        const esp_err_t err = nvs_get_blob(h, "lock_v1", saved, &len);
        if (err != ESP_ERR_NVS_NOT_FOUND &&
            (err != ESP_OK || !glance_lock_record_decode(&password, saved, len))) password_unavailable = true;
        nvs_close(h);
    } else if (opened != ESP_ERR_NVS_NOT_FOUND) password_unavailable = true;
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

static bool save_rules(void)
{
    const size_t len = glance_rules_size(&rule_write);
    if (len == glance_rules_size(&rules) && !memcmp(&rules, &rule_write, len)) return true;
    nvs_handle_t h;
    if (!nvs_ready || nvs_open("passport_glance", NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_blob(h, "rules_v1", &rule_write, len) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) {
        lock();
        rules = rule_write;
        unlock();
    }
    return ok;
}

static bool save_password(const glance_lock_record_t *next)
{
    nvs_handle_t h;
    if (password_unavailable || !nvs_ready || nvs_open("passport_glance", NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_blob(h, "lock_v1", next, sizeof(*next)) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) password = *next;
    return ok;
}

static bool pin_digest(uint8_t code, const uint8_t *salt, uint8_t *digest)
{
    uint8_t input[GLANCE_LOCK_SALT_SIZE + 1];
    memcpy(input, salt, GLANCE_LOCK_SALT_SIZE);
    input[GLANCE_LOCK_SALT_SIZE] = code;
    const bool ok = mbedtls_sha256(input, sizeof(input), digest, 0) == 0;
    mbedtls_platform_zeroize(input, sizeof(input));
    return ok;
}

static void key_cb(bsp_btn_t key, bsp_btn_ev_t event, void *user)
{
    const key_event_t msg = {key, event, esp_timer_get_time()};
    if (xQueueSend(keys, &msg, 0) == pdPASS) xTaskNotifyGive(app_task);
}

static void tone(void *user)
{
    bool initialized = false, paused = false;
    int applied_volume = -1;
    int16_t buf[GLANCE_TONE_BLOCK];
    static const struct { uint16_t hz, frames; } low_alarm[] = {
        {760, 1760}, {0, 640}, {510, 2560},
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
        if (request == CALL_TONE) {
            const size_t length = (uintptr_t)afterglow_end - (uintptr_t)afterglow_start;
            for (size_t pos = 0; pos < length && atomic_load(&ring_allowed);) {
                const size_t bytes = length - pos < sizeof(buf) ? length - pos : sizeof(buf);
                memcpy(buf, afterglow_start + pos, bytes);
                if (bsp_audio_write(buf, bytes) != ESP_OK) break;
                pos += bytes;
            }
        } else if (request < LOW_TONE) {
            for (unsigned pos = 0;;) {
                if (request == GLANCE_TONE_DISCONNECT && !atomic_load(&disconnect_sound_allowed)) break;
                const size_t n = glance_chime_render(request, pos, buf, GLANCE_TONE_BLOCK);
                if (!n || bsp_audio_write(buf, n * sizeof(*buf)) != ESP_OK) break;
                pos += n;
            }
        } else {
            bool ok = true;
            for (unsigned note = 0; ok && note < sizeof(low_alarm) / sizeof(low_alarm[0]); ++note) {
                const unsigned total = low_alarm[note].frames, hz = low_alarm[note].hz;
                unsigned phase = 0;
                for (unsigned pos = 0; ok && pos < total; pos += GLANCE_TONE_BLOCK) {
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

static void clear_pin(void)
{
    pin = (glance_pin_t){0};
    memset(pin_keys, 0, sizeof(pin_keys));
    new_code = 0;
    view.pin_flow = GLANCE_PIN_IDLE;
}

static void lock_screen(void)
{
    view.guard = GLANCE_GUARD_LOCKED;
    view.security_message = password_unavailable ? GLANCE_SECURITY_UNAVAILABLE : GLANCE_SECURITY_OK;
    view.page = HOME;
    view.low_battery = 0;
    focus = preview_revealed = notification_wake = false;
    locked_access = (glance_locked_access_t){0};
    clear_pin();
    for (unsigned i = 0; i < BSP_BTN_COUNT; ++i) gestures[i] = (glance_key_gesture_t){.consume = true};
    // Flush the protected frame promptly without power-cycling the backlight on a lit screen.
    security_redraw = true;
    glance_ble_find_phone(false);
    glance_tools_enable(TOOLS_OFF);
}

static void lock_after_wake(void)
{
    const bool preview = notification_wake;
    lock_screen();
    if (preview) glance_locked_preview(&locked_access, wake_notice_uid, wake_notice_session);
}

static void light(bool on, bool from_notification)
{
    const bool waking = dark && on;
    dark = !on;
    if (!on || waking || view.guard != GLANCE_GUARD_CHECKING) notification_wake = on && from_notification;
    if (on) last_use = esp_timer_get_time();
    if (waking && view.guard == GLANCE_GUARD_LOCKED) {
        locked_access = (glance_locked_access_t){0};
        if (from_notification) glance_locked_preview(&locked_access, wake_notice_uid, wake_notice_session);
    }
    if (waking && view.guard == GLANCE_GUARD_OPEN && password.automatic) {
        view.page = HOME;
        view.low_battery = 0;
        focus = preview_revealed = false;
        lock();
        if (phone_connected && glance_ble_has_bond()) {
            if (++wake_serial == 0) ++wake_serial;
            glance_wake_check_start(&wake_check, wake_serial, last_use, password.range);
            view.guard = GLANCE_GUARD_CHECKING;
            glance_ble_wake_check(wake_serial);
        } else lock_after_wake();
        unlock();
    }
    glance_ble_screen_visible(on);
    // Keep the panel and BLE connection initialized. Stop the render tick
    // only after the backlight is off, and render before relighting it.
    if (!on) {
        preview_revealed = false;
        set_backlight(0);
        if (view.page == SECURITY_PIN) view.page = SECURITY;
        clear_pin();
        memset(gestures, 0, sizeof(gestures));
        if (view.guard == GLANCE_GUARD_CHECKING) {
            lock();
            wake_check = (glance_wake_check_t){0};
            glance_ble_wake_check(0);
            unlock();
            view.guard = GLANCE_GUARD_OPEN; // No protected frame can be visible while dark.
        }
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

static bool update_guard(int64_t now)
{
    if (view.guard != GLANCE_GUARD_CHECKING) return false;
    lock();
    const glance_check_result_t result = glance_wake_check_result(&wake_check, now);
    if (result != GLANCE_CHECK_WAIT) {
        wake_check = (glance_wake_check_t){0};
        glance_ble_wake_check(0);
    }
    unlock();
    if (result == GLANCE_CHECK_DENIED) lock_after_wake();
    else if (result == GLANCE_CHECK_NEAR) view.guard = GLANCE_GUARD_OPEN;
    return result != GLANCE_CHECK_WAIT;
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

static void open_context_rules(void)
{
    if (!view.count) return;
    view.rule_category = glance_category(view.detail.category);
    memcpy(rule_target.app, view.detail.app, sizeof(rule_target.app));
    memcpy(rule_target.name, view.detail.name, sizeof(rule_target.name));
    view.rule_app = &rule_target;
    const int i = glance_rule_find(&rules, rule_target.app);
    view.app_draft = i >= 0 ? rules.apps[i].rule : RULE_DEFAULT;
    view.category_draft = rules.category[view.rule_category];
    view.rule_row = !rule_target.app[0];
    view.rule_error = 0;
    view.page = RULE_CONTEXT;
}

static void save_context_rules(void)
{
    rule_write = rules;
    const int i = glance_rule_find(&rules, rule_target.app);
    const glance_rule_t saved = i >= 0 ? rules.apps[i].rule : RULE_DEFAULT;
    if (saved != view.app_draft &&
        !glance_rule_set(&rule_write, rule_target.app, rule_target.name, view.app_draft)) {
        view.rule_error = 2;
        return;
    }
    rule_write.category[view.rule_category] = view.category_draft;
    view.rule_error = !save_rules();
    if (!view.rule_error) view.page = DETAIL;
}

static void rules_key(bsp_btn_t key, int dir)
{
    const bool ok = key == BSP_BTN_OK;
    view.rule_error = 0;
    switch (view.page) {
    case RULES:
        if (!ok) view.rule_row = (view.rule_row + 3 + dir) % 3;
        else if (view.rule_row == 2) {
            rule_write = rules;
            rule_write.important_only ^= 1;
            view.rule_error = !save_rules();
        } else {
            view.page = view.rule_row == 0 ? RULE_CATEGORIES : RULE_APPS;
            view.rule_row = view.page == RULE_CATEGORIES ? 1 : 0;
        }
        break;
    case RULE_CONTEXT:
        if (!ok) {
            if (rule_target.app[0]) view.rule_row ^= 1;
        } else if (view.rule_row) {
            view.category_draft = (view.category_draft + 1) % RULE_COUNT;
        } else if (rule_target.app[0]) {
            const uint8_t next = (view.app_draft + 1) % RULE_COUNT;
            if (next != RULE_DEFAULT && rules.count == GLANCE_APP_RULE_MAX &&
                glance_rule_find(&rules, rule_target.app) < 0) view.rule_error = 2;
            else view.app_draft = next;
        }
        break;
    case RULE_CATEGORIES:
        if (!ok) view.rule_row = 1 + (view.rule_row - 1 + GLANCE_CATEGORY_COUNT - 1 + dir) % (GLANCE_CATEGORY_COUNT - 1);
        else {
            // Incoming calls (row zero) keep the independent live-call flow; Other is last.
            const uint8_t category = (view.rule_row + 1) % GLANCE_CATEGORY_COUNT;
            rule_write = rules;
            rule_write.category[category] = (rules.category[category] + 1) % RULE_COUNT;
            view.rule_error = !save_rules();
        }
        break;
    case RULE_APPS:
        if (!rules.count) break;
        if (!ok) view.rule_row = (view.rule_row + rules.count + dir) % rules.count;
        else {
            rule_target = rules.apps[view.rule_row];
            view.rule_app = &rule_target;
            view.app_draft = rule_target.rule;
            view.page = RULE_APP_EDIT;
        }
        break;
    case RULE_APP_EDIT:
        if (!ok) view.app_draft = (view.app_draft + RULE_COUNT + dir) % RULE_COUNT;
        else {
            rule_write = rules;
            view.rule_error = !glance_rule_set(&rule_write, rule_target.app, NULL, view.app_draft) || !save_rules();
            if (!view.rule_error) {
                if (!rules.count) view.rule_row = 0;
                else if (view.rule_row >= rules.count) view.rule_row = rules.count - 1;
                view.page = RULE_APPS;
            }
        }
        break;
    default: break;
    }
}

static void start_pin(glance_pin_flow_t flow)
{
    clear_pin();
    view.pin_flow = flow;
    view.page = SECURITY_PIN;
    view.security_message = GLANCE_SECURITY_OK;
}

static void leave_pin(glance_security_message_t message)
{
    clear_pin();
    view.page = SECURITY;
    view.security_message = message;
}

static bool verify_pin(uint8_t code)
{
    uint8_t digest[GLANCE_LOCK_DIGEST_SIZE];
    const bool match = pin_digest(code, password.salt, digest) &&
        mbedtls_ct_memcmp(digest, password.digest, sizeof(digest)) == 0;
    mbedtls_platform_zeroize(digest, sizeof(digest));
    glance_lock_record_t next = password;
    next.failures = match ? 0 : glance_lock_next_failure(password.failures);
    if (next.failures != password.failures && !save_password(&next)) {
        // Do not allow unlimited guesses when persistent rate limiting cannot be updated.
        password_unavailable = true;
        lock_screen();
        return false;
    }
    if (!match) {
        retry_until = esp_timer_get_time() + 1000000LL * glance_lock_delay_s(password.failures);
        view.security_message = GLANCE_SECURITY_WRONG;
    } else retry_until = 0;
    return match;
}

static void accept_pin(uint8_t code)
{
    if (view.guard == GLANCE_GUARD_LOCKED) {
        if (verify_pin(code)) {
            view.guard = GLANCE_GUARD_OPEN;
            view.security_message = GLANCE_SECURITY_OK;
            view.security_row = 0;
            view.page = HOME;
            notification_wake = false;
            lock();
            const int idx = glance_find(&inbox, locked_access.uid);
            if (glance_locked_detail(&locked_access, inbox_session, idx >= 0)) {
                focus = true;
                focus_uid = locked_access.uid;
                inbox.items[idx].unread = false;
                view.page = DETAIL;
            }
            unlock();
            locked_access = (glance_locked_access_t){0};
            clear_pin();
        }
        return;
    }
    switch (view.pin_flow) {
    case GLANCE_PIN_NEW:
        new_code = code;
        view.pin_flow = GLANCE_PIN_CONFIRM;
        break;
    case GLANCE_PIN_CONFIRM:
        if (code != new_code) {
            clear_pin();
            view.pin_flow = GLANCE_PIN_NEW;
            view.security_message = GLANCE_SECURITY_MISMATCH;
        } else {
            glance_lock_record_t next = {.version = GLANCE_LOCK_VERSION, .enabled = 1,
                                         .automatic = password.automatic, .range = password.range};
            esp_fill_random(next.salt, sizeof(next.salt));
            const bool ok = pin_digest(code, next.salt, next.digest) && save_password(&next);
            leave_pin(ok ? GLANCE_SECURITY_OK : GLANCE_SECURITY_SAVE);
        }
        break;
    case GLANCE_PIN_CHANGE:
        if (verify_pin(code)) start_pin(GLANCE_PIN_NEW);
        break;
    case GLANCE_PIN_OFF:
        if (verify_pin(code)) start_pin(GLANCE_PIN_OFF_CONFIRM);
        break;
    default: break;
    }
}

static void security_cancel(bool locked)
{
    view.security_message = GLANCE_SECURITY_OK;
    if (locked) clear_pin();
    else leave_pin(GLANCE_SECURITY_OK);
}

static void security_input(const key_event_t *msg)
{
    const bsp_btn_t key = msg->key;
    const int64_t now = esp_timer_get_time();
    const bool locked = view.guard == GLANCE_GUARD_LOCKED;
    if (msg->event == BSP_BTN_PRESS) {
        gestures[key] = (glance_key_gesture_t){.consume = true};
        pin_keys[key] = (glance_pin_key_t){.pressed_us = msg->at_us,
            .armed = !password_unavailable && (!locked || msg->at_us >= retry_until)};
        last_use = now;
        return;
    }
    if (msg->event == BSP_BTN_LONG) {
        if (glance_pin_hold(&pin_keys[key])) {
            last_use = now;
            if (key == BSP_BTN_OK) security_cancel(locked);
        }
        return;
    }
    // Count physical releases in order; no click classification is needed.
    if (msg->event != BSP_BTN_RELEASE) return;
    const int64_t started = pin_keys[key].pressed_us;
    const glance_pin_tap_t tap = glance_pin_release(&pin_keys[key], msg->at_us, BSP_BTN_LONG_PRESS_MS * 1000LL);
    if (tap == GLANCE_TAP_NONE || password_unavailable) return;
    last_use = now;
    if (tap == GLANCE_TAP_LONG) {
        // Some rapid multi-press gestures have no BSP long event; never count them as PIN taps.
        if (key == BSP_BTN_OK) security_cancel(locked);
        return;
    }
    if (started < retry_until) return;
    view.security_message = GLANCE_SECURITY_OK;
    if (!locked && view.pin_flow == GLANCE_PIN_OFF_CONFIRM) {
        if (key == BSP_BTN_OK) {
            const glance_lock_record_t next = {.version = GLANCE_LOCK_VERSION};
            if (save_password(&next)) {
                view.security_row = 0;
                leave_pin(GLANCE_SECURITY_OK);
            } else leave_pin(GLANCE_SECURITY_SAVE);
        }
        return;
    }
    uint8_t code;
    if (glance_pin_push(&pin, key, &code)) accept_pin(code);
}

static void security_menu(bsp_btn_t key, int direction)
{
    view.security_message = GLANCE_SECURITY_OK;
    if (key != BSP_BTN_OK) {
        if (password.enabled) {
            do view.security_row = (view.security_row + SECURITY_ROW_COUNT + direction) % SECURITY_ROW_COUNT;
            while (!password.automatic && view.security_row == SECURITY_RANGE);
        }
        return;
    }
    if (!password.enabled) { start_pin(GLANCE_PIN_NEW); return; }
    switch (view.security_row) {
    case SECURITY_SET_OR_AUTO: {
        glance_lock_record_t next = password;
        if (!next.automatic && !glance_ble_has_bond()) { view.security_message = GLANCE_SECURITY_PAIR; break; }
        next.automatic ^= 1;
        if (!save_password(&next)) view.security_message = GLANCE_SECURITY_SAVE;
        break;
    }
    case SECURITY_RANGE: {
        glance_lock_record_t next = password;
        next.range = glance_lock_next_range(password.range);
        if (!save_password(&next)) view.security_message = GLANCE_SECURITY_SAVE;
        break;
    }
    case SECURITY_LOCK_NOW: lock_screen(); break;
    case SECURITY_CHANGE: start_pin(GLANCE_PIN_CHANGE); break;
    case SECURITY_OFF: start_pin(GLANCE_PIN_OFF); break;
    default: break;
    }
}

static void advance_preference(enum glance_setting item)
{
    glance_settings_t next = config;
    if (!glance_settings_advance(&next, item)) return;
    const bool changed_value = memcmp(&next, &config, sizeof(config)) != 0;
    view.save_failed = changed_value && !save_settings(&next);
    if (changed_value && !view.save_failed && config.sound && (item == RINGTONE || item == VOLUME))
        play(config.ringtone);
}

static void quick_key(bsp_btn_t key, int direction)
{
    if (key != BSP_BTN_OK) {
        view.quick_item = glance_quick_step(&config, password.enabled, view.quick_item, direction);
        view.save_failed = false;
    } else if (glance_quick_enabled(&config, password.enabled, view.quick_item)) {
        if (view.quick_item == QUICK_LOCK) lock_screen();
        else if (view.quick_item == QUICK_SETTINGS) {
            view.page = SETTINGS;
            view.setting = SOUND;
            view.save_failed = false;
        } else advance_preference(glance_quick_setting(view.quick_item));
    }
}

static bool entering_pin(void)
{
    return (view.guard == GLANCE_GUARD_LOCKED && locked_access.page != GLANCE_LOCK_PREVIEW) || view.page == SECURITY_PIN;
}

static void act(const key_event_t *msg, int *scroll)
{
    const bsp_btn_t k = msg->key;
    const bool press = msg->event == BSP_BTN_PRESS;
    const bool hold = msg->event == BSP_BTN_LONG;
    if (!press && !hold && msg->event != BSP_BTN_RELEASE) return;
    if (press && dark) {
        gestures[k] = (glance_key_gesture_t){.consume = true};
        pin_keys[k].armed = false;
        light(true, false);
        return;
    }
    lock();
    const uint32_t active_token = live_call.token;
    const bool decline = glance_call_can_decline(&live_call, shown_call);
    unlock();
    if (dark) return;
    const bool call_overlay = active_token || shown_call;
    if (!call_overlay && view.guard == GLANCE_GUARD_CHECKING) return;
    if (!call_overlay && entering_pin()) {
        security_input(msg);
        return;
    }
    const glance_key_route_t route = glance_key_route(&gestures[k], press, false,
        !call_overlay && notification_wake && view.page != HOME, active_token, shown_call,
        view.guard == GLANCE_GUARD_OPEN && shown_disconnect);
    if (route == GLANCE_KEY_IGNORE) return;
    if (route == GLANCE_KEY_CALL) {
        if (k == BSP_BTN_OK && !press && !hold) {
            muted_token = active_token;
            atomic_store(&ring_allowed, false);
        } else if (k == BSP_BTN_DOWN && hold && decline) {
            glance_ble_decline(active_token);
        }
        return;
    }
    if (view.guard == GLANCE_GUARD_LOCKED) {
        if (press) last_use = esp_timer_get_time();
        else if (!hold && k == BSP_BTN_OK && shown_locked_notice &&
                 glance_locked_request_notice(&locked_access, shown_notice_uid, shown_notice_session)) {
            clear_pin();
            last_use = esp_timer_get_time();
        }
        return;
    }
    if (route == GLANCE_KEY_DISCONNECT) {
        last_use = esp_timer_get_time();
        if (k == BSP_BTN_OK && !press) {
            lock();
            if (disconnect_alert.phase == GLANCE_LOSS_VISIBLE) cancel_disconnect();
            unlock();
        }
        return;
    }
    const bool reveal = view.page == HOME && k == BSP_BTN_OK &&
        glance_home_preview(&config, notification_wake, false) == GLANCE_PREVIEW_PRIVATE;
    if (press) {
        // Keep the preview hidden until an accepted short tap is released.
        if (!reveal) notification_wake = false;
        last_use = esp_timer_get_time();
        return;
    }
    last_use = esp_timer_get_time();
    if (view.page == LOW_BATTERY) {
        if (k == BSP_BTN_OK) {
            view.page = before_warning;
            view.low_battery = 0;
        }
        return;
    }
    if (hold && view.page == HOME) {
        notification_wake = false;
        preview_revealed = false;
        if (k == BSP_BTN_OK) {
            view.page = QUICK_CONTROLS;
            view.quick_item = QUICK_MUTE;
            view.save_failed = false;
        } else if (k == BSP_BTN_UP) { if (view.count) view.page = CLEAR; }
        else { view.tool = TOOLBOX_FIND_PHONE; view.page = TOOLBOX; }
        return;
    }
    if (hold && k == BSP_BTN_DOWN && view.page == DETAIL) {
        open_context_rules();
        return;
    }
    if (hold && k == BSP_BTN_OK) {
        if (view.page == RULE_CONTEXT) save_context_rules();
        else if (view.page == RULE_APP_EDIT) { view.page = RULE_APPS; view.rule_error = 0; }
        else if (view.page == RULE_APPS || view.page == RULE_CATEGORIES) {
            view.rule_row = view.page == RULE_APPS;
            view.page = RULES;
            view.rule_error = 0;
        } else if (view.page == RULES || view.page == SECURITY) view.page = SETTINGS;
        else if (view.page == CONFIRM) view.page = PAIRING;
        else if (view.page == PAIRING || view.page == ABOUT) view.page = SETTINGS;
        else if (view.page == SETTINGS) {
            view.page = QUICK_CONTROLS;
            view.quick_item = QUICK_SETTINGS;
            view.save_failed = false;
        } else if (view.page == FINDER || view.page == CAMERA || view.page == MUSIC) view.page = TOOLBOX;
        else view.page = HOME;
        return;
    }
    if (view.page == MUSIC && hold) {
        const unsigned command = k == BSP_BTN_UP ? MEDIA_UP : MEDIA_DOWN;
        lock();
        const bool supported = media.ready && (media.commands & (1u << command));
        unlock();
        if (supported) glance_tools_command(command);
        return;
    }
    if (hold) return;
    const int dir = k == BSP_BTN_DOWN ? 1 : -1;
    switch (view.page) {
    case HOME:
        if (reveal) notification_wake = false;
        selection(k == BSP_BTN_OK ? 0 : dir, reveal);
        break;
    case DETAIL:
        if (k != BSP_BTN_OK) *scroll += dir;
        break;
    case QUICK_CONTROLS:
        quick_key(k, dir);
        break;
    case SETTINGS:
        if (k != BSP_BTN_OK) {
            view.setting = glance_setting_step(&config, view.setting, dir);
            view.save_failed = false;
        } else {
            if (view.setting == OPEN_RULES) { view.page = RULES; view.rule_row = 0; view.rule_error = 0; }
            else if (view.setting == OPEN_SECURITY) {
                view.page = SECURITY;
                view.security_row = 0;
                view.security_message = GLANCE_SECURITY_OK;
            } else if (view.setting == PAIR) view.page = PAIRING;
            else if (view.setting == OPEN_ABOUT) view.page = ABOUT;
            else advance_preference(view.setting);
        }
        break;
    case PAIRING:
        if (k == BSP_BTN_OK) view.page = CONFIRM;
        break;
    case CONFIRM:
        if (k == BSP_BTN_OK) { glance_ble_repair(); view.page = PAIRING; }
        break;
    case CLEAR:
        if (k == BSP_BTN_OK) { clear_inbox(); view.page = HOME; }
        break;
    case SECURITY:
        security_menu(k, dir);
        break;
    case TOOLBOX:
        if (k == BSP_BTN_OK) {
            if (view.tool == TOOLBOX_FIND_PHONE) { glance_signal((glance_distance_t){0}); view.page = FINDER; }
            else view.page = view.tool == TOOLBOX_CAMERA ? CAMERA : MUSIC;
        } else view.tool = (view.tool + TOOLBOX_ITEM_COUNT + dir) % TOOLBOX_ITEM_COUNT;
        break;
    case CAMERA:
        if (k == BSP_BTN_OK && view.shutter_ready) glance_tools_shutter();
        break;
    case MUSIC:
        lock();
        int command = k == BSP_BTN_OK ? glance_media_play_command(&media) : k == BSP_BTN_UP ? MEDIA_PREV : MEDIA_NEXT;
        const bool supported = media.ready && command >= 0 && (media.commands & (1u << command));
        unlock();
        if (supported) glance_tools_command(command);
        break;
    case RULES: case RULE_CONTEXT: case RULE_CATEGORIES: case RULE_APPS: case RULE_APP_EDIT:
        rules_key(k, dir);
        break;
    case FINDER: case LOW_BATTERY: case ABOUT: case INCOMING: case DISCONNECTED: case SECURITY_PIN:
    case LOCKED_NOTICE: case UNLOCK:
        break;
    }
}

static bool snapshot(void)
{
    view.settings = config;
    view.password_enabled = password.enabled;
    view.automatic_lock = password.automatic;
    view.lock_range = password.range;
    view.pin_count = pin.count;
    lock();
    view.now_s = uptime_s();
    view.link = link;
    view.bars = bars;
    view.call = live_call;
    view.call_muted = live_call.token && muted_token == live_call.token;
    view.call_sound_enabled = config.sound && live_call.audible;
    if (view.guard != GLANCE_GUARD_OPEN) {
        // Only the selected, visible notification's app metadata can cross the lock boundary.
        view.resume_on_key = false;
        view.count = view.selected = 0;
        view.detail = (glance_notice_t){0};
        view.media = (glance_media_t){0};
        if (view.guard == GLANCE_GUARD_LOCKED && locked_access.page == GLANCE_LOCK_PREVIEW) {
            const int idx = locked_access.session == inbox_session ? glance_find(&inbox, locked_access.uid) : -1;
            if (idx < 0) locked_access = (glance_locked_access_t){0};
            else {
                const glance_notice_t *n = &inbox.items[idx];
                view.count = 1;
                view.detail.uid = n->uid;
                view.detail.category = n->category;
                memcpy(view.detail.app, n->app, sizeof(n->app));
                memcpy(view.detail.name, n->name, sizeof(n->name));
            }
        }
        unlock();
        return false;
    }
    view.distance = distance;
    view.media = media;
    view.shutter_ready = shutter_ready;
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
    enum { KEY_QUEUE_DEPTH = 24 };
    keys = xQueueCreate(KEY_QUEUE_DEPTH, sizeof(key_event_t));
    if (!model_lock || !keys || bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "Glance UI initialization failed");
        return;
    }
    if (bsp_lvgl_lock(-1)) { glance_ui_init(); bsp_lvgl_unlock(); }
    if (bsp_button_init_edges(key_cb, NULL) != ESP_OK) ESP_LOGE(TAG, "Buttons unavailable");
    const bool has_battery = bsp_battery_init() == ESP_OK;
    if (has_battery) view.battery = bsp_battery_soc();
    glance_ble_battery(view.battery);
    if (!nvs_ready || glance_ble_start() != ESP_OK) glance_link(GLANCE_BT_ERROR, 0, true);
    const esp_pm_config_t power = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
                                   .min_freq_mhz = 40, .light_sleep_enable = true};
    if (esp_pm_configure(&power) != ESP_OK) ESP_LOGW(TAG, "Automatic light sleep unavailable");
    if (password.enabled || password_unavailable) {
        retry_until = esp_timer_get_time() + 1000000LL * glance_lock_delay_s(password.failures);
        lock_screen();
    }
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
        for (unsigned i = 0; i < KEY_QUEUE_DEPTH && xQueueReceive(keys, &msg, 0) == pdPASS; ++i) {
            const bool was_dark = dark;
            const bool was_entering = !dark && entering_pin();
            const bool refresh = !was_entering ? (msg.event != BSP_BTN_RELEASE || gestures[msg.key].pending) :
                msg.event != BSP_BTN_PRESS;
            act(&msg, &scroll);
            // Render one frame per batch for PIN input, and skip consumed releases elsewhere.
            dirty |= refresh;
            if (was_dark && !dark) restore_backlight = true;
            if (!was_entering || !entering_pin()) break;
        }
        int64_t now = esp_timer_get_time();
        dirty |= update_guard(now);
        const unsigned retry_seconds = glance_lock_seconds_left(retry_until, now);
        dirty |= retry_seconds != view.retry_seconds &&
            (view.guard == GLANCE_GUARD_LOCKED || view.page == SECURITY_PIN);
        view.retry_seconds = retry_seconds;
        lock();
        in_finder = view.page == FINDER || (view.page == LOW_BATTERY && before_warning == FINDER);
        if (in_finder) cancel_disconnect();
        unsigned new_rev = revision, new_alarm = alerts;
        const uint32_t alert_uid = latest_alert_uid, session = inbox_session;
        const bool has_alert = new_alarm != alarm && alert_session == session && glance_find(&inbox, alert_uid) >= 0;
        const uint32_t call_token = live_call.token;
        if (seen_arrivals != arrivals) {
            seen_arrivals = arrivals;
            if (!dark && view.guard == GLANCE_GUARD_OPEN && view.page == HOME && !call_token) {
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
                memset(pin_keys, 0, sizeof(pin_keys)); // A key held across this overlay must not finish a PIN.
                if (dark) restore_backlight = true;
                light(true, notification_wake);
                ring_due = 0;
            } else if (was_dark_before_call && view.page != LOW_BATTERY && view.page != SECURITY_PIN) light(false, false);
            else last_use = now;
            ring_token = call_token;
            dirty = true;
        }
        if (ringing && now >= ring_due) {
            play(CALL_TONE);
            ring_due = now + CALL_REPEAT_US;
        }
        if (new_rev != rev) { rev = new_rev; dirty = true; }
        if (alarm != new_alarm) {
            alarm = new_alarm;
            if (has_alert && !call_token && config.sound && view.page != LOW_BATTERY && now - tone_at >= 1500000) {
                play(config.ringtone);
                tone_at = now;
            }
            if (has_alert && !call_token && config.wake) {
                if (dark || (view.guard == GLANCE_GUARD_CHECKING && notification_wake)) {
                    wake_notice_uid = alert_uid;
                    wake_notice_session = session;
                }
                if (dark) {
                    if (view.page == HOME) focus = false;
                    light(true, true);
                    dirty = restore_backlight = true;
                }
                // A visible locked preview stays pinned to the notification the user saw.
            }
        }
        if (now >= battery_due) {
            int battery = has_battery ? bsp_battery_soc() : -1;
            dirty |= battery != view.battery;
            view.battery = battery;
            glance_ble_battery(battery);
            uint8_t warning = glance_battery_warning(&battery_latched, battery);
            if (warning) {
                if (view.guard == GLANCE_GUARD_OPEN && view.page != SECURITY_PIN) {
                    if (view.page != LOW_BATTERY) before_warning = view.page;
                    view.low_battery = warning;
                    view.page = LOW_BATTERY;
                }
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
        const bool finder = view.guard == GLANCE_GUARD_OPEN && view.page == FINDER && !notification_wake;
        uint8_t timeout = config.timeout;
        if (finder && timeout && timeout < 60) timeout = 60;
        const uint8_t screen_level = glance_screen_level(&config, call_token ? 0 : timeout, esp_timer_get_time() - last_use);
        if (!dark && !screen_level) light(false, false);
        glance_ble_find_phone(finder && !dark && !call_token);
        const unsigned tool = dark || notification_wake || call_token || view.guard != GLANCE_GUARD_OPEN ? TOOLS_OFF :
            view.page == CAMERA ? TOOLS_CAMERA : view.page == MUSIC ? TOOLS_MUSIC : TOOLS_OFF;
        glance_tools_enable(tool);
        bsp_button_set_fast_taps(!dark && entering_pin());
        if (security_redraw) dirty = true;
        if (!dark && (dirty || scroll || restore_backlight) && bsp_lvgl_lock(50)) {
            if (dirty) {
                const bool show_disconnect = snapshot();
                const enum glance_page page = view.page;
                if (view.call.token) view.page = INCOMING;
                else if (view.guard == GLANCE_GUARD_CHECKING) view.page = HOME;
                else if (view.guard == GLANCE_GUARD_LOCKED)
                    view.page = locked_access.page == GLANCE_LOCK_PREVIEW ? LOCKED_NOTICE : UNLOCK;
                else if (show_disconnect && page != LOW_BATTERY && page != SECURITY_PIN) view.page = DISCONNECTED;
                else if (view.resume_on_key && view.page != LOW_BATTERY) view.page = HOME;
                glance_ui_draw(&view);
                shown_call = view.page == INCOMING ? view.call.token : 0;
                shown_disconnect = view.page == DISCONNECTED;
                shown_locked_notice = view.page == LOCKED_NOTICE;
                if (shown_locked_notice) {
                    shown_notice_uid = view.detail.uid;
                    shown_notice_session = locked_access.session;
                }
                view.page = page;
            }
            if (scroll) glance_ui_scroll(scroll);
            if (restore_backlight || security_redraw) {
                lv_obj_invalidate(lv_screen_active());
                lv_refr_now(NULL);
                security_redraw = restore_backlight = false;
            }
            bsp_lvgl_unlock();
            dirty = false;
        }
        if (!dark && !restore_backlight) set_backlight(screen_level);
    }
}
