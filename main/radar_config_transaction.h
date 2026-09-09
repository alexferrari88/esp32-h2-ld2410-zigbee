#ifndef RADAR_CONFIG_TRANSACTION_H
#define RADAR_CONFIG_TRANSACTION_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT = 0,
    RADAR_CONFIG_MINIMUM_GATE,
    RADAR_CONFIG_MAXIMUM_GATE,
} radar_config_field_t;

typedef struct {
    uint16_t presence_clear_timeout_seconds;
    uint8_t minimum_gate;
    uint8_t maximum_gate;
    uint8_t out_polarity;
} radar_config_values_t;

typedef struct {
    radar_config_field_t field;
    uint32_t value;
} radar_config_request_t;

typedef struct {
    bool (*read)(void *context, radar_config_values_t *out_values);
    bool (*write)(void *context, const radar_config_values_t *values);
} radar_config_operations_t;

typedef enum {
    RADAR_CONFIG_RESULT_SUCCESS = 0,
    RADAR_CONFIG_RESULT_FAILED_CONFIRMED,
    RADAR_CONFIG_RESULT_FAILED_UNCONFIRMED,
    RADAR_CONFIG_RESULT_INVALID_REQUEST,
} radar_config_result_t;

/* Executes one synchronous read/write/read transaction through injected I/O.
 * Call this from a worker task, never from the radar UART callback. On failure,
 * rollback is best-effort and a final readback is mandatory. confirmed_shadow
 * changes only after a successful hardware readback. */
radar_config_result_t radar_config_transaction_execute(
    const radar_config_request_t *request,
    const radar_config_operations_t *operations,
    void *operation_context,
    radar_config_values_t *confirmed_shadow);

#ifdef __cplusplus
}
#endif

#endif
