#include "radar_config_transaction.h"

#include <assert.h>
#include <stdio.h>

typedef enum {
    EVENT_READ = 0,
    EVENT_SET_CLEAR_TIMEOUT,
    EVENT_SET_MAX_MOVING_GATE,
    EVENT_SET_MAX_STATIONARY_GATE,
} event_t;

typedef struct {
    radar_config_values_t reads[3];
    bool read_results[3];
    bool apply_results[2];
    event_t events[5];
    uint16_t values[5];
    size_t read_count;
    size_t apply_count;
    size_t event_count;
} fake_io_t;

static const radar_config_values_t BASELINE = {5U, 8U, 7U};
static const radar_config_values_t PRIOR_SHADOW = {9U, 6U, 5U};

static bool values_equal(const radar_config_values_t *left,
                         const radar_config_values_t *right)
{
    return left->presence_clear_timeout_seconds ==
               right->presence_clear_timeout_seconds &&
           left->max_moving_gate == right->max_moving_gate &&
           left->max_stationary_gate == right->max_stationary_gate;
}

static void record_event(fake_io_t *fake, event_t event, uint16_t value)
{
    assert(fake->event_count < sizeof(fake->events) / sizeof(fake->events[0]));
    fake->events[fake->event_count] = event;
    fake->values[fake->event_count] = value;
    fake->event_count++;
}

static bool fake_read(void *context, radar_config_values_t *out_values)
{
    fake_io_t *fake = context;
    const size_t index = fake->read_count++;
    record_event(fake, EVENT_READ, 0U);
    if (!fake->read_results[index]) {
        return false;
    }
    *out_values = fake->reads[index];
    return true;
}

static bool fake_apply(fake_io_t *fake, event_t event, uint16_t value)
{
    const size_t index = fake->apply_count++;
    record_event(fake, event, value);
    return fake->apply_results[index];
}

static bool fake_set_clear_timeout(void *context, uint16_t seconds)
{
    return fake_apply(context, EVENT_SET_CLEAR_TIMEOUT, seconds);
}

static bool fake_set_max_moving_gate(void *context, uint8_t gate)
{
    return fake_apply(context, EVENT_SET_MAX_MOVING_GATE, gate);
}

static bool fake_set_max_stationary_gate(void *context, uint8_t gate)
{
    return fake_apply(context, EVENT_SET_MAX_STATIONARY_GATE, gate);
}

static const radar_config_operations_t OPERATIONS = {
    fake_read,
    fake_set_clear_timeout,
    fake_set_max_moving_gate,
    fake_set_max_stationary_gate,
};

static fake_io_t successful_io(radar_config_values_t readback)
{
    fake_io_t fake = {0};
    fake.reads[0] = BASELINE;
    fake.reads[1] = readback;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.apply_results[0] = true;
    return fake;
}

static void assert_event(const fake_io_t *fake, size_t index,
                         event_t event, uint16_t value)
{
    assert(index < fake->event_count);
    assert(fake->events[index] == event);
    assert(fake->values[index] == value);
}

static void test_all_setter_routes_commit_only_matching_readback(void)
{
    const struct {
        radar_config_field_t field;
        uint32_t desired;
        event_t event;
    } cases[] = {
        {RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 12U, EVENT_SET_CLEAR_TIMEOUT},
        {RADAR_CONFIG_MAX_MOVING_GATE, 6U, EVENT_SET_MAX_MOVING_GATE},
        {RADAR_CONFIG_MAX_STATIONARY_GATE, 4U, EVENT_SET_MAX_STATIONARY_GATE},
    };

    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        radar_config_values_t readback = BASELINE;
        radar_config_values_t shadow = PRIOR_SHADOW;
        fake_io_t fake;
        radar_config_result_t result;

        if (cases[i].field == RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT) {
            readback.presence_clear_timeout_seconds = (uint16_t)cases[i].desired;
        } else if (cases[i].field == RADAR_CONFIG_MAX_MOVING_GATE) {
            readback.max_moving_gate = (uint8_t)cases[i].desired;
        } else {
            readback.max_stationary_gate = (uint8_t)cases[i].desired;
        }
        fake = successful_io(readback);
        result = radar_config_transaction_execute(
            &(radar_config_request_t){cases[i].field, cases[i].desired},
            &OPERATIONS, &fake, &shadow);

        assert(result == RADAR_CONFIG_RESULT_SUCCESS);
        assert(values_equal(&shadow, &readback));
        assert(fake.event_count == 3U);
        assert_event(&fake, 0U, EVENT_READ, 0U);
        assert_event(&fake, 1U, cases[i].event, (uint16_t)cases[i].desired);
        assert_event(&fake, 2U, EVENT_READ, 0U);
    }
}

