#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "ld2410_parser.h"

#define LD2410_UART UART_NUM_1
#define LD2410_RX_GPIO 10
#define LD2410_TX_GPIO 11
#define LD2410_BAUD_RATE 256000
#define UART_RX_BUFFER_SIZE 4096
#define UART_EVENT_QUEUE_LENGTH 20
#define UART_READ_CHUNK_SIZE 256
#define ACK_QUEUE_LENGTH 8
#define ACK_TIMEOUT_MS 750
#define COMMAND_RETRIES 3
#define SUMMARY_INTERVAL_US 1000000LL

static const char *TAG = "LD2410_DIAG";
static const uint8_t COMMAND_HEADER[4] = {0xFD, 0xFC, 0xFB, 0xFA};
static const uint8_t COMMAND_FOOTER[4] = {0x04, 0x03, 0x02, 0x01};

static QueueHandle_t s_uart_events;
static QueueHandle_t s_ack_events;
static ld2410_parser_t s_parser;
static bool s_have_state;
static uint8_t s_last_target_state;
static int64_t s_last_summary_us;
static int64_t s_last_valid_frame_us;

typedef struct {
    uint16_t command;
    uint16_t status;
} ack_event_t;

static const char *bool_text(bool value)
{
    return value ? "true" : "false";
}

static void parser_event(const ld2410_event_t *event, void *user_data)
{
    (void)user_data;
    s_last_valid_frame_us = esp_timer_get_time();

    if (event->type == LD2410_EVENT_ACK) {
        const ack_event_t ack = {
            .command = event->data.ack.command,
            .status = event->data.ack.status,
        };
        ESP_LOGI(TAG, "[LD2410] ACK command=0x%04x status=%u",
                 ack.command, ack.status);
        (void)xQueueSend(s_ack_events, &ack, 0);
        return;
    }

    const ld2410_periodic_data_t *state = &event->data.periodic;
    const int64_t now = esp_timer_get_time();
    if (!s_have_state || state->target_state != s_last_target_state) {
        ESP_LOGI(TAG,
                 "[LD2410] Presence: %s moving=%s stationary=%s state=%u",
                 bool_text(state->presence), bool_text(state->moving_target),
                 bool_text(state->stationary_target), state->target_state);
        s_have_state = true;
        s_last_target_state = state->target_state;
    }

    if (now - s_last_summary_us >= SUMMARY_INTERVAL_US) {
        const ld2410_parser_counters_t *counters = &s_parser.counters;
        ESP_LOGI(TAG,
                 "[LD2410] mode=%s moving=%ucm/%u stationary=%ucm/%u "
                 "detection=%ucm frames=%" PRIu32 " malformed=%" PRIu32
                 " dropped=%" PRIu32 " overflow=%" PRIu32,
                 state->engineering ? "engineering" : "normal",
                 state->moving_distance_cm, state->moving_energy,
                 state->stationary_distance_cm, state->stationary_energy,
                 state->detection_distance_cm, counters->valid_frames,
                 counters->malformed_frames, counters->dropped_bytes,
                 counters->overflows);
        if (state->engineering) {
            ESP_LOGI(TAG,
                     "[LD2410] gates moving_max=%u stationary_max=%u "
                     "move=[%u,%u,%u,%u,%u,%u,%u,%u,%u] "
                     "still=[%u,%u,%u,%u,%u,%u,%u,%u,%u]",
                     state->max_moving_gate, state->max_stationary_gate,
                     state->moving_gate_energy[0], state->moving_gate_energy[1],
                     state->moving_gate_energy[2], state->moving_gate_energy[3],
                     state->moving_gate_energy[4], state->moving_gate_energy[5],
                     state->moving_gate_energy[6], state->moving_gate_energy[7],
                     state->moving_gate_energy[8],
                     state->stationary_gate_energy[0],
                     state->stationary_gate_energy[1],
                     state->stationary_gate_energy[2],
                     state->stationary_gate_energy[3],
                     state->stationary_gate_energy[4],
                     state->stationary_gate_energy[5],
                     state->stationary_gate_energy[6],
                     state->stationary_gate_energy[7],
                     state->stationary_gate_energy[8]);
        }
        s_last_summary_us = now;
    }
}

