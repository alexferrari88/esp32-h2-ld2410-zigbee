#include "radar_config_transaction.h"

#include <stddef.h>

static bool request_is_valid(const radar_config_request_t *request)
{
    if (request == NULL) {
        return false;
    }
    switch (request->field) {
        case RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT:
            return request->value >= 5U && request->value <= UINT16_MAX;
        case RADAR_CONFIG_MINIMUM_GATE:
        case RADAR_CONFIG_MAXIMUM_GATE:
            return request->value <= 13U;
        default:
            return false;
    }
}

static bool operations_are_valid(const radar_config_operations_t *operations)
{
    return operations != NULL && operations->read != NULL &&
           operations->write != NULL;
}

static radar_config_values_t requested_values(
    const radar_config_request_t *request,
    const radar_config_values_t *baseline)
{
    radar_config_values_t values = *baseline;
    switch (request->field) {
        case RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT:
            values.presence_clear_timeout_seconds = (uint16_t)request->value;
            break;
        case RADAR_CONFIG_MINIMUM_GATE:
            values.minimum_gate = (uint8_t)request->value;
            break;
        case RADAR_CONFIG_MAXIMUM_GATE:
            values.maximum_gate = (uint8_t)request->value;
            break;
        default:
            break;
    }
    return values;
}

static bool values_equal(const radar_config_values_t *left,
                         const radar_config_values_t *right)
{
    return left->presence_clear_timeout_seconds ==
               right->presence_clear_timeout_seconds &&
           left->minimum_gate == right->minimum_gate &&
           left->maximum_gate == right->maximum_gate &&
           left->out_polarity == right->out_polarity;
}

static radar_config_result_t rollback_and_confirm(
    const radar_config_operations_t *operations,
    void *context,
    const radar_config_values_t *baseline,
    radar_config_values_t *confirmed_shadow)
{
    radar_config_values_t final_values;

    (void)operations->write(context, baseline);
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
    radar_config_values_t desired;
    radar_config_values_t readback;

    if (!request_is_valid(request) || !operations_are_valid(operations) ||
        confirmed_shadow == NULL) {
        return RADAR_CONFIG_RESULT_INVALID_REQUEST;
    }
    if (!operations->read(operation_context, &baseline)) {
        return RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED;
    }
    desired = requested_values(request, &baseline);
    if (desired.minimum_gate > desired.maximum_gate) {
        return RADAR_CONFIG_RESULT_INVALID_REQUEST;
    }
    if (!operations->write(operation_context, &desired)) {
        return rollback_and_confirm(operations, operation_context, &baseline,
                                    confirmed_shadow);
    }
    if (operations->read(operation_context, &readback) &&
        values_equal(&readback, &desired)) {
        *confirmed_shadow = readback;
        return RADAR_CONFIG_RESULT_SUCCESS;
    }
    return rollback_and_confirm(operations, operation_context, &baseline,
                                confirmed_shadow);
}
