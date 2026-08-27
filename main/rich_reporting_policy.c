#include "rich_reporting_policy.h"

#include <string.h>

enum {
    FIELD_MOVING_TARGET = 0,
    FIELD_STATIONARY_TARGET,
    FIELD_MOVING_DISTANCE,
    FIELD_STATIONARY_DISTANCE,
    FIELD_DETECTION_DISTANCE,
    FIELD_MOVING_ENERGY,
    FIELD_STATIONARY_ENERGY,
};

static uint16_t absolute_difference_u16(uint16_t left, uint16_t right)
{
    return left >= right ? (uint16_t)(left - right) : (uint16_t)(right - left);
}

static uint8_t absolute_difference_u8(uint8_t left, uint8_t right)
{
    return left >= right ? (uint8_t)(left - right) : (uint8_t)(right - left);
}

static rich_reporting_values_t normalize(const rich_radar_sample_t *sample)
{
    const rich_reporting_values_t values = {
        .moving_target = sample->moving_target,
        .stationary_target = sample->stationary_target,
        .moving_distance_cm = sample->moving_target
                                  ? sample->moving_distance_cm
                                  : RICH_DISTANCE_UNAVAILABLE,
        .stationary_distance_cm = sample->stationary_target
                                      ? sample->stationary_distance_cm
                                      : RICH_DISTANCE_UNAVAILABLE,
        .detection_distance_cm = sample->presence
                                     ? sample->detection_distance_cm
                                     : RICH_DISTANCE_UNAVAILABLE,
        .moving_energy = sample->moving_target ? sample->moving_energy : 0U,
        .stationary_energy = sample->stationary_target
                                 ? sample->stationary_energy
                                 : 0U,
    };
    return values;
}

static bool measurement_due(uint32_t now_ms, uint32_t reported_at_ms,
                            bool meaningful_change)
{
    const uint32_t elapsed = now_ms - reported_at_ms;
    return elapsed >= RICH_MEASUREMENT_MAX_INTERVAL_MS ||
           (meaningful_change && elapsed >= RICH_MEASUREMENT_MIN_INTERVAL_MS);
}

static bool stable_target_value(uint32_t now_ms, bool observed, bool reported,
                                bool *pending, bool *pending_value,
                                uint32_t *pending_since_ms, bool *changed)
{
    *changed = false;
    if (observed == reported) {
        *pending = false;
        return reported;
    }
    if (!*pending || *pending_value != observed) {
        *pending = true;
        *pending_value = observed;
        *pending_since_ms = now_ms;
        return reported;
    }
    if ((uint32_t)(now_ms - *pending_since_ms) <
        RICH_TARGET_STABLE_INTERVAL_MS) {
        return reported;
    }
    *pending = false;
    *changed = true;
    return observed;
}

static void mark_reported(rich_reporting_policy_t *policy,
                          const rich_reporting_values_t *values,
                          uint32_t now_ms,
                          uint32_t mask)
{
    if ((mask & RICH_REPORT_MOVING_TARGET) != 0U) {
        policy->reported.moving_target = values->moving_target;
        policy->reported_at_ms[FIELD_MOVING_TARGET] = now_ms;
    }
    if ((mask & RICH_REPORT_STATIONARY_TARGET) != 0U) {
        policy->reported.stationary_target = values->stationary_target;
        policy->reported_at_ms[FIELD_STATIONARY_TARGET] = now_ms;
    }
    if ((mask & RICH_REPORT_MOVING_DISTANCE) != 0U) {
        policy->reported.moving_distance_cm = values->moving_distance_cm;
        policy->reported_at_ms[FIELD_MOVING_DISTANCE] = now_ms;
    }
    if ((mask & RICH_REPORT_STATIONARY_DISTANCE) != 0U) {
        policy->reported.stationary_distance_cm = values->stationary_distance_cm;
        policy->reported_at_ms[FIELD_STATIONARY_DISTANCE] = now_ms;
    }
    if ((mask & RICH_REPORT_DETECTION_DISTANCE) != 0U) {
        policy->reported.detection_distance_cm = values->detection_distance_cm;
        policy->reported_at_ms[FIELD_DETECTION_DISTANCE] = now_ms;
    }
    if ((mask & RICH_REPORT_MOVING_ENERGY) != 0U) {
        policy->reported.moving_energy = values->moving_energy;
        policy->reported_at_ms[FIELD_MOVING_ENERGY] = now_ms;
    }
    if ((mask & RICH_REPORT_STATIONARY_ENERGY) != 0U) {
        policy->reported.stationary_energy = values->stationary_energy;
        policy->reported_at_ms[FIELD_STATIONARY_ENERGY] = now_ms;
    }
}

