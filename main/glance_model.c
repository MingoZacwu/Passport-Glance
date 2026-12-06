#include "glance_model.h"
#include <string.h>

static const uint8_t timeouts[] = {10, 20, 30, 60, 0};
static const uint8_t capacities[] = {10, 20, 40};
// The codec maps 0–100 to -50–0 dB; these steps are -15, -7.5 and 0 dB.
static const uint8_t volumes[GLANCE_VOLUME_COUNT] = {70, 85, 100};
static const uint8_t brightnesses[GLANCE_BRIGHTNESS_COUNT] = {25, 50, 72, 100};
const glance_settings_t glance_settings_defaults = {
    .timeout = 20, .limit = 20, .wake = 1, .hide_wake_body = 1, .volume = 2, .brightness = 2,
    .disconnect_alert = 1,
};
_Static_assert(sizeof(glance_settings_t) == 11 && offsetof(glance_settings_t, hide_wake_body) == 6 &&
               offsetof(glance_settings_t, disconnect_alert) == 9, "NVS preference layout changed");

static size_t setting_index(const uint8_t *values, size_t n, uint8_t value)
{
    for (size_t i = 0; i < n; ++i) if (values[i] == value) return i;
    return n;
}

bool glance_settings_valid(const glance_settings_t *prefs)
{
    return prefs->sound <= 1 && prefs->wake <= 1 && prefs->preview <= 1 && prefs->ringtone < GLANCE_TONE_COUNT &&
        prefs->hide_wake_body <= 1 && prefs->volume < GLANCE_VOLUME_COUNT && prefs->brightness < GLANCE_BRIGHTNESS_COUNT &&
        prefs->disconnect_alert <= 1 && prefs->disconnect_sound <= 1 &&
        setting_index(timeouts, sizeof(timeouts), prefs->timeout) < sizeof(timeouts) &&
        setting_index(capacities, sizeof(capacities), prefs->limit) < sizeof(capacities);
}

bool glance_settings_decode(glance_settings_t *out, const uint8_t *bytes, size_t len)
{
    if (len != 5 && len != 6 && len != offsetof(glance_settings_t, disconnect_alert) && len != sizeof(*out))
        return false;
    glance_settings_t prefs = glance_settings_defaults;
    memcpy(&prefs, bytes, len);
    if (!glance_settings_valid(&prefs)) return false;
    *out = prefs;
    return true;
}

static uint8_t setting_next(const uint8_t *values, size_t n, uint8_t value)
{
    const size_t index = setting_index(values, n, value);
    return values[index + 1 < n ? index + 1 : 0];
}

bool glance_setting_enabled(const glance_settings_t *prefs, enum glance_setting item)
{
    if (item == DISCONNECT_SOUND) return prefs->sound && prefs->disconnect_alert;
    return prefs->sound || (item != RINGTONE && item != VOLUME);
}

enum glance_setting glance_setting_step(const glance_settings_t *prefs, enum glance_setting item, int direction)
{
    do {
        item = ((int)item + SETTING_COUNT + direction) % SETTING_COUNT;
    } while (!glance_setting_enabled(prefs, item));
    return item;
}

bool glance_settings_advance(glance_settings_t *prefs, enum glance_setting item)
{
    if (!glance_setting_enabled(prefs, item)) return false;
    switch (item) {
    case SOUND: prefs->sound ^= 1; break;
    case RINGTONE: prefs->ringtone = (prefs->ringtone + 1) % GLANCE_TONE_COUNT; break;
    case VOLUME: prefs->volume = (prefs->volume + 1) % GLANCE_VOLUME_COUNT; break;
    case DISCONNECT_ALERT: prefs->disconnect_alert ^= 1; break;
    case DISCONNECT_SOUND: prefs->disconnect_sound ^= 1; break;
    case BRIGHTNESS: prefs->brightness = (prefs->brightness + 1) % GLANCE_BRIGHTNESS_COUNT; break;
    case TIMEOUT: prefs->timeout = setting_next(timeouts, sizeof(timeouts), prefs->timeout); break;
    case LIMIT: prefs->limit = setting_next(capacities, sizeof(capacities), prefs->limit); break;
    case WAKE: prefs->wake ^= 1; break;
    case HIDE_WAKE_BODY: prefs->hide_wake_body ^= 1; break;
    case PREVIEW: prefs->preview ^= 1; break;
    default: return false;
    }
    return true;
}

