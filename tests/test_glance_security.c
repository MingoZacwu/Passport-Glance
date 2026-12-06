#include "glance_security.h"
#include <assert.h>
#include <stdio.h>

static void test_pin(void)
{
    for (unsigned a = 0; a < 3; ++a) for (unsigned b = 0; b < 3; ++b)
    for (unsigned c = 0; c < 3; ++c) for (unsigned d = 0; d < 3; ++d) {
        glance_pin_t pin = {0};
        uint8_t code = 255;
        assert(!glance_pin_push(&pin, a, &code));
        assert(!glance_pin_push(&pin, b, &code));
        assert(!glance_pin_push(&pin, 3, &code) && pin.count == 2);
        assert(!glance_pin_push(&pin, c, &code));
        assert(glance_pin_push(&pin, d, &code));
        assert(code == a * 27 + b * 9 + c * 3 + d && code < GLANCE_PIN_COMBINATIONS);
        assert(!pin.count && !pin.value);
    }
    glance_pin_key_t key = {0};
    assert(glance_pin_release(&key, 10, 500) == GLANCE_TAP_NONE);
    key = (glance_pin_key_t){true, 100};
    assert(glance_pin_release(&key, 599, 500) == GLANCE_TAP_SHORT);
    assert(glance_pin_release(&key, 599, 500) == GLANCE_TAP_NONE);
    key = (glance_pin_key_t){true, 200};
    assert(glance_pin_release(&key, 700, 500) == GLANCE_TAP_LONG);
    key = (glance_pin_key_t){true, 300};
    assert(glance_pin_release(&key, 299, 500) == GLANCE_TAP_NONE);
    key = (glance_pin_key_t){true, 300};
    assert(glance_pin_hold(&key));
    assert(!glance_pin_hold(&key));
    assert(glance_pin_release(&key, 1000, 500) == GLANCE_TAP_NONE);
}

static void test_record_and_delay(void)
{
    glance_lock_record_t record = {.version = GLANCE_LOCK_VERSION}, decoded;
    assert(sizeof(record) == 53 && glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)));
    assert(!glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record) - 1));
    record.automatic = 1;
    assert(!glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)));
    record.enabled = 1;
    record.range = GLANCE_RANGE_NEAR;
    assert(glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)) && decoded.range == GLANCE_RANGE_NEAR);
    record.range = GLANCE_RANGE_COUNT;
    assert(!glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)));
    record.range = GLANCE_RANGE_FAR;
    const unsigned delays[] = {0, 0, 0, 0, 0, 30, 60, 120, 240, 300, 300};
    for (unsigned i = 0; i < sizeof(delays) / sizeof(delays[0]); ++i) {
        record.failures = i;
        assert(glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)) == (i <= 9));
        assert(glance_lock_delay_s(i) == delays[i]);
        assert(glance_lock_next_failure(i) == (i < 9 ? i + 1 : 9));
    }
    record.version = 1;
    record.failures = 6;
    record.salt[0] = 9;
    record.digest[31] = 8;
    assert(!glance_lock_record_decode(&decoded, (const uint8_t *)&record, sizeof(record)));
    assert(glance_lock_record_decode(&decoded, (const uint8_t *)&record, 52));
    assert(decoded.version == GLANCE_LOCK_VERSION && decoded.range == GLANCE_RANGE_MEDIUM);
    assert(decoded.enabled && decoded.automatic && decoded.failures == 6 && decoded.salt[0] == 9 && decoded.digest[31] == 8);
    assert(glance_lock_next_range(GLANCE_RANGE_NEAR) == GLANCE_RANGE_MEDIUM);
    assert(glance_lock_next_range(GLANCE_RANGE_MEDIUM) == GLANCE_RANGE_FAR);
    assert(glance_lock_next_range(GLANCE_RANGE_FAR) == GLANCE_RANGE_NEAR);
    assert(glance_lock_seconds_left(31000000, 1000001) == 30);
    assert(glance_lock_seconds_left(31000000, 30999999) == 1);
    assert(glance_lock_seconds_left(31000000, 31000000) == 0);
}