void rich_reporting_policy_init(rich_reporting_policy_t *policy)
{
    if (policy != NULL) {
        memset(policy, 0, sizeof(*policy));
    }
}

rich_reporting_result_t rich_reporting_policy_on_sample(
    rich_reporting_policy_t *policy,
    uint32_t now_ms,
    const rich_radar_sample_t *sample)
{
    rich_reporting_result_t result = {0};
    if (policy == NULL || sample == NULL) {
        return result;
    }
    if (!policy->initialized) {
        result.values = normalize(sample);
        result.report_mask = RICH_REPORT_ALL;
        policy->initialized = true;
        policy->presence = sample->presence;
        mark_reported(policy, &result.values, now_ms, result.report_mask);
        return result;
    }

    bool moving_changed;
    bool stationary_changed;
    rich_radar_sample_t stable_sample = *sample;
    stable_sample.moving_target = stable_target_value(
        now_ms, sample->moving_target, policy->reported.moving_target,
        &policy->moving_pending, &policy->moving_pending_value,
        &policy->moving_pending_since_ms, &moving_changed);
    stable_sample.stationary_target = stable_target_value(
        now_ms, sample->stationary_target, policy->reported.stationary_target,
        &policy->stationary_pending, &policy->stationary_pending_value,
        &policy->stationary_pending_since_ms, &stationary_changed);
    result.values = normalize(&stable_sample);

    if (policy->moving_pending) {
        result.values.moving_distance_cm = policy->reported.moving_distance_cm;
        result.values.moving_energy = policy->reported.moving_energy;
    }
    if (policy->stationary_pending) {
        result.values.stationary_distance_cm =
            policy->reported.stationary_distance_cm;
        result.values.stationary_energy = policy->reported.stationary_energy;
    }

    if (moving_changed) {
        result.report_mask |= RICH_REPORT_MOVING_TARGET |
                              RICH_REPORT_MOVING_DISTANCE |
                              RICH_REPORT_MOVING_ENERGY;
    }
    if (stationary_changed) {
        result.report_mask |= RICH_REPORT_STATIONARY_TARGET |
                              RICH_REPORT_STATIONARY_DISTANCE |
                              RICH_REPORT_STATIONARY_ENERGY;
    }
    if (sample->presence != policy->presence) {
        result.report_mask |= RICH_REPORT_DETECTION_DISTANCE;
        policy->presence = sample->presence;
    }

    if ((result.report_mask & RICH_REPORT_MOVING_DISTANCE) == 0U &&
        measurement_due(now_ms, policy->reported_at_ms[FIELD_MOVING_DISTANCE],
                        absolute_difference_u16(result.values.moving_distance_cm,
                                                policy->reported.moving_distance_cm) >=
                            RICH_DISTANCE_CHANGE_CM)) {
        result.report_mask |= RICH_REPORT_MOVING_DISTANCE;
    }
    if ((result.report_mask & RICH_REPORT_STATIONARY_DISTANCE) == 0U &&
        measurement_due(now_ms, policy->reported_at_ms[FIELD_STATIONARY_DISTANCE],
                        absolute_difference_u16(result.values.stationary_distance_cm,
                                                policy->reported.stationary_distance_cm) >=
                            RICH_DISTANCE_CHANGE_CM)) {
        result.report_mask |= RICH_REPORT_STATIONARY_DISTANCE;
    }
    if ((result.report_mask & RICH_REPORT_DETECTION_DISTANCE) == 0U &&
        measurement_due(now_ms, policy->reported_at_ms[FIELD_DETECTION_DISTANCE],
                        absolute_difference_u16(result.values.detection_distance_cm,
                                                policy->reported.detection_distance_cm) >=
                            RICH_DISTANCE_CHANGE_CM)) {
        result.report_mask |= RICH_REPORT_DETECTION_DISTANCE;
    }
    if ((result.report_mask & RICH_REPORT_MOVING_ENERGY) == 0U &&
        measurement_due(now_ms, policy->reported_at_ms[FIELD_MOVING_ENERGY],
                        absolute_difference_u8(result.values.moving_energy,
                                               policy->reported.moving_energy) >=
                            RICH_ENERGY_CHANGE)) {
        result.report_mask |= RICH_REPORT_MOVING_ENERGY;
    }
    if ((result.report_mask & RICH_REPORT_STATIONARY_ENERGY) == 0U &&
        measurement_due(now_ms, policy->reported_at_ms[FIELD_STATIONARY_ENERGY],
                        absolute_difference_u8(result.values.stationary_energy,
                                               policy->reported.stationary_energy) >=
                            RICH_ENERGY_CHANGE)) {
        result.report_mask |= RICH_REPORT_STATIONARY_ENERGY;
    }

    mark_reported(policy, &result.values, now_ms, result.report_mask);
    return result;
}
