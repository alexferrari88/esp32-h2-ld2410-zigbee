#include "radar_policy.h"

#include <assert.h>
#include <stdio.h>

static radar_sample_t sample(bool presence)
{
    radar_sample_t value = {
        .presence = presence,
        .moving_target = false,
        .stationary_target = false,
        .moving_distance_cm = 0,
        .stationary_distance_cm = 0,
    };
    return value;
}

static void test_duplicate_occupancy_is_not_reported(void)
{
    radar_policy_t policy;
    radar_policy_init(&policy, 1000);

    radar_sample_t occupied = sample(true);
    radar_policy_result_t first = radar_policy_on_sample(&policy, 10, &occupied);
    radar_policy_result_t duplicate = radar_policy_on_sample(&policy, 20, &occupied);

    assert(first.occupancy_changed);
    assert(first.occupancy);
    assert(!duplicate.occupancy_changed);
    assert(duplicate.occupancy);
}

static void test_occupancy_transitions_are_immediate(void)
{
    radar_policy_t policy;
    radar_policy_init(&policy, 1000);
    radar_sample_t occupied = sample(true);
    radar_sample_t clear = sample(false);

    radar_policy_result_t enter = radar_policy_on_sample(&policy, 10, &occupied);
    radar_policy_result_t leave = radar_policy_on_sample(&policy, 11, &clear);

    assert(enter.occupancy_changed && enter.occupancy);
    assert(leave.occupancy_changed && !leave.occupancy);
}

static void test_radar_timeout_clears_occupancy_once(void)
{
    radar_policy_t policy;
    radar_policy_init(&policy, 1000);
    radar_sample_t occupied = sample(true);
    (void)radar_policy_on_sample(&policy, 100, &occupied);

    radar_policy_result_t before = radar_policy_poll(&policy, 1099);
    radar_policy_result_t timeout = radar_policy_poll(&policy, 1100);
    radar_policy_result_t after = radar_policy_poll(&policy, 1200);

    assert(before.radar_online);
    assert(before.occupancy);
    assert(!before.occupancy_changed);
    assert(!timeout.radar_online);
    assert(!timeout.occupancy);
    assert(timeout.occupancy_changed);
    assert(!after.occupancy_changed);
}

static void test_inactive_target_distances_are_suppressed(void)
{
    radar_policy_t policy;
    radar_policy_init(&policy, 1000);
    radar_sample_t stale = {
        .presence = true,
        .moving_target = false,
        .stationary_target = false,
        .moving_distance_cm = 321,
        .stationary_distance_cm = 654,
    };

    radar_policy_result_t result = radar_policy_on_sample(&policy, 1, &stale);

    assert(result.moving_distance_cm == 0);
    assert(result.stationary_distance_cm == 0);
}

static void test_active_target_distances_are_retained_independently(void)
{
    radar_policy_t policy;
    radar_policy_init(&policy, 1000);
    radar_sample_t moving = {
        .presence = true,
        .moving_target = true,
        .stationary_target = false,
        .moving_distance_cm = 321,
        .stationary_distance_cm = 654,
    };

    radar_policy_result_t result = radar_policy_on_sample(&policy, 1, &moving);

    assert(result.moving_distance_cm == 321);
    assert(result.stationary_distance_cm == 0);
}

int main(void)
{
    test_duplicate_occupancy_is_not_reported();
    test_occupancy_transitions_are_immediate();
    test_radar_timeout_clears_occupancy_once();
    test_inactive_target_distances_are_suppressed();
    test_active_target_distances_are_retained_independently();
    puts("radar_policy: all tests passed");
    return 0;
}