enum glance_setting glance_quick_setting(enum glance_quick_item item)
{
    switch (item) {
    case QUICK_MUTE: return SOUND;
    case QUICK_BRIGHTNESS: return BRIGHTNESS;
    case QUICK_VOLUME: return VOLUME;
    case QUICK_WAKE: return WAKE;
    default: return SETTING_COUNT;
    }
}

bool glance_quick_enabled(const glance_settings_t *prefs, bool has_password, enum glance_quick_item item)
{
    if (item == QUICK_LOCK) return has_password;
    if (item == QUICK_SETTINGS) return true;
    const enum glance_setting setting = glance_quick_setting(item);
    return setting != SETTING_COUNT && glance_setting_enabled(prefs, setting);
}

enum glance_quick_item glance_quick_step(const glance_settings_t *prefs, bool has_password,
                                      enum glance_quick_item item, int direction)
{
    do {
        item = ((int)item + QUICK_COUNT + direction) % QUICK_COUNT;
    } while (!glance_quick_enabled(prefs, has_password, item));
    return item;
}

glance_level_meter_t glance_setting_meter(const glance_settings_t *prefs, enum glance_setting item)
{
    if (item == BRIGHTNESS) return (glance_level_meter_t){GLANCE_BRIGHTNESS_COUNT, prefs->brightness + 1};
    if (item == VOLUME)
        return (glance_level_meter_t){GLANCE_VOLUME_COUNT, glance_setting_enabled(prefs, item) ? prefs->volume + 1 : 0};
    return (glance_level_meter_t){0};
}

bool glance_disconnect_sound_enabled(const glance_settings_t *prefs)
{
    return prefs->disconnect_sound && glance_setting_enabled(prefs, DISCONNECT_SOUND);
}

bool glance_disconnect_link(glance_disconnect_t *loss, bool connected, bool suppressed, int64_t now_us)
{
    const enum glance_disconnect_phase before = loss->phase;
    if (connected) loss->phase = GLANCE_ONLINE;
    else if (suppressed) loss->phase = GLANCE_OFFLINE;
    else if (before == GLANCE_ONLINE) {
        loss->phase = GLANCE_LOSS_PENDING;
        loss->deadline_us = now_us + GLANCE_DISCONNECT_DELAY_US;
    }
    return before != loss->phase;
}

bool glance_disconnect_dismiss(glance_disconnect_t *loss)
{
    if (loss->phase != GLANCE_LOSS_PENDING && loss->phase != GLANCE_LOSS_VISIBLE) return false;
    loss->phase = GLANCE_OFFLINE;
    return true;
}

bool glance_disconnect_present(glance_disconnect_t *loss, bool can_present, int64_t now_us)
{
    if (!can_present || loss->phase != GLANCE_LOSS_PENDING || now_us < loss->deadline_us) return false;
    loss->phase = GLANCE_LOSS_VISIBLE;
    return true;
}

glance_preview_t glance_home_preview(const glance_settings_t *prefs, bool notification_wake, bool revealed)
{
    if (notification_wake && prefs->hide_wake_body) return GLANCE_PREVIEW_PRIVATE;
    return revealed || prefs->preview ? GLANCE_PREVIEW_CONTENT : GLANCE_PREVIEW_SOURCE;
}

uint8_t glance_tone_volume(const glance_settings_t *prefs) { return volumes[prefs->volume]; }

uint8_t glance_screen_level(const glance_settings_t *prefs, uint8_t timeout_s, int64_t idle_us)
{
    const uint8_t normal = brightnesses[prefs->brightness];
    if (!timeout_s) return normal;
    const int64_t deadline = (int64_t)timeout_s * 1000000;
    if (idle_us >= deadline) return 0;
    return idle_us >= deadline - 3000000 ? normal / 3 : normal;
}

uint8_t glance_category(uint8_t category)
{
    return category < GLANCE_CATEGORY_COUNT ? category : 0;
}

static bool app_id_valid(const char *id)
{
    if (!id[0]) return false;
    for (size_t i = 0; i < GLANCE_APP; ++i) {
        const unsigned char c = id[i];
        if (!c) return true;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-')) return false;
    }
    return false;
}

int glance_rule_find(const glance_rules_t *rules, const char *app)
{
    for (int i = 0; app && *app && i < rules->count; ++i) {
        if (!strcmp(rules->apps[i].app, app)) return i;
    }
    return -1;
}

