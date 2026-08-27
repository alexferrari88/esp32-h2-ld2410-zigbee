#ifndef RADAR_POLICY_H
#define RADAR_POLICY_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool presence;
    bool moving_target;
    bool stationary_target;
    uint16_t moving_distance_cm;
    uint16_t stationary_distance_cm;
} radar_sample_t;

typedef struct {
    bool occupancy_changed;
    bool occupancy;
    bool radar_online;
    uint16_t moving_distance_cm;
    uint16_t stationary_distance_cm;
} radar_policy_result_t;

typedef struct {
    uint32_t offline_timeout_ms;
    uint32_t last_sample_ms;
    bool has_sample;
    bool radar_online;
    bool occupancy;
} radar_policy_t;

void radar_policy_init(radar_policy_t *policy, uint32_t offline_timeout_ms);
radar_policy_result_t radar_policy_on_sample(radar_policy_t *policy,
                                             uint32_t now_ms,
                                             const radar_sample_t *sample);
radar_policy_result_t radar_policy_poll(radar_policy_t *policy, uint32_t now_ms);

#endif