static void test_wake_check(void)
{
    glance_wake_check_t check;
    glance_wake_check_start(&check, 2, 1000, GLANCE_RANGE_MEDIUM);
    glance_wake_check_sample(&check, 1, -40, 1001);
    glance_wake_check_sample(&check, 2, -40, 999);
    assert(check.samples == 0);
    glance_wake_check_sample(&check, 2, -85, 1100);
    glance_wake_check_sample(&check, 2, -69, 1200);
    assert(glance_wake_check_result(&check, 1250) == GLANCE_CHECK_WAIT);
    glance_wake_check_sample(&check, 2, -50, 1300);
    assert(glance_wake_check_result(&check, 1350) == GLANCE_CHECK_NEAR);
    glance_wake_check_lost(&check);
    assert(glance_wake_check_result(&check, 1350) == GLANCE_CHECK_DENIED);

    glance_wake_check_start(&check, 3, 1000, GLANCE_RANGE_MEDIUM);
    glance_wake_check_sample(&check, 3, 127, 1100);
    glance_wake_check_sample(&check, 3, -80, 1200);
    glance_wake_check_sample(&check, 3, -30, 1300);
    assert(glance_wake_check_result(&check, 1350) == GLANCE_CHECK_DENIED);

    glance_wake_check_start(&check, 4, 1000, GLANCE_RANGE_MEDIUM);
    glance_wake_check_sample(&check, 4, -50, 1001);
    assert(glance_wake_check_result(&check, 1000 + GLANCE_WAKE_CHECK_US - 1) == GLANCE_CHECK_WAIT);
    glance_wake_check_sample(&check, 4, -45, 1000 + GLANCE_WAKE_CHECK_US);
    assert(glance_wake_check_result(&check, 1000 + GLANCE_WAKE_CHECK_US) == GLANCE_CHECK_DENIED);
    glance_wake_check_start(&check, 5, 1000 + GLANCE_WAKE_CHECK_US, GLANCE_RANGE_MEDIUM);
    glance_wake_check_sample(&check, 4, -50, 1100 + GLANCE_WAKE_CHECK_US);
    assert(check.samples == 0 && check.result == GLANCE_CHECK_WAIT);
}

static void test_range_thresholds(void)
{
    static const int thresholds[] = {
        [GLANCE_RANGE_NEAR] = -62, [GLANCE_RANGE_MEDIUM] = -69, [GLANCE_RANGE_FAR] = -76,
    };
    for (unsigned range = 0; range < GLANCE_RANGE_COUNT; ++range) {
        glance_wake_check_t check;
        for (int rssi = thresholds[range] - 1; rssi <= thresholds[range]; ++rssi) {
            glance_wake_check_start(&check, 1, 0, range);
            glance_wake_check_sample(&check, 1, rssi, 1);
            glance_wake_check_sample(&check, 1, rssi, 2);
            assert(glance_wake_check_result(&check, 2) ==
                   (rssi == thresholds[range] ? GLANCE_CHECK_NEAR : GLANCE_CHECK_DENIED));
        }
    }
}

static void test_locked_notification_access(void)
{
    glance_locked_access_t access = {0};
    assert(!glance_locked_detail(&access, 1, true)); // Normal wake returns to home.
    assert(!glance_locked_request_notice(&access, 42, 1));
    glance_locked_preview(&access, 42, 1);
    assert(!glance_locked_detail(&access, 1, true)); // A preview alone never opens the detail.
    assert(!glance_locked_request_notice(&access, 53, 1));
    assert(!glance_locked_request_notice(&access, 42, 2));
    assert(glance_locked_request_notice(&access, 42, 1));
    assert(!glance_locked_request_notice(&access, 42, 1));
    assert(glance_locked_detail(&access, 1, true));
    assert(!glance_locked_detail(&access, 1, false)); // Dismissed while entering PIN.
    assert(!glance_locked_detail(&access, 2, true));  // Same UID after reconnect.
    glance_locked_preview(&access, 0, 3); // UID zero is legal.
    assert(glance_locked_request_notice(&access, 0, 3));
    assert(glance_locked_detail(&access, 3, true));
}

int main(void)
{
    test_locked_notification_access();
    test_pin();
    test_record_and_delay();
    test_wake_check();
    test_range_thresholds();
    puts("Glance security tests passed");
}