bool glance_rule_set(glance_rules_t *rules, const char *app, const char *name, glance_rule_t rule)
{
    if (!app_id_valid(app) || (unsigned)rule >= RULE_COUNT) return false;
    int i = glance_rule_find(rules, app);
    if (rule == RULE_DEFAULT) {
        if (i >= 0) {
            --rules->count;
            memmove(&rules->apps[i], &rules->apps[i + 1], (rules->count - i) * sizeof(rules->apps[0]));
            rules->apps[rules->count] = (glance_app_rule_t){0};
        }
        return true;
    }
    if (i < 0) {
        if (rules->count == GLANCE_APP_RULE_MAX) return false;
        i = rules->count++;
        strcpy(rules->apps[i].app, app);
    }
    if (name && *name) {
        memset(rules->apps[i].name, 0, sizeof(rules->apps[i].name));
        glance_utf8(rules->apps[i].name, sizeof(rules->apps[i].name), (const uint8_t *)name, strlen(name));
    }
    rules->apps[i].rule = rule;
    return true;
}

size_t glance_rules_size(const glance_rules_t *rules)
{
    return offsetof(glance_rules_t, apps) + rules->count * sizeof(rules->apps[0]);
}

bool glance_rules_valid(const glance_rules_t *rules, size_t len)
{
    if (len < offsetof(glance_rules_t, apps) || rules->count > GLANCE_APP_RULE_MAX ||
        len != glance_rules_size(rules) || rules->important_only > 1 || rules->category[GLANCE_INCOMING_CALL]) return false;
    for (unsigned i = 0; i < GLANCE_CATEGORY_COUNT; ++i) {
        if (rules->category[i] >= RULE_COUNT) return false;
    }
    for (int i = 0; i < rules->count; ++i) {
        const glance_app_rule_t *entry = &rules->apps[i];
        if (!app_id_valid(entry->app) || !memchr(entry->name, '\0', sizeof(entry->name)) ||
            entry->rule == RULE_DEFAULT || entry->rule >= RULE_COUNT || glance_rule_find(rules, entry->app) != i) return false;
    }
    return true;
}

bool glance_rule_needs_attributes(const glance_rules_t *rules, uint8_t category)
{
    if (rules->category[glance_category(category)] != RULE_BLOCK) return true;
    for (int i = 0; i < rules->count; ++i) {
        if (rules->apps[i].rule == RULE_SILENT) return true;
    }
    return false;
}

glance_notice_policy_t glance_notice_policy(const glance_rules_t *rules, uint8_t category,
                                          const char *app, uint8_t flags, bool history)
{
    const int i = glance_rule_find(rules, app);
    const glance_rule_t rule = i >= 0 ? rules->apps[i].rule : rules->category[glance_category(category)];
    return (glance_notice_policy_t){.collect = rule != RULE_BLOCK, .rule_silent = rule == RULE_SILENT,
        .alert = rule == RULE_DEFAULT && !(flags & GLANCE_ANCS_SILENT) && !history &&
            (!rules->important_only || (flags & GLANCE_ANCS_IMPORTANT))};
}

bool glance_ancs_is_history(uint8_t flags, bool source_ready, int64_t since_ready_us)
{
    return (flags & GLANCE_ANCS_PRE_EXISTING) || !source_ready || since_ready_us < GLANCE_ANCS_SYNC_US;
}

int glance_find(const glance_inbox_t *box, uint32_t uid)
{
    for (int i = 0; i < box->count; ++i) if (box->items[i].uid == uid) return i;
    return -1;
}

int glance_notice_step(unsigned count, int selected, int direction)
{
    if (!count) return -1;
    if (selected < 0 || (unsigned)selected >= count) selected = 0;
    const int next = selected + direction;
    if (next < 0) return (int)count - 1;
    if ((unsigned)next >= count) return 0;
    return next;
}

void glance_limit(glance_inbox_t *box, uint8_t limit)
{
    box->limit = limit > GLANCE_MAX ? GLANCE_MAX : limit;
    while (box->count > box->limit) box->items[--box->count] = (glance_notice_t){0};
}

void glance_upsert(glance_inbox_t *box, const glance_notice_t *notice)
{
    int i = glance_find(box, notice->uid);
    if (i >= 0) { box->items[i] = *notice; return; }
    if (!box->limit) return;
    if (box->count < box->limit) ++box->count;
    memmove(&box->items[1], box->items, (box->count - 1) * sizeof(*notice));
    box->items[0] = *notice;
}

