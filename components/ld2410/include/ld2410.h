#ifndef LD2410_H
#define LD2410_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/uart.h"
#include "esp_err.h"
#include "ld2410_driver_core.h"
#include "ld2410_parser.h"
#include "ld2412_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ld2410_driver *ld2410_handle_t;

typedef enum {
    LD2410_STATE_SAMPLE = 0,
    LD2410_STATE_OFFLINE
} ld2410_state_event_type_t;

typedef struct {
    ld2410_state_event_type_t type;
    bool online;
    uint32_t last_valid_frame_ms;
    ld2410_periodic_data_t data;
} ld2410_state_event_t;

typedef void (*ld2410_state_callback_t)(const ld2410_state_event_t *event,
                                        void *user_data);

typedef struct {
    uart_port_t uart_port;
    bool ld2412;
    int tx_gpio;
    int rx_gpio;
    int baud_rate;
    size_t uart_rx_buffer_size;
    unsigned uart_event_queue_length;
    unsigned ack_queue_length;
    unsigned task_stack_size;
    unsigned task_priority;
    uint32_t offline_timeout_ms;
    uint32_t command_timeout_ms;
    unsigned command_attempts;
    ld2410_state_callback_t state_callback;
    void *callback_user_data;
} ld2410_config_t;

#define LD2410_CONFIG_DEFAULT() { \
    .uart_port = UART_NUM_1, \
    .tx_gpio = 11, \
    .rx_gpio = 10, \
    .baud_rate = 256000, \
    .uart_rx_buffer_size = 1024U, \
    .uart_event_queue_length = 20U, \
    .ack_queue_length = 8U, \
    .task_stack_size = 4096U, \
    .task_priority = 6U, \
    .offline_timeout_ms = 3000U, \
    .command_timeout_ms = 750U, \
    .command_attempts = 3U, \
    .state_callback = NULL, \
    .callback_user_data = NULL, \
}

esp_err_t ld2410_create(const ld2410_config_t *config,
                        ld2410_handle_t *out_handle);
esp_err_t ld2410_destroy(ld2410_handle_t handle);

bool ld2410_is_online(ld2410_handle_t handle);
uint32_t ld2410_last_valid_frame_ms(ld2410_handle_t handle);
esp_err_t ld2410_get_latest_state(ld2410_handle_t handle,
                                  ld2410_periodic_data_t *out_state);
esp_err_t ld2410_get_parser_counters(ld2410_handle_t handle,
                                     ld2410_parser_counters_t *out_counters);

/* A begin/end pair serializes a multi-command configuration session. The same
 * task must call end. Individual operations below create their own session and
 * are safe to call concurrently from ordinary application tasks. */
esp_err_t ld2410_configuration_begin(ld2410_handle_t handle);
esp_err_t ld2410_configuration_end(ld2410_handle_t handle);
esp_err_t ld2410_set_engineering_mode(ld2410_handle_t handle, bool enabled);
esp_err_t ld2410_read_parameters(ld2410_handle_t handle,
                                 ld2410_parameters_t *out_parameters);
esp_err_t ld2410_set_parameters(ld2410_handle_t handle,
                                uint8_t max_moving_gate,
                                uint8_t max_stationary_gate,
                                uint16_t presence_clear_timeout_seconds);
esp_err_t ld2410_read_firmware_version(ld2410_handle_t handle,
                                       ld2410_firmware_version_t *out_version);
esp_err_t ld2410_set_max_moving_gate(ld2410_handle_t handle, uint8_t gate);
esp_err_t ld2410_set_max_stationary_gate(ld2410_handle_t handle, uint8_t gate);
esp_err_t ld2410_set_presence_clear_timeout(ld2410_handle_t handle,
                                            uint16_t seconds);
esp_err_t ld2410_set_gate_sensitivity(ld2410_handle_t handle,
                                      uint8_t gate,
                                      uint8_t moving_sensitivity,
                                      uint8_t stationary_sensitivity);
esp_err_t ld2410_set_bluetooth_enabled(ld2410_handle_t handle, bool enabled);
esp_err_t ld2410_factory_reset(ld2410_handle_t handle);
esp_err_t ld2410_restart(ld2410_handle_t handle);

esp_err_t ld2412_read_basic_config(ld2410_handle_t handle, ld2412_basic_config_t *config);
esp_err_t ld2412_write_basic_config(ld2410_handle_t handle, const ld2412_basic_config_t *config);

#ifdef __cplusplus
}
#endif

#endif
