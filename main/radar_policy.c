#include "radar_policy.h"

#include <string.h>

void radar_policy_init(radar_policy_t *policy, uint32_t offline_timeout_ms)
{
    memset(policy, 0, sizeof(*policy));
    policy->offline_timeout_ms = offline_timeout_ms;
}

radar_policy_result_t radar_policy_on_sample(radar_policy_t *policy,
                                             uint32_t now_ms,
                                             const radar_sample_t *sample)
{
    radar_policy_result_t result = {
        .occupancy_changed = sample->presence != policy->occupancy,
        .occupancy = sample->presence,
        .radar_online = true,
        .moving_distance_cm = sample->moving_target ? sample->moving_distance_cm : 0,
        .stationary_distance_cm = sample->stationary_target ? sample->stationary_distance_cm : 0,
    };
    policy->has_sample = true;
    policy->radar_online = true;
    policy->last_sample_ms = now_ms;
    policy->occupancy = sample->presence;
    return result;
}

radar_policy_result_t radar_policy_poll(radar_policy_t *policy, uint32_t now_ms)
{
    const bool timed_out = policy->radar_online && policy->has_sample &&
                           (uint32_t)(now_ms - policy->last_sample_ms) >= policy->offline_timeout_ms;
    radar_policy_result_t result = {
        .occupancy_changed = timed_out && policy->occupancy,
        .occupancy = timed_out ? false : policy->occupancy,
        .radar_online = timed_out ? false : policy->radar_online,
    };
    if (timed_out) {
        policy->radar_online = false;
        policy->occupancy = false;
    }
    return result;
}
