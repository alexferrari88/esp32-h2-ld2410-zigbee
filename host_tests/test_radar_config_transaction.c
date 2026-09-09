#include "radar_config_transaction.h"

#include <assert.h>
#include <stdio.h>

typedef enum { EVENT_READ = 0, EVENT_WRITE } event_t;

typedef struct {
    radar_config_values_t reads[3];
    bool read_results[3];
    bool write_results[2];
    event_t events[5];
    radar_config_values_t written[5];
    size_t read_count;
    size_t write_count;
    size_t event_count;
} fake_io_t;

static const radar_config_values_t BASELINE = {5U, 1U, 13U, 1U};
static const radar_config_values_t PRIOR_SHADOW = {9U, 2U, 8U, 0U};

static bool values_equal(const radar_config_values_t *left,
                         const radar_config_values_t *right)
{
    return left->presence_clear_timeout_seconds ==
               right->presence_clear_timeout_seconds &&
           left->minimum_gate == right->minimum_gate &&
           left->maximum_gate == right->maximum_gate &&
           left->out_polarity == right->out_polarity;
}

static void record_event(fake_io_t *fake, event_t event,
                         const radar_config_values_t *values)
{
    assert(fake->event_count < sizeof(fake->events) / sizeof(fake->events[0]));
    fake->events[fake->event_count] = event;
    if (values != NULL) {
        fake->written[fake->event_count] = *values;
    }
    fake->event_count++;
}

static bool fake_read(void *context, radar_config_values_t *out_values)
{
    fake_io_t *fake = context;
    const size_t index = fake->read_count++;
    record_event(fake, EVENT_READ, NULL);
    if (!fake->read_results[index]) {
        return false;
    }
    *out_values = fake->reads[index];
    return true;
}

static bool fake_write(void *context, const radar_config_values_t *values)
{
    fake_io_t *fake = context;
    const size_t index = fake->write_count++;
    record_event(fake, EVENT_WRITE, values);
    return fake->write_results[index];
}

static const radar_config_operations_t OPERATIONS = {
    .read = fake_read,
    .write = fake_write,
};

static fake_io_t successful_io(radar_config_values_t readback)
{
    fake_io_t fake = {0};
    fake.reads[0] = BASELINE;
    fake.reads[1] = readback;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.write_results[0] = true;
    return fake;
}

static void test_all_routes_write_complete_configuration(void)
{
    const struct {
        radar_config_field_t field;
        uint32_t desired;
    } cases[] = {
        {RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 12U},
        {RADAR_CONFIG_MINIMUM_GATE, 6U},
        {RADAR_CONFIG_MAXIMUM_GATE, 4U},
    };
    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        radar_config_values_t desired = BASELINE;
        radar_config_values_t shadow = PRIOR_SHADOW;
        if (cases[i].field == RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT) {
            desired.presence_clear_timeout_seconds = (uint16_t)cases[i].desired;
        } else if (cases[i].field == RADAR_CONFIG_MINIMUM_GATE) {
            desired.minimum_gate = (uint8_t)cases[i].desired;
        } else {
            desired.maximum_gate = (uint8_t)cases[i].desired;
        }
        fake_io_t fake = successful_io(desired);
        assert(radar_config_transaction_execute(
                   &(radar_config_request_t){cases[i].field, cases[i].desired},
                   &OPERATIONS, &fake, &shadow) == RADAR_CONFIG_RESULT_SUCCESS);
        assert(fake.event_count == 3U);
        assert(fake.events[0] == EVENT_READ);
        assert(fake.events[1] == EVENT_WRITE);
        assert(values_equal(&fake.written[1], &desired));
        assert(fake.events[2] == EVENT_READ);
        assert(values_equal(&shadow, &desired));
    }
}

