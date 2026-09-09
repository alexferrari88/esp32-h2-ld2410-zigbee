#include "rich_reporting_policy.h"

#include <assert.h>
#include <stdio.h>

static rich_radar_sample_t clear_sample(void)
{
    const rich_radar_sample_t sample = {0};
    return sample;
}

static void test_initial_clear_reports_normalized_state(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    const rich_reporting_result_t result =
        rich_reporting_policy_on_sample(&policy, 10U, &(rich_radar_sample_t){0});

    assert(result.report_mask == RICH_REPORT_ALL);
    assert(!result.values.moving_target);
    assert(!result.values.stationary_target);
    assert(result.values.moving_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(result.values.stationary_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(result.values.detection_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(result.values.moving_energy == 0U);
    assert(result.values.stationary_energy == 0U);
}

static void test_target_transition_requires_stability(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = clear_sample();
    (void)rich_reporting_policy_on_sample(&policy, 0U, &sample);

    sample.presence = true;
    sample.moving_target = true;
    sample.moving_distance_cm = 175U;
    sample.detection_distance_cm = 180U;
    sample.moving_energy = 44U;
    assert(rich_reporting_policy_on_sample(&policy, 100U, &sample).report_mask ==
           RICH_REPORT_DETECTION_DISTANCE);
    assert(rich_reporting_policy_on_sample(
               &policy, 100U + RICH_TARGET_STABLE_INTERVAL_MS - 1U, &sample)
               .report_mask == 0U);
    const rich_reporting_result_t result = rich_reporting_policy_on_sample(
        &policy, 100U + RICH_TARGET_STABLE_INTERVAL_MS, &sample);

    const uint32_t expected = RICH_REPORT_MOVING_TARGET |
                              RICH_REPORT_MOVING_DISTANCE |
                              RICH_REPORT_MOVING_ENERGY;
    assert(result.report_mask == expected);
    assert(result.values.moving_distance_cm == 175U);
    assert(result.values.stationary_distance_cm == RICH_DISTANCE_UNAVAILABLE);
}

static void test_brief_target_chatter_is_suppressed(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = clear_sample();
    (void)rich_reporting_policy_on_sample(&policy, 0U, &sample);

    sample.presence = true;
    sample.moving_target = true;
    sample.moving_distance_cm = 80U;
    sample.detection_distance_cm = 80U;
    sample.moving_energy = 30U;
    const rich_reporting_result_t occupied =
        rich_reporting_policy_on_sample(&policy, 100U, &sample);
    assert(occupied.report_mask == RICH_REPORT_DETECTION_DISTANCE);
    assert(occupied.values.moving_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(occupied.values.moving_energy == 0U);

    sample.moving_target = false;
    assert(rich_reporting_policy_on_sample(&policy, 300U, &sample).report_mask == 0U);
    assert(rich_reporting_policy_on_sample(&policy, 800U, &sample).report_mask == 0U);
}

static void test_measurements_are_thresholded_and_throttled(void)
{
    assert(RICH_MEASUREMENT_MIN_INTERVAL_MS == 5000U);
    assert(RICH_MEASUREMENT_MAX_INTERVAL_MS == 300000U);

    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = {
        .presence = true,
        .moving_target = true,
        .moving_distance_cm = 100U,
        .detection_distance_cm = 100U,
        .moving_energy = 50U,
    };
    (void)rich_reporting_policy_on_sample(&policy, 0U, &sample);

    sample.moving_distance_cm = 150U;
    sample.detection_distance_cm = 150U;
    sample.moving_energy = 60U;
    assert(rich_reporting_policy_on_sample(
               &policy, RICH_MEASUREMENT_MIN_INTERVAL_MS / 2U, &sample)
               .report_mask == 0U);

    sample.moving_distance_cm = 120U;
    sample.detection_distance_cm = 120U;
    sample.moving_energy = 54U;
    assert(rich_reporting_policy_on_sample(
               &policy, RICH_MEASUREMENT_MIN_INTERVAL_MS - 1U, &sample)
               .report_mask == 0U);

    sample.moving_distance_cm = 125U;
    sample.detection_distance_cm = 125U;
    sample.moving_energy = 55U;
    const uint32_t mask = rich_reporting_policy_on_sample(
                              &policy, RICH_MEASUREMENT_MIN_INTERVAL_MS, &sample)
                              .report_mask;
    assert(mask == (RICH_REPORT_MOVING_DISTANCE |
                    RICH_REPORT_DETECTION_DISTANCE |
                    RICH_REPORT_MOVING_ENERGY));
}

static void test_clear_suppresses_stale_values_after_stability(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = {
        .presence = true,
        .moving_target = true,
        .moving_distance_cm = 300U,
        .detection_distance_cm = 320U,
        .moving_energy = 70U,
    };
    (void)rich_reporting_policy_on_sample(&policy, 0U, &sample);

    sample.presence = false;
    sample.moving_target = false;
    sample.moving_distance_cm = 300U;
    sample.detection_distance_cm = 320U;
    sample.moving_energy = 70U;
    const rich_reporting_result_t presence_clear =
        rich_reporting_policy_on_sample(&policy, 10U, &sample);
    assert(presence_clear.report_mask == RICH_REPORT_DETECTION_DISTANCE);
    assert(presence_clear.values.detection_distance_cm ==
           RICH_DISTANCE_UNAVAILABLE);
    const rich_reporting_result_t result = rich_reporting_policy_on_sample(
        &policy, 10U + RICH_TARGET_STABLE_INTERVAL_MS, &sample);

    assert(result.report_mask == (RICH_REPORT_MOVING_TARGET |
                                  RICH_REPORT_MOVING_DISTANCE |
                                  RICH_REPORT_MOVING_ENERGY));
    assert(result.values.moving_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(result.values.detection_distance_cm == RICH_DISTANCE_UNAVAILABLE);
    assert(result.values.moving_energy == 0U);
}

static void test_stationary_target_is_independent(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = clear_sample();
    (void)rich_reporting_policy_on_sample(&policy, 0U, &sample);

    sample.presence = true;
    sample.stationary_target = true;
    sample.stationary_distance_cm = 240U;
    sample.detection_distance_cm = 240U;
    sample.stationary_energy = 33U;
    const rich_reporting_result_t presence =
        rich_reporting_policy_on_sample(&policy, 50U, &sample);
    assert(presence.report_mask == RICH_REPORT_DETECTION_DISTANCE);
    const rich_reporting_result_t result =
        rich_reporting_policy_on_sample(&policy,
                                        50U + RICH_TARGET_STABLE_INTERVAL_MS,
                                        &sample);

    assert((result.report_mask & RICH_REPORT_STATIONARY_TARGET) != 0U);
    assert((result.report_mask & RICH_REPORT_STATIONARY_DISTANCE) != 0U);
    assert((result.report_mask & RICH_REPORT_STATIONARY_ENERGY) != 0U);
    assert((result.report_mask & RICH_REPORT_MOVING_DISTANCE) == 0U);
    assert(result.values.moving_distance_cm == RICH_DISTANCE_UNAVAILABLE);
}

static void test_measurements_receive_maximum_refresh(void)
{
    rich_reporting_policy_t policy;
    rich_reporting_policy_init(&policy);
    rich_radar_sample_t sample = clear_sample();
    (void)rich_reporting_policy_on_sample(&policy, 100U, &sample);
    assert(rich_reporting_policy_on_sample(
               &policy, 100U + RICH_MEASUREMENT_MAX_INTERVAL_MS - 1U, &sample)
               .report_mask == 0U);
    const uint32_t mask = rich_reporting_policy_on_sample(
                              &policy, 100U + RICH_MEASUREMENT_MAX_INTERVAL_MS,
                              &sample)
                              .report_mask;
    assert(mask == RICH_REPORT_MEASUREMENTS);
}

int main(void)
{
    test_initial_clear_reports_normalized_state();
    test_target_transition_requires_stability();
    test_brief_target_chatter_is_suppressed();
    test_measurements_are_thresholded_and_throttled();
    test_clear_suppresses_stale_values_after_stability();
    test_stationary_target_is_independent();
    test_measurements_receive_maximum_refresh();
    puts("rich_reporting_policy: all 7 tests passed");
    return 0;
}
