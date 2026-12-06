#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GLANCE_PIN_LENGTH 4
#define GLANCE_PIN_COMBINATIONS 81
#define GLANCE_LOCK_SALT_SIZE 16
#define GLANCE_LOCK_DIGEST_SIZE 32
#define GLANCE_LOCK_VERSION 2
#define GLANCE_WAKE_CHECK_US 850000

typedef enum { GLANCE_RANGE_MEDIUM, GLANCE_RANGE_NEAR, GLANCE_RANGE_FAR, GLANCE_RANGE_COUNT } glance_lock_range_t;
glance_lock_range_t glance_lock_next_range(glance_lock_range_t range);

typedef enum { GLANCE_GUARD_OPEN, GLANCE_GUARD_CHECKING, GLANCE_GUARD_LOCKED } glance_guard_t;
typedef enum { GLANCE_LOCK_PIN, GLANCE_LOCK_PREVIEW, GLANCE_LOCK_NOTICE_PIN } glance_locked_page_t;
typedef struct { glance_locked_page_t page; uint32_t uid, session; } glance_locked_access_t;

void glance_locked_preview(glance_locked_access_t *access, uint32_t uid, uint32_t session);
bool glance_locked_request_notice(glance_locked_access_t *access, uint32_t shown_uid, uint32_t session);
bool glance_locked_detail(const glance_locked_access_t *access, uint32_t session, bool still_present);
typedef enum {
    GLANCE_PIN_IDLE, GLANCE_PIN_NEW, GLANCE_PIN_CONFIRM, GLANCE_PIN_CHANGE, GLANCE_PIN_OFF, GLANCE_PIN_OFF_CONFIRM
} glance_pin_flow_t;
typedef enum {
    GLANCE_SECURITY_OK, GLANCE_SECURITY_WRONG, GLANCE_SECURITY_MISMATCH, GLANCE_SECURITY_SAVE, GLANCE_SECURITY_PAIR,
    GLANCE_SECURITY_UNAVAILABLE
} glance_security_message_t;

// All fields are bytes; keep the exact layout stable for the versioned NVS record.
typedef struct {
    uint8_t version, enabled, automatic, failures;
    uint8_t salt[GLANCE_LOCK_SALT_SIZE], digest[GLANCE_LOCK_DIGEST_SIZE];
    uint8_t range;
} glance_lock_record_t;

bool glance_lock_record_decode(glance_lock_record_t *record, const uint8_t *bytes, size_t size);
unsigned glance_lock_next_failure(unsigned failures);
unsigned glance_lock_delay_s(unsigned failures);
unsigned glance_lock_seconds_left(int64_t until_us, int64_t now_us);

typedef struct { uint8_t count, value; } glance_pin_t;
// Feed one physical short press (0 = up, 1 = down, 2 = OK). On completion, return the code and clear the input.
bool glance_pin_push(glance_pin_t *pin, unsigned key, uint8_t *code);

typedef enum { GLANCE_TAP_NONE, GLANCE_TAP_SHORT, GLANCE_TAP_LONG } glance_pin_tap_t;
typedef struct { bool armed; int64_t pressed_us; } glance_pin_key_t;
glance_pin_tap_t glance_pin_release(glance_pin_key_t *key, int64_t released_us, int64_t long_us);
bool glance_pin_hold(glance_pin_key_t *key); // Consume a BSP long event before its release.

typedef enum { GLANCE_CHECK_WAIT, GLANCE_CHECK_NEAR, GLANCE_CHECK_DENIED } glance_check_result_t;
typedef struct {
    uint32_t token;
    int64_t deadline_us;
    uint8_t samples, near;
    int8_t threshold;
    glance_check_result_t result;
} glance_wake_check_t;

void glance_wake_check_start(glance_wake_check_t *check, uint32_t token, int64_t now_us, glance_lock_range_t range);
// An unknown reading counts as not near. Two near readings out of up to three are required.
void glance_wake_check_sample(glance_wake_check_t *check, uint32_t token, int rssi, int64_t now_us);
void glance_wake_check_lost(glance_wake_check_t *check);
glance_check_result_t glance_wake_check_result(glance_wake_check_t *check, int64_t now_us);
