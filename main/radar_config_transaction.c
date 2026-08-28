#include "radar_config_transaction.h"

#include <stddef.h>

static bool request_is_valid(const radar_config_request_t *request)
{
    if (request == NULL) {
        return false;
    }
    switch (request->field) {
        case RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT:
            return request->value <= UINT16_MAX;
        case RADAR_CONFIG_MAX_MOVING_GATE:
        case RADAR_CONFIG_MAX_STATIONARY_GATE:
            return request->value >= 2U && request->value <= 8U;
        default:
            return false;
    }
}

static bool operations_are_valid(const radar_config_operations_t *operations)
{
    return operations != NULL && operations->read != NULL &&
           operations->set_presence_clear_timeout != NULL &&
           operations->set_max_moving_gate != NULL &&
           operations->set_max_stationary_gate != NULL;
}

static bool apply_value(const radar_config_request_t *request,
                        const radar_config_operations_t *operations,
                        void *context,
                        uint32_t value)
{
    switch (request->field) {
        case RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT:
            return operations->set_presence_clear_timeout(context,
                                                          (uint16_t)value);
        case RADAR_CONFIG_MAX_MOVING_GATE:
            return operations->set_max_moving_gate(context, (uint8_t)value);
        case RADAR_CONFIG_MAX_STATIONARY_GATE:
            return operations->set_max_stationary_gate(context, (uint8_t)value);
        default:
            return false;
    }
}

static uint32_t selected_value(const radar_config_request_t *request,
                               const radar_config_values_t *values)
{
    switch (request->field) {
        case RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT:
            return values->presence_clear_timeout_seconds;
        case RADAR_CONFIG_MAX_MOVING_GATE:
            return values->max_moving_gate;
        case RADAR_CONFIG_MAX_STATIONARY_GATE:
            return values->max_stationary_gate;
        default:
            return 0U;
    }
}

static radar_config_result_t rollback_and_confirm(
    const radar_config_request_t *request,
    const radar_config_operations_t *operations,
    void *context,
    const radar_config_values_t *baseline,
    radar_config_values_t *confirmed_shadow)
{
    radar_config_values_t final_values;

    (void)apply_value(request, operations, context,
                      selected_value(request, baseline));
    if (!operations->read(context, &final_values)) {
        return RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED;
    }
    *confirmed_shadow = final_values;
    return RADAR_CONFIG_RESULT_FAILED_CONFIRMED;
}

radar_config_result_t radar_config_transaction_execute(
    const radar_config_request_t *request,
    const radar_config_operations_t *operations,
    void *operation_context,
    radar_config_values_t *confirmed_shadow)
{
    radar_config_values_t baseline;
    radar_config_values_t readback;

    if (!request_is_valid(request) || !operations_are_valid(operations) ||
        confirmed_shadow == NULL) {
        return RADAR_CONFIG_RESULT_INVALID_REQUEST;
    }
    if (!operations->read(operation_context, &baseline)) {
        return RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED;
    }
    if (!apply_value(request, operations, operation_context, request->value)) {
        return rollback_and_confirm(request, operations, operation_context,
                                    &baseline, confirmed_shadow);
    }
    if (operations->read(operation_context, &readback) &&
        selected_value(request, &readback) == request->value) {
        *confirmed_shadow = readback;
        return RADAR_CONFIG_RESULT_SUCCESS;
    }
    return rollback_and_confirm(request, operations, operation_context,
                                &baseline, confirmed_shadow);
}
