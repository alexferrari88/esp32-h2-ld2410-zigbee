#include "ld2410.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ld2410_driver_core.h"

#define LD2410_UART_READ_CHUNK_SIZE 256U
#define LD2410_UART_POLL_MS 100U
#define LD2410_TX_TIMEOUT_MS 100U
#define LD2410_DESTROY_TIMEOUT_MS 1000U

static const char *TAG = "ld2410";

struct ld2410_driver {
    ld2410_config_t config;
    QueueHandle_t uart_events;
    QueueHandle_t ack_events;
    SemaphoreHandle_t command_mutex;
    SemaphoreHandle_t state_mutex;
    TaskHandle_t uart_task;
    ld2410_parser_t parser;
    ld2410_parser_counters_t parser_counters;
    ld2410_link_state_t link;
    ld2410_periodic_data_t latest_state;
    TaskHandle_t session_owner;
    unsigned session_depth;
    volatile bool stopping;
};

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void notify_state(struct ld2410_driver *driver,
                         const ld2410_state_event_t *event)
{
    if (driver->config.state_callback != NULL) {
        driver->config.state_callback(event, driver->config.callback_user_data);
    }
}

static void parser_callback(const ld2410_event_t *event, void *user_data)
{
    struct ld2410_driver *driver = user_data;
    if (event->type == LD2410_EVENT_ACK) {
        (void)xQueueSend(driver->ack_events, &event->data.ack, 0);
        return;
    }

    ld2410_state_event_t state_event;
    ld2410_link_transition_t transition;
    xSemaphoreTake(driver->state_mutex, portMAX_DELAY);
    driver->latest_state = event->data.periodic;
    transition = ld2410_link_on_valid_frame(&driver->link, now_ms());
    state_event = (ld2410_state_event_t){
        .type = LD2410_STATE_SAMPLE,
        .online = true,
        .last_valid_frame_ms = driver->link.last_valid_frame_ms,
        .data = driver->latest_state,
    };
    xSemaphoreGive(driver->state_mutex);
    if (transition == LD2410_LINK_BECAME_ONLINE) {
        ESP_LOGI(TAG, "Radar online; valid periodic frames resumed");
    }
    notify_state(driver, &state_event);
}

static void recover_uart_overflow(struct ld2410_driver *driver)
{
    ESP_LOGW(TAG, "UART overflow; flushing input and resynchronizing parser");
    uart_flush_input(driver->config.uart_port);
    xQueueReset(driver->uart_events);
    ld2410_parser_clear_buffer(&driver->parser);
    driver->parser.counters.overflows++;
    xSemaphoreTake(driver->state_mutex, portMAX_DELAY);
    driver->parser_counters = driver->parser.counters;
    xSemaphoreGive(driver->state_mutex);
}

static void poll_link(struct ld2410_driver *driver)
{
    ld2410_state_event_t event;
    bool went_offline = false;
    xSemaphoreTake(driver->state_mutex, portMAX_DELAY);
    if (ld2410_link_poll(&driver->link, now_ms()) == LD2410_LINK_BECAME_OFFLINE) {
        event = (ld2410_state_event_t){
            .type = LD2410_STATE_OFFLINE,
            .online = false,
            .last_valid_frame_ms = driver->link.last_valid_frame_ms,
            .data = driver->latest_state,
        };
        went_offline = true;
    }
    xSemaphoreGive(driver->state_mutex);
    if (went_offline) {
        ESP_LOGW(TAG, "Radar offline; no valid periodic frame within %" PRIu32 " ms",
                 driver->config.offline_timeout_ms);
        notify_state(driver, &event);
    }
}

static void uart_task(void *argument)
{
    struct ld2410_driver *driver = argument;
    uint8_t bytes[LD2410_UART_READ_CHUNK_SIZE];
    uart_event_t event;

    while (!driver->stopping) {
        if (xQueueReceive(driver->uart_events, &event,
                          pdMS_TO_TICKS(LD2410_UART_POLL_MS)) == pdTRUE) {
            if (event.type == UART_DATA) {
                size_t remaining = event.size;
                while (remaining > 0U) {
                    const size_t requested = remaining < sizeof(bytes)
                                                 ? remaining
                                                 : sizeof(bytes);
                    const int count = uart_read_bytes(driver->config.uart_port,
                                                      bytes, requested, 0);
                    if (count <= 0) {
                        break;
                    }
                    ld2410_parser_feed(&driver->parser, bytes, (size_t)count);
                    xSemaphoreTake(driver->state_mutex, portMAX_DELAY);
                    driver->parser_counters = driver->parser.counters;
                    xSemaphoreGive(driver->state_mutex);
                    remaining -= (size_t)count;
                }
            } else if (event.type == UART_FIFO_OVF ||
                       event.type == UART_BUFFER_FULL) {
                recover_uart_overflow(driver);
            } else if (event.type == UART_BREAK ||
                       event.type == UART_PARITY_ERR ||
                       event.type == UART_FRAME_ERR) {
                ESP_LOGW(TAG, "UART error event: %d", (int)event.type);
            }
        }
        poll_link(driver);
    }
    driver->uart_task = NULL;
    vTaskDelete(NULL);
}