static void test_invalid_requests_perform_no_io(void)
{
    const radar_config_request_t invalid[] = {
        {(radar_config_field_t)99, 1U},
        {RADAR_CONFIG_MAX_MOVING_GATE, 1U},
        {RADAR_CONFIG_MAX_MOVING_GATE, 9U},
        {RADAR_CONFIG_MAX_STATIONARY_GATE, 1U},
        {RADAR_CONFIG_MAX_STATIONARY_GATE, 9U},
        {RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 0x10000UL},
    };

    for (size_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        fake_io_t fake = {0};
        radar_config_values_t shadow = PRIOR_SHADOW;
        assert(radar_config_transaction_execute(&invalid[i], &OPERATIONS, &fake,
                                                &shadow) ==
               RADAR_CONFIG_RESULT_INVALID_REQUEST);
        assert(fake.event_count == 0U);
        assert(values_equal(&shadow, &PRIOR_SHADOW));
    }
}

static void test_baseline_read_failure_retains_shadow(void)
{
    fake_io_t fake = {0};
    radar_config_values_t shadow = PRIOR_SHADOW;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MAX_MOVING_GATE, 6U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED);
    assert(fake.event_count == 1U);
    assert_event(&fake, 0U, EVENT_READ, 0U);
    assert(values_equal(&shadow, &PRIOR_SHADOW));
}

static void test_setter_failure_rolls_back_and_publishes_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t final = BASELINE;
    radar_config_values_t shadow = PRIOR_SHADOW;
    final.max_stationary_gate = 6U;
    fake.reads[0] = BASELINE;
    fake.reads[1] = final;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.apply_results[0] = false;
    fake.apply_results[1] = true;

    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MAX_STATIONARY_GATE, 4U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_CONFIRMED);
    assert(fake.event_count == 4U);
    assert_event(&fake, 0U, EVENT_READ, 0U);
    assert_event(&fake, 1U, EVENT_SET_MAX_STATIONARY_GATE, 4U);
    assert_event(&fake, 2U, EVENT_SET_MAX_STATIONARY_GATE, 7U);
    assert_event(&fake, 3U, EVENT_READ, 0U);
    assert(values_equal(&shadow, &final));
}

static void test_readback_failure_rolls_back_then_requires_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t shadow = PRIOR_SHADOW;
    fake.reads[0] = BASELINE;
    fake.read_results[0] = true;
    fake.apply_results[0] = true;
    fake.apply_results[1] = true;

    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 15U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED);
    assert(fake.event_count == 5U);
    assert_event(&fake, 0U, EVENT_READ, 0U);
    assert_event(&fake, 1U, EVENT_SET_CLEAR_TIMEOUT, 15U);
    assert_event(&fake, 2U, EVENT_READ, 0U);
    assert_event(&fake, 3U, EVENT_SET_CLEAR_TIMEOUT, 5U);
    assert_event(&fake, 4U, EVENT_READ, 0U);
    assert(values_equal(&shadow, &PRIOR_SHADOW));
}

static void test_mismatch_and_rollback_failure_publish_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t mismatch = BASELINE;
    radar_config_values_t final = BASELINE;
    radar_config_values_t shadow = PRIOR_SHADOW;
    mismatch.max_moving_gate = 7U;
    final.max_moving_gate = 6U;
    fake.reads[0] = BASELINE;
    fake.reads[1] = mismatch;
    fake.reads[2] = final;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.read_results[2] = true;
    fake.apply_results[0] = true;
    fake.apply_results[1] = false;

    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MAX_MOVING_GATE, 6U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_CONFIRMED);
    assert(fake.event_count == 5U);
    assert_event(&fake, 0U, EVENT_READ, 0U);
    assert_event(&fake, 1U, EVENT_SET_MAX_MOVING_GATE, 6U);
    assert_event(&fake, 2U, EVENT_READ, 0U);
    assert_event(&fake, 3U, EVENT_SET_MAX_MOVING_GATE, 8U);
    assert_event(&fake, 4U, EVENT_READ, 0U);
    assert(values_equal(&shadow, &final));
}

int main(void)
{
    test_all_setter_routes_commit_only_matching_readback();
    test_invalid_requests_perform_no_io();
    test_baseline_read_failure_retains_shadow();
    test_setter_failure_rolls_back_and_publishes_final_readback();
    test_readback_failure_rolls_back_then_requires_final_readback();
    test_mismatch_and_rollback_failure_publish_final_readback();
    puts("All 6 radar configuration transaction tests passed.");
    return 0;
}