static void uart_event_task(void *argument)
{
    (void)argument;
    uart_event_t event;
    uint8_t bytes[UART_READ_CHUNK_SIZE];

    for (;;) {
        if (xQueueReceive(s_uart_events, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (event.type) {
        case UART_DATA: {
            size_t remaining = event.size;
            while (remaining > 0U) {
                const size_t requested = remaining < sizeof(bytes) ? remaining : sizeof(bytes);
                const int count = uart_read_bytes(LD2410_UART, bytes, requested,
                                                  pdMS_TO_TICKS(20));
                if (count <= 0) {
                    break;
                }
                ld2410_parser_feed(&s_parser, bytes, (size_t)count);
                remaining -= (size_t)count;
            }
            break;
        }
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL:
            ESP_LOGE(TAG, "[LD2410] UART overflow; flushing and resynchronizing");
            uart_flush_input(LD2410_UART);
            xQueueReset(s_uart_events);
            ld2410_parser_clear_buffer(&s_parser);
            s_parser.counters.overflows++;
            break;
        case UART_BREAK:
            ESP_LOGW(TAG, "[LD2410] UART break detected");
            break;
        case UART_PARITY_ERR:
            ESP_LOGW(TAG, "[LD2410] UART parity error");
            break;
        case UART_FRAME_ERR:
            ESP_LOGW(TAG, "[LD2410] UART frame error");
            break;
        default:
            break;
        }
    }
}

static size_t build_command(uint8_t *frame, size_t capacity, uint16_t command,
                            const uint8_t *value, uint16_t value_length)
{
    const uint16_t payload_length = (uint16_t)(2U + value_length);
    const size_t frame_length = (size_t)payload_length + 10U;
    if (frame_length > capacity || (value == NULL && value_length != 0U)) {
        return 0U;
    }
    memcpy(frame, COMMAND_HEADER, sizeof(COMMAND_HEADER));
    frame[4] = (uint8_t)(payload_length & 0xFFU);
    frame[5] = (uint8_t)(payload_length >> 8U);
    frame[6] = (uint8_t)(command & 0xFFU);
    frame[7] = (uint8_t)(command >> 8U);
    if (value_length > 0U) {
        memcpy(frame + 8U, value, value_length);
    }
    memcpy(frame + 8U + value_length, COMMAND_FOOTER,
           sizeof(COMMAND_FOOTER));
    return frame_length;
}

static bool send_command_wait(uint16_t command, const uint8_t *value,
                              uint16_t value_length)
{
    uint8_t frame[32];
    const size_t frame_length = build_command(frame, sizeof(frame), command,
                                               value, value_length);
    const uint16_t expected_ack = (uint16_t)(command | 0x0100U);

    if (frame_length == 0U) {
        return false;
    }
    for (unsigned attempt = 1; attempt <= COMMAND_RETRIES; ++attempt) {
        ack_event_t ack;
        xQueueReset(s_ack_events);
        ESP_LOGI(TAG, "[LD2410] Sending command 0x%04x attempt %u",
                 command, attempt);
        if (uart_write_bytes(LD2410_UART, frame, frame_length) < 0 ||
            uart_wait_tx_done(LD2410_UART, pdMS_TO_TICKS(100)) != ESP_OK) {
            ESP_LOGW(TAG, "[LD2410] UART command transmit failed");
            continue;
        }
        const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(ACK_TIMEOUT_MS);
        do {
            const TickType_t now = xTaskGetTickCount();
            const TickType_t wait = deadline > now ? deadline - now : 0;
            if (xQueueReceive(s_ack_events, &ack, wait) != pdTRUE) {
                break;
            }
            if (ack.command == expected_ack) {
                if (ack.status == 0U) {
                    return true;
                }
                ESP_LOGW(TAG, "[LD2410] Command 0x%04x rejected status=%u",
                         command, ack.status);
                break;
            }
        } while (xTaskGetTickCount() < deadline);
        ESP_LOGW(TAG, "[LD2410] No successful ACK for command 0x%04x", command);
    }
    return false;
}

static bool enable_engineering_mode(void)
{
    static const uint8_t enable_value[2] = {0x01, 0x00};
    bool success = send_command_wait(0x00FFU, enable_value, sizeof(enable_value));
    if (success) {
        success = send_command_wait(0x0062U, NULL, 0U);
    }
    const bool exited_configuration = send_command_wait(0x00FEU, NULL, 0U);
    return success && exited_configuration;
}

void app_main(void)
{
    const uart_config_t config = {
        .baud_rate = LD2410_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_LOGI(TAG, "[LD2410] UART diagnostic starting RX=GPIO%d TX=GPIO%d baud=%d 8N1",
             LD2410_RX_GPIO, LD2410_TX_GPIO, LD2410_BAUD_RATE);
    s_ack_events = xQueueCreate(ACK_QUEUE_LENGTH, sizeof(ack_event_t));
    ESP_ERROR_CHECK(s_ack_events == NULL ? ESP_ERR_NO_MEM : ESP_OK);
    ld2410_parser_init(&s_parser, parser_event, NULL);
    ESP_ERROR_CHECK(uart_driver_install(LD2410_UART, UART_RX_BUFFER_SIZE, 0,
                                        UART_EVENT_QUEUE_LENGTH, &s_uart_events, 0));
    ESP_ERROR_CHECK(uart_param_config(LD2410_UART, &config));
    ESP_ERROR_CHECK(uart_set_pin(LD2410_UART, LD2410_TX_GPIO, LD2410_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    BaseType_t created = xTaskCreate(uart_event_task, "ld2410_uart", 4096, NULL,
                                     10, NULL);
    ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);

    vTaskDelay(pdMS_TO_TICKS(500));
    if (enable_engineering_mode()) {
        ESP_LOGI(TAG, "[LD2410] Engineering mode enabled and acknowledged");
    } else {
        ESP_LOGW(TAG, "[LD2410] Engineering-mode command failed; continuing with normal frames");
    }

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        const int64_t silence_us = esp_timer_get_time() - s_last_valid_frame_us;
        if (s_last_valid_frame_us == 0 || silence_us > 3000000LL) {
            ESP_LOGE(TAG,
                     "[LD2410] No valid radar frame for %.1f seconds "
                     "(valid=%" PRIu32 " malformed=%" PRIu32 ")",
                     (double)silence_us / 1000000.0,
                     s_parser.counters.valid_frames,
                     s_parser.counters.malformed_frames);
        }
    }
}
