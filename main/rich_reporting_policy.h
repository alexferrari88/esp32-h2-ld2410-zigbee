#ifndef RICH_REPORTING_POLICY_H
#define RICH_REPORTING_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#define RICH_DISTANCE_UNAVAILABLE UINT16_MAX
#define RICH_DISTANCE_CHANGE_CM 25U
#define RICH_ENERGY_CHANGE 5U
#define RICH_MEASUREMENT_MIN_INTERVAL_MS 5000U
#define RICH_MEASUREMENT_MAX_INTERVAL_MS 300000U
#define RICH_TARGET_STABLE_INTERVAL_MS 1000U

#define RICH_REPORT_MOVING_TARGET       (1UL << 0U)
#define RICH_REPORT_STATIONARY_TARGET   (1UL << 1U)
#define RICH_REPORT_MOVING_DISTANCE     (1UL << 2U)
#define RICH_REPORT_STATIONARY_DISTANCE (1UL << 3U)
#define RICH_REPORT_DETECTION_DISTANCE  (1UL << 4U)
#define RICH_REPORT_MOVING_ENERGY       (1UL << 5U)
#define RICH_REPORT_STATIONARY_ENERGY   (1UL << 6U)
#define RICH_REPORT_MEASUREMENTS \
    (RICH_REPORT_MOVING_DISTANCE | RICH_REPORT_STATIONARY_DISTANCE | \
     RICH_REPORT_DETECTION_DISTANCE | RICH_REPORT_MOVING_ENERGY | \
     RICH_REPORT_STATIONARY_ENERGY)
#define RICH_REPORT_ALL \
    (RICH_REPORT_MOVING_TARGET | RICH_REPORT_STATIONARY_TARGET | \
     RICH_REPORT_MEASUREMENTS)

typedef struct {
    bool presence;
    bool moving_target;
    bool stationary_target;
    uint16_t moving_distance_cm;
    uint16_t stationary_distance_cm;
    uint16_t detection_distance_cm;
    uint8_t moving_energy;
    uint8_t stationary_energy;
} rich_radar_sample_t;

typedef struct {
    bool moving_target;
    bool stationary_target;
    uint16_t moving_distance_cm;
    uint16_t stationary_distance_cm;
    uint16_t detection_distance_cm;
    uint8_t moving_energy;
    uint8_t stationary_energy;
} rich_reporting_values_t;

typedef struct {
    uint32_t report_mask;
    rich_reporting_values_t values;
} rich_reporting_result_t;

typedef struct {
    bool initialized;
    bool presence;
    bool moving_pending;
    bool moving_pending_value;
    bool stationary_pending;
    bool stationary_pending_value;
    rich_reporting_values_t reported;
    uint32_t moving_pending_since_ms;
    uint32_t stationary_pending_since_ms;
    uint32_t reported_at_ms[7];
} rich_reporting_policy_t;

void rich_reporting_policy_init(rich_reporting_policy_t *policy);
rich_reporting_result_t rich_reporting_policy_on_sample(
    rich_reporting_policy_t *policy,
    uint32_t now_ms,
    const rich_radar_sample_t *sample);

#endif