static void drain_ack_queue(struct ld2410_driver *driver)
{
    ld2410_ack_data_t ignored;
    while (xQueueReceive(driver->ack_events, &ignored, 0) == pdTRUE) {
    }
}

static esp_err_t command_locked(struct ld2410_driver *driver,
                                uint16_t command,
                                const uint8_t *value,
                                size_t value_length,
                                ld2410_ack_data_t *out_ack)
{
    uint8_t frame[LD2410_MAX_COMMAND_FRAME_SIZE];
    const size_t frame_length = ld2410_build_command_frame(
        frame, sizeof(frame), command, value, value_length);
    if (driver->config.ld2412 &&
        (command == LD2410_COMMAND_SET_PARAMETERS ||
         command == LD2410_COMMAND_READ_PARAMETERS ||
         command == LD2410_COMMAND_SET_SENSITIVITY)) return ESP_ERR_NOT_SUPPORTED;
    if (frame_length == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    for (unsigned attempt = 1U; attempt <= driver->config.command_attempts; ++attempt) {
        ld2410_command_outcome_t outcome = LD2410_COMMAND_TRANSPORT_ERROR;
        drain_ack_queue(driver);
        const int written = uart_write_bytes(driver->config.uart_port,
                                             frame, frame_length);
        if (written == (int)frame_length &&
            uart_wait_tx_done(driver->config.uart_port,
                              pdMS_TO_TICKS(LD2410_TX_TIMEOUT_MS)) == ESP_OK) {
            const TickType_t started = xTaskGetTickCount();
            const TickType_t timeout = pdMS_TO_TICKS(driver->config.command_timeout_ms);
            outcome = LD2410_COMMAND_TIMEOUT;
            do {
                ld2410_ack_data_t ack;
                const TickType_t elapsed = xTaskGetTickCount() - started;
                const TickType_t remaining = elapsed < timeout ? timeout - elapsed : 0;
                if (xQueueReceive(driver->ack_events, &ack, remaining) != pdTRUE) {
                    break;
                }
                if (ack.command != (uint16_t)(command | 0x0100U)) {
                    continue;
                }
                if (ack.status != 0U) {
                    outcome = LD2410_COMMAND_REJECTED;
                    break;
                }
                if (out_ack != NULL) {
                    *out_ack = ack;
                }
                return ESP_OK;
            } while ((xTaskGetTickCount() - started) < timeout);
        }
        if (!ld2410_command_should_retry(outcome, attempt,
                                         driver->config.command_attempts)) {
            return outcome == LD2410_COMMAND_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
        }
        ESP_LOGW(TAG, "Command 0x%04x retry %u/%u", command, attempt + 1U,
                 driver->config.command_attempts);
    }
    return ESP_FAIL;
}

static esp_err_t finish_session(struct ld2410_driver *driver, esp_err_t operation)
{
    const esp_err_t end_result = ld2410_configuration_end(driver);
    return operation != ESP_OK ? operation : end_result;
}

static esp_err_t set_single_parameter(struct ld2410_driver *driver,
                                      uint16_t parameter, uint32_t setting)
{
    uint8_t value[6];
    const ld2410_parameter_write_t parameter_write = {
        .parameter = parameter,
        .value = setting,
    };
    const size_t length = ld2410_build_parameter_values(
        value, sizeof(value), &parameter_write, 1U);
    esp_err_t error = ld2410_configuration_begin(driver);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(driver, LD2410_COMMAND_SET_PARAMETERS,
                           value, length, NULL);
    return finish_session(driver, error);
}

esp_err_t ld2410_create(const ld2410_config_t *config,
                        ld2410_handle_t *out_handle)
{
    struct ld2410_driver *driver;
    uart_config_t uart_config;
    esp_err_t error;

    if (config == NULL || out_handle == NULL || config->baud_rate <= 0 ||
        config->uart_rx_buffer_size == 0U || config->uart_event_queue_length == 0U ||
        config->ack_queue_length == 0U || config->task_stack_size == 0U ||
        config->offline_timeout_ms == 0U || config->command_timeout_ms == 0U ||
        config->command_attempts == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_handle = NULL;
    driver = calloc(1U, sizeof(*driver));
    if (driver == NULL) {
        return ESP_ERR_NO_MEM;
    }
    driver->config = *config;
    driver->command_mutex = xSemaphoreCreateRecursiveMutex();
    driver->state_mutex = xSemaphoreCreateMutex();
    driver->ack_events = xQueueCreate(config->ack_queue_length,
                                      sizeof(ld2410_ack_data_t));
    if (driver->command_mutex == NULL || driver->state_mutex == NULL ||
        driver->ack_events == NULL) {
        error = ESP_ERR_NO_MEM;
        goto fail;
    }
    if (config->ld2412) {
        ld2410_parser_init_ld2412(&driver->parser, parser_callback, driver);
    } else {
        ld2410_parser_init(&driver->parser, parser_callback, driver);
    }
    ld2410_link_state_init(&driver->link, config->offline_timeout_ms);
    uart_config = (uart_config_t){
        .baud_rate = config->baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    error = uart_driver_install(config->uart_port, config->uart_rx_buffer_size, 0,
                                config->uart_event_queue_length,
                                &driver->uart_events, 0);
    if (error != ESP_OK) {
        goto fail;
    }
    error = uart_param_config(config->uart_port, &uart_config);
    if (error != ESP_OK) {
        goto fail_uart;
    }
    error = uart_set_pin(config->uart_port, config->tx_gpio, config->rx_gpio,
                         UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (error != ESP_OK) {
        goto fail_uart;
    }
    if (xTaskCreate(uart_task, "ld2410_uart", config->task_stack_size, driver,
                    config->task_priority, &driver->uart_task) != pdPASS) {
        error = ESP_ERR_NO_MEM;
        goto fail_uart;
    }
    *out_handle = driver;
    return ESP_OK;

fail_uart:
    (void)uart_driver_delete(config->uart_port);
fail:
    if (driver->ack_events != NULL) {
        vQueueDelete(driver->ack_events);
    }
    if (driver->state_mutex != NULL) {
        vSemaphoreDelete(driver->state_mutex);
    }
    if (driver->command_mutex != NULL) {
        vSemaphoreDelete(driver->command_mutex);
    }
    free(driver);
    return error;
}

esp_err_t ld2410_destroy(ld2410_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTakeRecursive(handle->command_mutex, portMAX_DELAY);
    handle->stopping = true;
    for (uint32_t waited = 0U;
         handle->uart_task != NULL && waited < LD2410_DESTROY_TIMEOUT_MS;
         waited += LD2410_UART_POLL_MS) {
        vTaskDelay(pdMS_TO_TICKS(LD2410_UART_POLL_MS));
    }
    if (handle->uart_task != NULL) {
        xSemaphoreGiveRecursive(handle->command_mutex);
        return ESP_ERR_TIMEOUT;
    }
    (void)uart_driver_delete(handle->config.uart_port);
    xSemaphoreGiveRecursive(handle->command_mutex);
    vQueueDelete(handle->ack_events);
    vSemaphoreDelete(handle->state_mutex);
    vSemaphoreDelete(handle->command_mutex);
    free(handle);
    return ESP_OK;
}

bool ld2410_is_online(ld2410_handle_t handle)
{
    bool online = false;
    if (handle != NULL) {
        xSemaphoreTake(handle->state_mutex, portMAX_DELAY);
        online = handle->link.online;
        xSemaphoreGive(handle->state_mutex);
    }
    return online;
}

uint32_t ld2410_last_valid_frame_ms(ld2410_handle_t handle)
{
    uint32_t timestamp = 0U;
    if (handle != NULL) {
        xSemaphoreTake(handle->state_mutex, portMAX_DELAY);
        timestamp = handle->link.last_valid_frame_ms;
        xSemaphoreGive(handle->state_mutex);
    }
    return timestamp;
}

esp_err_t ld2410_get_latest_state(ld2410_handle_t handle,
                                  ld2410_periodic_data_t *out_state)
{
    if (handle == NULL || out_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(handle->state_mutex, portMAX_DELAY);
    if (!handle->link.has_valid_frame) {
        xSemaphoreGive(handle->state_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    *out_state = handle->latest_state;
    xSemaphoreGive(handle->state_mutex);
    return ESP_OK;
}

esp_err_t ld2410_get_parser_counters(ld2410_handle_t handle,
                                     ld2410_parser_counters_t *out_counters)
{
    if (handle == NULL || out_counters == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(handle->state_mutex, portMAX_DELAY);
    *out_counters = handle->parser_counters;
    xSemaphoreGive(handle->state_mutex);
    return ESP_OK;
}

esp_err_t ld2410_configuration_begin(ld2410_handle_t handle)
{
    static const uint8_t enable[] = {0x01U, 0x00U};
    esp_err_t error;
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTakeRecursive(handle->command_mutex, portMAX_DELAY);
    if (handle->session_depth != 0U) {
        if (handle->session_owner != xTaskGetCurrentTaskHandle()) {
            xSemaphoreGiveRecursive(handle->command_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        handle->session_depth++;
        return ESP_OK;
    }
    error = command_locked(handle, LD2410_COMMAND_ENTER_CONFIGURATION,
                           enable, sizeof(enable), NULL);
    if (error != ESP_OK) {
        xSemaphoreGiveRecursive(handle->command_mutex);
        return error;
    }
    handle->session_owner = xTaskGetCurrentTaskHandle();
    handle->session_depth = 1U;
    return ESP_OK;
}

esp_err_t ld2410_configuration_end(ld2410_handle_t handle)
{
    esp_err_t error = ESP_OK;
    if (handle == NULL || handle->session_depth == 0U ||
        handle->session_owner != xTaskGetCurrentTaskHandle()) {
        return ESP_ERR_INVALID_STATE;
    }
    handle->session_depth--;
    if (handle->session_depth == 0U) {
        error = command_locked(handle, LD2410_COMMAND_EXIT_CONFIGURATION,
                               NULL, 0U, NULL);
        handle->session_owner = NULL;
    }
    xSemaphoreGiveRecursive(handle->command_mutex);
    return error;
}

esp_err_t ld2410_set_engineering_mode(ld2410_handle_t handle, bool enabled)
{
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, enabled ? LD2410_COMMAND_ENABLE_ENGINEERING
                                          : LD2410_COMMAND_DISABLE_ENGINEERING,
                           NULL, 0U, NULL);
    return finish_session(handle, error);
}

esp_err_t ld2410_read_parameters(ld2410_handle_t handle,
                                 ld2410_parameters_t *out_parameters)
{
    ld2410_ack_data_t ack;
    esp_err_t error;
    if (out_parameters == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_READ_PARAMETERS,
                           NULL, 0U, &ack);
    if (error == ESP_OK && !ld2410_decode_parameters_ack(&ack, out_parameters)) {
        error = ESP_ERR_INVALID_RESPONSE;
    }
    return finish_session(handle, error);
}

esp_err_t ld2410_read_firmware_version(ld2410_handle_t handle,
                                       ld2410_firmware_version_t *out_version)
{
    ld2410_ack_data_t ack;
    esp_err_t error;
    if (out_version == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_READ_FIRMWARE,
                           NULL, 0U, &ack);
    if (error == ESP_OK && !ld2410_decode_firmware_ack(&ack, out_version)) {
        error = ESP_ERR_INVALID_RESPONSE;
    }
    return finish_session(handle, error);
}

esp_err_t ld2410_set_parameters(ld2410_handle_t handle,
                                uint8_t max_moving_gate,
                                uint8_t max_stationary_gate,
                                uint16_t presence_clear_timeout_seconds)
{
    const ld2410_parameter_write_t parameters[] = {
        {.parameter = 0x0000U, .value = max_moving_gate},
        {.parameter = 0x0001U, .value = max_stationary_gate},
        {.parameter = 0x0002U, .value = presence_clear_timeout_seconds},
    };
    uint8_t value[18];
    size_t length;
    esp_err_t error;
    if (handle == NULL || !ld2410_max_gate_is_valid(max_moving_gate) ||
        !ld2410_max_gate_is_valid(max_stationary_gate)) {
        return ESP_ERR_INVALID_ARG;
    }
    length = ld2410_build_parameter_values(
        value, sizeof(value), parameters,
        sizeof(parameters) / sizeof(parameters[0]));
    if (length == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }
    error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_SET_PARAMETERS,
                           value, length, NULL);
    return finish_session(handle, error);
}

esp_err_t ld2410_set_max_moving_gate(ld2410_handle_t handle, uint8_t gate)
{
    return handle == NULL || !ld2410_max_gate_is_valid(gate)
               ? ESP_ERR_INVALID_ARG
               : set_single_parameter(handle, 0x0000U, gate);
}

esp_err_t ld2410_set_max_stationary_gate(ld2410_handle_t handle, uint8_t gate)
{
    return handle == NULL || !ld2410_max_gate_is_valid(gate)
               ? ESP_ERR_INVALID_ARG
               : set_single_parameter(handle, 0x0001U, gate);
}

esp_err_t ld2410_set_presence_clear_timeout(ld2410_handle_t handle,
                                            uint16_t seconds)
{
    return handle == NULL ? ESP_ERR_INVALID_ARG
                          : set_single_parameter(handle, 0x0002U, seconds);
}

esp_err_t ld2410_set_gate_sensitivity(ld2410_handle_t handle,
                                      uint8_t gate,
                                      uint8_t moving_sensitivity,
                                      uint8_t stationary_sensitivity)
{
    uint8_t value[18];
    const ld2410_parameter_write_t parameters[] = {
        {.parameter = 0x0000U, .value = gate},
        {.parameter = 0x0001U, .value = moving_sensitivity},
        {.parameter = 0x0002U, .value = stationary_sensitivity},
    };
    size_t length;
    esp_err_t error;
    if (handle == NULL || !ld2410_gate_is_valid(gate) ||
        !ld2410_sensitivity_is_valid(moving_sensitivity) ||
        !ld2410_sensitivity_is_valid(stationary_sensitivity)) {
        return ESP_ERR_INVALID_ARG;
    }
    error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    length = ld2410_build_parameter_values(
        value, sizeof(value), parameters, sizeof(parameters) / sizeof(parameters[0]));
    error = command_locked(handle, LD2410_COMMAND_SET_SENSITIVITY,
                           value, length, NULL);
    return finish_session(handle, error);
}

esp_err_t ld2410_set_bluetooth_enabled(ld2410_handle_t handle, bool enabled)
{
    const uint8_t value[] = {enabled ? 0x01U : 0x00U, 0x00U};
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_BLUETOOTH,
                           value, sizeof(value), NULL);
    return finish_session(handle, error);
}

esp_err_t ld2410_factory_reset(ld2410_handle_t handle)
{
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_FACTORY_RESET, NULL, 0U, NULL);
    return finish_session(handle, error);
}

esp_err_t ld2410_restart(ld2410_handle_t handle)
{
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) {
        return error;
    }
    error = command_locked(handle, LD2410_COMMAND_RESTART, NULL, 0U, NULL);
    if (error == ESP_OK) {
        /* The radar restarts immediately after acknowledging this command, so
         * no exit-configuration ACK can be expected. Release the owned session
         * locally and let the periodic-frame timeout/online transition reflect
         * the restart. */
        handle->session_depth = 0U;
        handle->session_owner = NULL;
        xSemaphoreGiveRecursive(handle->command_mutex);
        return ESP_OK;
    }
    return finish_session(handle, error);
}

esp_err_t ld2412_read_basic_config(ld2410_handle_t handle, ld2412_basic_config_t *config)
{
    if (handle == NULL || !handle->config.ld2412 || config == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) return error;
    ld2410_ack_data_t ack;
    error = command_locked(handle, LD2412_COMMAND_READ_BASIC, NULL, 0U, &ack);
    if (error == ESP_OK && !ld2412_decode_basic_config(&ack, config))
        error = ESP_ERR_INVALID_RESPONSE;
    return finish_session(handle, error);
}

esp_err_t ld2412_write_basic_config(ld2410_handle_t handle, const ld2412_basic_config_t *config)
{
    uint8_t value[5];
    if (handle == NULL || !handle->config.ld2412 ||
        !ld2412_encode_basic_config(config, value)) return ESP_ERR_INVALID_ARG;
    esp_err_t error = ld2410_configuration_begin(handle);
    if (error != ESP_OK) return error;
    error = command_locked(handle, LD2412_COMMAND_SET_BASIC, value, sizeof(value), NULL);
    return finish_session(handle, error);
}