void glance_remove(glance_inbox_t *box, uint32_t uid)
{
    int i = glance_find(box, uid);
    if (i < 0) return;
    --box->count;
    memmove(&box->items[i], &box->items[i + 1], (box->count - i) * sizeof(box->items[0]));
    box->items[box->count] = (glance_notice_t){0};
}

glance_battery_icon_t glance_battery_icon(int percent)
{
    if (percent < 0) return (glance_battery_icon_t){0};
    // Unlike the warning dialog, the critical icon starts strictly below 10%.
    if (percent < 10) return (glance_battery_icon_t){.low = true, .critical = true};
    return (glance_battery_icon_t){
        .segments = percent >= 90 ? 4 : percent > 50 ? 3 : percent > 20 ? 2 : 1,
        .low = percent <= 20,
    };
}

uint8_t glance_battery_warning(uint8_t *latched, int percent)
{
    if (percent < 0 || percent > 100) return 0;
    if (percent >= 24) *latched = 0;
    else if (percent >= 14) *latched &= 1;
    if (percent <= 10 && !(*latched & 2)) {
        *latched |= 3;
        return 10;
    }
    if (percent <= 20 && !(*latched & 1)) {
        *latched |= 1;
        return 20;
    }
    return 0;
}

unsigned glance_bars(int rssi)
{
    if (rssi >= 0 || rssi < -127) return 0;
    return rssi >= -58 ? 4 : rssi >= -69 ? 3 : rssi >= -80 ? 2 : 1;
}

glance_distance_t glance_proximity_sample(glance_proximity_t *p, int rssi)
{
    if (rssi >= 0 || rssi < -127) {
        *p = (glance_proximity_t){0};
        return (glance_distance_t){0};
    }
    const int sample = rssi * 16;
    if (!p->samples) p->fast_q = p->baseline_q = sample;
    else {
        p->fast_q += (sample - p->fast_q) / 2;
        p->baseline_q += (sample - p->baseline_q) / 8;
    }
    if (p->samples < 4) ++p->samples;
    int steps = (p->fast_q + 96 * 16) / (5 * 16) + 1;
    if (steps < 1) steps = 1;
    if (steps > GLANCE_PROXIMITY_STEPS) steps = GLANCE_PROXIMITY_STEPS;
    int delta = p->fast_q - p->baseline_q;
    return (glance_distance_t){steps, p->samples < 4 ? 0 : delta > 4 * 16 ? 1 : delta < -4 * 16 ? -1 : 0};
}

void glance_utf8(char *out, size_t cap, const uint8_t *in, size_t len)
{
    if (!cap) return;
    size_t used = 0;
    for (size_t i = 0; i < len;) {
        uint8_t a = in[i];
        size_t n = a < 0x80 ? 1 : a >= 0xC2 && a <= 0xDF ? 2 :
                   a >= 0xE0 && a <= 0xEF ? 3 : a >= 0xF0 && a <= 0xF4 ? 4 : 0;
        if (n && n > len - i) break;
        bool ok = n > 0;
        for (size_t j = 1; j < n; ++j) if ((in[i+j] & 0xC0) != 0x80) ok = false;
        if (n >= 3 && ((a == 0xE0 && in[i+1] < 0xA0) || (a == 0xED && in[i+1] >= 0xA0) ||
                       (a == 0xF0 && in[i+1] < 0x90) || (a == 0xF4 && in[i+1] >= 0x90))) ok = false;
        if (!ok || (a < 0x20 && a != '\n') || a == 0x7F) {
            if (used + 1 >= cap) break;
            out[used++] = ok ? ' ' : '?';
            ++i;
        } else {
            if (used + n >= cap) break;
            memcpy(out + used, in + i, n);
            used += n;
            i += n;
        }
    }
    out[used] = '\0';
}

// The protocol sanitizer has already repaired malformed input. The bounded
// scan also makes this helper safe with a stand-alone malformed string.
static uint32_t next_cp(const char *text, size_t *width)
{
    const unsigned char *p = (const unsigned char *)text;
    const unsigned a = p[0];
    if (!a) { *width = 0; return 0; }
    unsigned n = a < 0x80 ? 1 : (a >= 0xc2 && a <= 0xdf) ? 2 :
        (a >= 0xe0 && a <= 0xef) ? 3 : (a >= 0xf0 && a <= 0xf4) ? 4 : 0;
    uint32_t cp = n <= 1 ? a : a & (0x7f >> n);
    for (unsigned i = 1; i < n; ++i) {
        if ((p[i] & 0xc0) != 0x80) { *width = 1; return 0xfffd; }
        cp = cp << 6 | (p[i] & 0x3f);
    }
    *width = n ? n : 1;
    return cp;
}

