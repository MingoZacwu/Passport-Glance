#include "glance_security.h"
#include <string.h>

#define FIRST_COOLDOWN 5
#define MAX_FAILURES 9
#define LOCK_V1_SIZE 52
_Static_assert(offsetof(glance_lock_record_t, range) == LOCK_V1_SIZE && sizeof(glance_lock_record_t) == 53,
               "NVS password layout changed");

bool glance_lock_record_decode(glance_lock_record_t *record, const uint8_t *bytes, size_t size)
{
    if (!((size == LOCK_V1_SIZE && bytes[0] == 1) ||
          (size == sizeof(*record) && bytes[0] == GLANCE_LOCK_VERSION))) return false;
    glance_lock_record_t saved = {.range = GLANCE_RANGE_MEDIUM};
    memcpy(&saved, bytes, size);
    saved.version = GLANCE_LOCK_VERSION;
    if (saved.enabled > 1 || saved.automatic > 1 || saved.failures > MAX_FAILURES || saved.range >= GLANCE_RANGE_COUNT)
        return false;
    if (!saved.enabled) {
        const glance_lock_record_t disabled = {.version = GLANCE_LOCK_VERSION};
        if (memcmp(&saved, &disabled, sizeof(disabled))) return false;
    }
    *record = saved;
    return true;
}

glance_lock_range_t glance_lock_next_range(glance_lock_range_t range)
{
    return range == GLANCE_RANGE_NEAR ? GLANCE_RANGE_MEDIUM :
        range == GLANCE_RANGE_MEDIUM ? GLANCE_RANGE_FAR : GLANCE_RANGE_NEAR;
}

void glance_locked_preview(glance_locked_access_t *access, uint32_t uid, uint32_t session)
{
    *access = (glance_locked_access_t){.page = GLANCE_LOCK_PREVIEW, .uid = uid, .session = session};
}

bool glance_locked_request_notice(glance_locked_access_t *access, uint32_t shown_uid, uint32_t session)
{
    if (access->page != GLANCE_LOCK_PREVIEW || access->uid != shown_uid || access->session != session) return false;
    access->page = GLANCE_LOCK_NOTICE_PIN;
    return true;
}

bool glance_locked_detail(const glance_locked_access_t *access, uint32_t session, bool still_present)
{
    return access->page == GLANCE_LOCK_NOTICE_PIN && access->session == session && still_present;
}

unsigned glance_lock_next_failure(unsigned failures)
{
    return failures < MAX_FAILURES ? failures + 1 : MAX_FAILURES;
}

unsigned glance_lock_delay_s(unsigned failures)
{
    if (failures < FIRST_COOLDOWN) return 0;
    if (failures >= MAX_FAILURES) return 300;
    return 30u << (failures - FIRST_COOLDOWN);
}

unsigned glance_lock_seconds_left(int64_t until_us, int64_t now_us)
{
    return now_us < until_us ? (unsigned)((until_us - now_us + 999999) / 1000000) : 0;
}

bool glance_pin_push(glance_pin_t *pin, unsigned key, uint8_t *code)
{
    if (key > 2) return false;
    pin->value = pin->value * 3 + key;
    if (++pin->count < GLANCE_PIN_LENGTH) return false;
    *code = pin->value;
    *pin = (glance_pin_t){0};
    return true;
}

glance_pin_tap_t glance_pin_release(glance_pin_key_t *key, int64_t released_us, int64_t long_us)
{
    const bool valid = key->armed && released_us >= key->pressed_us;
    key->armed = false;
    if (!valid) return GLANCE_TAP_NONE;
    return released_us - key->pressed_us < long_us ? GLANCE_TAP_SHORT : GLANCE_TAP_LONG;
}

bool glance_pin_hold(glance_pin_key_t *key)
{
    const bool armed = key->armed;
    key->armed = false;
    return armed;
}

void glance_wake_check_start(glance_wake_check_t *check, uint32_t token, int64_t now_us, glance_lock_range_t range)
{
    // Medium roughly matches the 3-bar boundary, but check fresh samples, not smoothed UI bars.
    static const int8_t thresholds[GLANCE_RANGE_COUNT] = {
        [GLANCE_RANGE_NEAR] = -62, [GLANCE_RANGE_MEDIUM] = -69, [GLANCE_RANGE_FAR] = -76,
    };
    *check = (glance_wake_check_t){.token = token, .deadline_us = now_us + GLANCE_WAKE_CHECK_US,
        .threshold = thresholds[(unsigned)range < GLANCE_RANGE_COUNT ? range : GLANCE_RANGE_MEDIUM]};
}

void glance_wake_check_sample(glance_wake_check_t *check, uint32_t token, int rssi, int64_t now_us)
{
    if (!token || check->token != token || check->result != GLANCE_CHECK_WAIT ||
        now_us >= check->deadline_us || now_us < check->deadline_us - GLANCE_WAKE_CHECK_US) return;
    ++check->samples;
    if (rssi >= check->threshold && rssi < 0) ++check->near;
    if (check->near >= 2) check->result = GLANCE_CHECK_NEAR;
    else if (check->samples - check->near >= 2) check->result = GLANCE_CHECK_DENIED;
}

void glance_wake_check_lost(glance_wake_check_t *check)
{
    // An accepted sample pair is only provisional until the app consumes it.
    if (check->token) check->result = GLANCE_CHECK_DENIED;
}

glance_check_result_t glance_wake_check_result(glance_wake_check_t *check, int64_t now_us)
{
    if (check->token && now_us >= check->deadline_us && check->result == GLANCE_CHECK_WAIT)
        check->result = GLANCE_CHECK_DENIED;
    return check->result;
}