static void test_invalid_requests_perform_no_io(void)
{
    const radar_config_request_t invalid[] = {
        {(radar_config_field_t)99, 1U},
        {RADAR_CONFIG_MINIMUM_GATE, 14U},
        {RADAR_CONFIG_MINIMUM_GATE, 255U},
        {RADAR_CONFIG_MAXIMUM_GATE, 14U},
        {RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 4U},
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
               &(radar_config_request_t){RADAR_CONFIG_MINIMUM_GATE, 6U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED);
    assert(fake.event_count == 1U);
    assert(values_equal(&shadow, &PRIOR_SHADOW));
}

static void test_write_failure_rolls_back_and_publishes_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t final = BASELINE;
    radar_config_values_t shadow = PRIOR_SHADOW;
    final.maximum_gate = 6U;
    fake.reads[0] = BASELINE;
    fake.reads[1] = final;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.write_results[0] = false;
    fake.write_results[1] = true;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MAXIMUM_GATE, 4U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_CONFIRMED);
    assert(fake.event_count == 4U);
    assert(fake.written[1].maximum_gate == 4U);
    assert(values_equal(&fake.written[2], &BASELINE));
    assert(values_equal(&shadow, &final));
}

static void test_readback_failure_rolls_back_then_requires_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t shadow = PRIOR_SHADOW;
    fake.reads[0] = BASELINE;
    fake.read_results[0] = true;
    fake.write_results[0] = true;
    fake.write_results[1] = true;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 15U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED);
    assert(fake.event_count == 5U);
    assert(fake.written[1].presence_clear_timeout_seconds == 15U);
    assert(values_equal(&fake.written[3], &BASELINE));
    assert(values_equal(&shadow, &PRIOR_SHADOW));
}

static void test_mismatch_and_rollback_failure_publish_final_readback(void)
{
    fake_io_t fake = {0};
    radar_config_values_t mismatch = BASELINE;
    radar_config_values_t final = BASELINE;
    radar_config_values_t shadow = PRIOR_SHADOW;
    mismatch.minimum_gate = 7U;
    final.minimum_gate = 6U;
    fake.reads[0] = BASELINE;
    fake.reads[1] = mismatch;
    fake.reads[2] = final;
    fake.read_results[0] = true;
    fake.read_results[1] = true;
    fake.read_results[2] = true;
    fake.write_results[0] = true;
    fake.write_results[1] = false;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MINIMUM_GATE, 6U},
               &OPERATIONS, &fake, &shadow) ==
           RADAR_CONFIG_RESULT_FAILED_CONFIRMED);
    assert(fake.event_count == 5U);
    assert(fake.written[1].minimum_gate == 6U);
    assert(values_equal(&fake.written[3], &BASELINE));
    assert(values_equal(&shadow, &final));
}

static void test_inverted_range_does_not_write(void)
{
    fake_io_t fake = {0};
    radar_config_values_t shadow = PRIOR_SHADOW;
    fake.reads[0] = BASELINE;
    fake.read_results[0] = true;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_MAXIMUM_GATE, 0U},
               &OPERATIONS, &fake, &shadow) == RADAR_CONFIG_RESULT_INVALID_REQUEST);
    assert(fake.read_count == 1U && fake.write_count == 0U);
    assert(values_equal(&shadow, &PRIOR_SHADOW));
}

static void test_polarity_mismatch_requires_rollback(void)
{
    radar_config_values_t desired = BASELINE;
    desired.presence_clear_timeout_seconds = 6U;
    fake_io_t fake = successful_io(desired);
    fake.reads[1].out_polarity = 0U;
    fake.reads[2] = BASELINE;
    fake.read_results[2] = true;
    fake.write_results[1] = true;
    radar_config_values_t shadow = PRIOR_SHADOW;
    assert(radar_config_transaction_execute(
               &(radar_config_request_t){RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT, 6U},
               &OPERATIONS, &fake, &shadow) == RADAR_CONFIG_RESULT_FAILED_CONFIRMED);
    assert(fake.write_count == 2U);
    assert(fake.written[1].out_polarity == BASELINE.out_polarity);
    assert(values_equal(&shadow, &BASELINE));
}

int main(void)
{
    test_all_routes_write_complete_configuration();
    test_invalid_requests_perform_no_io();
    test_baseline_read_failure_retains_shadow();
    test_write_failure_rolls_back_and_publishes_final_readback();
    test_readback_failure_rolls_back_then_requires_final_readback();
    test_mismatch_and_rollback_failure_publish_final_readback();
    test_inverted_range_does_not_write();
    test_polarity_mismatch_requires_rollback();
    puts("All 8 radar configuration transaction tests passed.");
    return 0;
}