static bool emoji(uint32_t cp, uint32_t next)
{
    if (cp == 0xa9 || cp == 0xae || cp == 0x2122) return next == 0xfe0f;
    if (next == 0xfe0e) return false; // Explicit text presentation.
    static const uint32_t ranges[][2] = {
#include "glance_emoji_ranges.inc"
    };
    size_t lo = 0, hi = sizeof(ranges) / sizeof(ranges[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (cp < ranges[mid][0]) hi = mid;
        else if (cp > ranges[mid][1]) lo = mid + 1;
        else return true;
    }
    return false;
}

static bool blank(uint32_t cp)
{
    return cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || cp == 0xa0 ||
           (cp >= 0x2000 && cp <= 0x200b) || cp == 0x2028 || cp == 0x2029 || cp == 0x3000;
}

bool glance_strip_emoji(char *text)
{
    char *out = text, *last = text;
    bool removed = false, after_emoji = false;
    for (const char *p = text; *p;) {
        size_t width, following;
        uint32_t cp = next_cp(p, &width), next = next_cp(p + width, &following);
        bool keycap = cp == '#' || cp == '*' || (cp >= '0' && cp <= '9');
        if (keycap) {
            size_t span = width, mark_len = following;
            uint32_t mark = next;
            if (mark == 0xfe0f) { span += following; mark = next_cp(p + span, &mark_len); }
            if (mark == 0x20e3) { p += span + mark_len; removed = after_emoji = true; continue; }
        }
        if (emoji(cp, next) || cp == 0xfe0f || cp == 0x20e3 ||
            (cp >= 0xe0020 && cp <= 0xe007f) || (cp == 0x200d && after_emoji)) {
            removed = after_emoji = true;
        } else {
            after_emoji = false;
            if (out != text || !blank(cp)) {
                memmove(out, p, width);
                out += width;
                if (!blank(cp)) last = out;
            }
        }
        p += width;
    }
    *last = '\0';
    return removed;
}

int glance_frame_add(glance_frame_t *f, const uint8_t *data, size_t len)
{
    if (len > sizeof(f->bytes) - f->len) return -1;
    memcpy(f->bytes + f->len, data, len);
    f->len += len;
    return 0;
}

static int tuple(const glance_frame_t *f, size_t *at, uint8_t id, char *out, size_t cap)
{
    const uint8_t *p = &f->bytes[*at];
    size_t left = f->len - *at;
    if (left < 3) return 0;
    if (p[0] != id) return -1;
    size_t n = p[1] | ((size_t)p[2] << 8);
    if (n > sizeof(f->bytes) - *at - 3) return -1;
    if (left < 3 + n) return 0;
    glance_utf8(out, cap, p + 3, n);
    *at += 3 + n;
    return 1;
}

static int decode_app_prefix(const glance_frame_t *f, uint32_t uid, char app[GLANCE_APP], size_t *at)
{
    if (f->len < 5) return 0;
    const uint8_t *p = f->bytes;
    if (p[0] != 0 || p[1] != (uint8_t)uid || p[2] != (uint8_t)(uid >> 8) ||
        p[3] != (uint8_t)(uid >> 16) || p[4] != (uint8_t)(uid >> 24)) return -1;
    *at = 5;
    const int rc = tuple(f, at, 0, app, GLANCE_APP);
    // Never use a truncated or sanitized identifier as a rule key.
    if (rc == 1 && (*at - 8 != strlen(app) || !app_id_valid(app))) app[0] = '\0';
    return rc;
}

int glance_decode_app(const glance_frame_t *f, uint32_t uid, char app[GLANCE_APP])
{
    size_t at;
    const int rc = decode_app_prefix(f, uid, app, &at);
    return rc == 1 && at != f->len ? -1 : rc;
}

static int decode_notice(const glance_frame_t *f, uint32_t uid, glance_notice_t *out, char *negative_label)
{
    size_t at;
    int rc = decode_app_prefix(f, uid, out->app, &at);
    if (rc == 1) rc = tuple(f, &at, 1, out->title, sizeof(out->title));
    if (rc == 1) rc = tuple(f, &at, 3, out->body, sizeof(out->body));
    if (rc == 1 && negative_label) rc = tuple(f, &at, 7, negative_label, GLANCE_CALL_LABEL);
    if (rc == 1 && at != f->len) return -1;
    if (rc == 1) {
        const bool title_emoji = glance_strip_emoji(out->title);
        const bool body_emoji = glance_strip_emoji(out->body);
        out->show_charset_hint = !out->body[0] && (body_emoji || (title_emoji && !out->title[0]));
    }
    return rc;
}

int glance_decode_notice(const glance_frame_t *f, uint32_t uid, glance_notice_t *out)
{
    return decode_notice(f, uid, out, NULL);
}

int glance_decode_call(const glance_frame_t *f, uint32_t uid, glance_notice_t *out, char *negative_label)
{
    return decode_notice(f, uid, out, negative_label);
}

bool glance_decline_label(const char *label)
{
    // Never treat generic Dismiss / Clear / Ignore actions as call rejection.
    static const char *const confirmed[] = {
        "Decline", "Reject", "Decline Call", "Reject Call", "Decline Incoming Call", "Reject Incoming Call",
        "\u62d2\u63a5", "\u62d2\u7d55\u63a5\u807d", "\u62d2\u7edd\u63a5\u542c", // glyph-check: ignore (protocol comparison)
        "\u62d2\u7edd", "\u62d2\u7d55", "\u62d2\u63a5\u6765\u7535", "\u62d2\u63a5\u4f86\u96fb", // glyph-check: ignore (protocol comparison)
    };
    for (size_t i = 0; i < sizeof(confirmed) / sizeof(confirmed[0]); ++i) {
        const unsigned char *a = (const unsigned char *)label;
        const unsigned char *b = (const unsigned char *)confirmed[i];
        while (*a == ' ' || *a == '\t') ++a;
        while (*b) {
            unsigned char x = *a, y = *b;
            if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
            if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
            if (x != y) break;
            ++a;
            ++b;
        }
        if (!*b) {
            while (*a == ' ' || *a == '\t') ++a;
            if (!*a) return true;
        }
    }
    return false;
}

bool glance_call_can_decline(const glance_call_t *call, uint32_t token)
{
    return token && call->token == token && call->action == CALL_CAN_DECLINE;
}

glance_key_route_t glance_key_route(glance_key_gesture_t *gesture, bool press, bool dark,
                                    bool resume_page, uint32_t live_call, uint32_t drawn_call,
                                    bool disconnect_drawn)
{
    // A frame retained by LVGL while dark is not a visible overlay.
    const uint32_t visible_call = dark ? 0 : drawn_call;
    const bool visible_disconnect = !dark && disconnect_drawn;
    if (press) {
        gesture->pending = true;
        gesture->call_token = live_call == visible_call ? live_call : 0;
        gesture->disconnect = visible_disconnect && !live_call && !visible_call;
        gesture->consume = dark || resume_page;
    } else {
        if (!gesture->pending) return GLANCE_KEY_IGNORE;
        gesture->pending = false;
    }
    if (live_call || visible_call) {
        gesture->consume = true; // The remainder of this gesture must not reach any other page.
        return live_call && live_call == visible_call && live_call == gesture->call_token ?
            GLANCE_KEY_CALL : GLANCE_KEY_IGNORE;
    }
    if (dark) return press ? GLANCE_KEY_WAKE : GLANCE_KEY_IGNORE;
    if (visible_disconnect || gesture->disconnect) {
        gesture->consume = true;
        return visible_disconnect && gesture->disconnect ? GLANCE_KEY_DISCONNECT : GLANCE_KEY_IGNORE;
    }
    return press || !gesture->consume ? GLANCE_KEY_PAGE : GLANCE_KEY_IGNORE;
}

int glance_decode_name(const glance_frame_t *f, const char *app, char name[GLANCE_NAME])
{
    size_t n = strlen(app) + 1, at = n + 1;
    if (f->len < at) return 0;
    if (f->bytes[0] != 1 || memcmp(f->bytes + 1, app, n)) return -1;
    int rc = tuple(f, &at, 0, name, GLANCE_NAME);
    return rc == 1 && at != f->len ? -1 : rc;
}
