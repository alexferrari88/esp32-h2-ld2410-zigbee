#include <stdbool.h>
#include <stdint.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "ezbee/zcl/cluster/custom.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "ld2410.h"
#include "nvs_flash.h"
#include "radar_config_transaction.h"
#include "radar_policy.h"
#include "radar_zigbee_contract.h"
#include "rich_reporting_policy.h"

#define OCCUPANCY_ENDPOINT 1
#define RADAR_OFFLINE_TIMEOUT_MS 3000U
#define RADAR_POLICY_QUEUE_SIZE 8U
#define RADAR_PUBLISH_TASK_STACK_SIZE 3072U
#define RADAR_CONFIG_QUEUE_SIZE 8U
#define RADAR_CONFIG_TASK_STACK_SIZE 4096U
#define STEERING_RETRY_MS 5000U
#define ZIGBEE_MAX_CHILDREN 10
#define ZIGBEE_CHANNEL_MASK 0x07FFF800UL

static const char *TAG = "occupancy";
static const uint8_t MANUFACTURER_NAME[] = "\x04" "Alex";
static const uint8_t MODEL_IDENTIFIER[] = "\x10" "ESP32-H2-LD2410C";
static const uint8_t SW_BUILD_ID[] = "\x05" "0.2.0";

static QueueHandle_t s_radar_policy_queue;
static QueueHandle_t s_radar_config_queue;
static ld2410_handle_t s_radar;
static TimerHandle_t s_commission_retry_timer;
static radar_policy_t s_policy;
static rich_reporting_policy_t s_rich_policy;
static portMUX_TYPE s_policy_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_config_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_zigbee_ready;
static bool s_config_local_attribute_update;
static bool s_config_confirmed_valid;
static radar_config_values_t s_config_confirmed;

typedef struct {
    radar_policy_result_t occupancy;
    rich_reporting_result_t rich;
} radar_publish_update_t;

static bool s_attr_moving_target;
static bool s_attr_stationary_target;
static uint16_t s_attr_moving_distance = RICH_DISTANCE_UNAVAILABLE;
static uint16_t s_attr_stationary_distance = RICH_DISTANCE_UNAVAILABLE;
static uint16_t s_attr_detection_distance = RICH_DISTANCE_UNAVAILABLE;
static uint8_t s_attr_moving_energy;
static uint8_t s_attr_stationary_energy;
static uint16_t s_attr_presence_clear_timeout;
static uint8_t s_attr_minimum_gate;
static uint8_t s_attr_maximum_gate;

static radar_config_values_t config_values_from_parameters(
    const ld2412_basic_config_t *parameters)
{
    const radar_config_values_t values = {
        .presence_clear_timeout_seconds =
            parameters->timeout_seconds,
        .minimum_gate = parameters->minimum_gate,
        .maximum_gate = parameters->maximum_gate,
        .out_polarity = parameters->out_polarity,
    };
    return values;
}

static bool get_confirmed_config(radar_config_values_t *out_values)
{
    bool valid;
    portENTER_CRITICAL(&s_config_lock);
    valid = s_config_confirmed_valid;
    if (valid) {
        *out_values = s_config_confirmed;
    }
    portEXIT_CRITICAL(&s_config_lock);
    return valid;
}

static void store_confirmed_config(const radar_config_values_t *values)
{
    portENTER_CRITICAL(&s_config_lock);
    s_config_confirmed = *values;
    s_config_confirmed_valid = true;
    portEXIT_CRITICAL(&s_config_lock);
}

static void publish_occupancy_unlocked(bool occupied, bool force_report)
{
    uint8_t value = occupied ? EZB_ZCL_OCCUPANCY_SENSING_OCCUPANCY_OCCUPIED
                             : EZB_ZCL_OCCUPANCY_SENSING_OCCUPANCY_UNOCCUPIED;
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(
        OCCUPANCY_ENDPOINT, EZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING,
        EZB_ZCL_CLUSTER_SERVER, EZB_ZCL_ATTR_OCCUPANCY_SENSING_OCCUPANCY_ID,
        EZB_ZCL_STD_MANUF_CODE, &value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Occupancy attribute update failed: 0x%02x", status);
    } else if (force_report) {
        const ezb_zcl_report_attr_cmd_t report = {
            .cmd_ctrl = {
                .fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI,
                .dst_addr.addr_mode = EZB_ADDR_MODE_NONE,
                .src_ep = OCCUPANCY_ENDPOINT,
                .cluster_id = EZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING,
            },
            .payload = {
                .attr_id = EZB_ZCL_ATTR_OCCUPANCY_SENSING_OCCUPANCY_ID,
            },
        };
        const ezb_err_t error = ezb_zcl_report_attr_cmd_req(&report);
        if (error != EZB_ERR_NONE) {
            ESP_LOGW(TAG, "Immediate occupancy report failed: 0x%x", error);
        }
    }
    if (status == EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Occupancy: %s", occupied ? "occupied" : "clear");
    }
}

static void report_radar_attribute_unlocked(uint16_t attribute_id)
{
    const ezb_zcl_report_attr_cmd_t report = {
        .cmd_ctrl = {
            .fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI,
            .dst_addr.addr_mode = EZB_ADDR_MODE_NONE,
            .src_ep = OCCUPANCY_ENDPOINT,
            .cluster_id = RADAR_CLUSTER_ID,
        },
        .payload = {.attr_id = attribute_id},
    };
    const ezb_err_t error = ezb_zcl_report_attr_cmd_req(&report);
    if (error != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "Radar attribute 0x%04x report failed: 0x%x",
                 attribute_id, error);
    }
}

static void set_radar_attribute_unlocked(uint16_t attribute_id, void *value)
{
    const ezb_zcl_status_t status = ezb_zcl_set_attr_value(
        OCCUPANCY_ENDPOINT, RADAR_CLUSTER_ID, EZB_ZCL_CLUSTER_SERVER,
        attribute_id, EZB_ZCL_STD_MANUF_CODE, value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Radar attribute 0x%04x update failed: 0x%02x",
                 attribute_id, status);
    } else {
        report_radar_attribute_unlocked(attribute_id);
    }
}

static void set_radar_config_attribute_unlocked(uint16_t attribute_id,
                                                void *value)
{
    const ezb_zcl_status_t status = ezb_zcl_set_attr_value(
        OCCUPANCY_ENDPOINT, RADAR_CLUSTER_ID, EZB_ZCL_CLUSTER_SERVER,
        attribute_id, EZB_ZCL_STD_MANUF_CODE, value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Radar configuration attribute 0x%04x update failed: 0x%02x",
                 attribute_id, status);
    }
}

static void restore_radar_attribute_unlocked(uint16_t attribute_id, void *value)
{
    s_config_local_attribute_update = true;
    const ezb_zcl_status_t status = ezb_zcl_set_attr_value(
        OCCUPANCY_ENDPOINT, RADAR_CLUSTER_ID, EZB_ZCL_CLUSTER_SERVER,
        attribute_id, EZB_ZCL_STD_MANUF_CODE, value, false);
    s_config_local_attribute_update = false;
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Radar attribute 0x%04x restore failed: 0x%02x",
                 attribute_id, status);
    }
}

static void publish_config_unlocked(const radar_config_values_t *values)
{
    s_attr_presence_clear_timeout = values->presence_clear_timeout_seconds;
    s_attr_minimum_gate = values->minimum_gate;
    s_attr_maximum_gate = values->maximum_gate;
    s_config_local_attribute_update = true;
    set_radar_config_attribute_unlocked(RADAR_ATTR_PRESENCE_CLEAR_TIMEOUT_ID,
                                        &s_attr_presence_clear_timeout);
    set_radar_config_attribute_unlocked(RADAR_ATTR_MINIMUM_GATE_ID,
                                        &s_attr_minimum_gate);
    set_radar_config_attribute_unlocked(RADAR_ATTR_MAXIMUM_GATE_ID,
                                        &s_attr_maximum_gate);
    s_config_local_attribute_update = false;
}

static void publish_confirmed_config(const radar_config_values_t *values)
{
    if (!s_zigbee_ready || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
        return;
    }
    publish_config_unlocked(values);
    esp_zigbee_lock_release();
}

static void publish_rich_unlocked(const rich_reporting_result_t *result)
{
    const uint32_t mask = result->report_mask;
    if ((mask & RICH_REPORT_MOVING_TARGET) != 0U) {
        s_attr_moving_target = result->values.moving_target;
        set_radar_attribute_unlocked(RADAR_ATTR_MOVING_TARGET_ID,
                                     &s_attr_moving_target);
    }
    if ((mask & RICH_REPORT_STATIONARY_TARGET) != 0U) {
        s_attr_stationary_target = result->values.stationary_target;
        set_radar_attribute_unlocked(RADAR_ATTR_STATIONARY_TARGET_ID,
                                     &s_attr_stationary_target);
    }
    if ((mask & RICH_REPORT_MOVING_DISTANCE) != 0U) {
        s_attr_moving_distance = result->values.moving_distance_cm;
        set_radar_attribute_unlocked(RADAR_ATTR_MOVING_DISTANCE_ID,
                                     &s_attr_moving_distance);
    }
    if ((mask & RICH_REPORT_STATIONARY_DISTANCE) != 0U) {
        s_attr_stationary_distance = result->values.stationary_distance_cm;
        set_radar_attribute_unlocked(RADAR_ATTR_STATIONARY_DISTANCE_ID,
                                     &s_attr_stationary_distance);
    }
    if ((mask & RICH_REPORT_DETECTION_DISTANCE) != 0U) {
        s_attr_detection_distance = result->values.detection_distance_cm;
        set_radar_attribute_unlocked(RADAR_ATTR_DETECTION_DISTANCE_ID,
                                     &s_attr_detection_distance);
    }
    if ((mask & RICH_REPORT_MOVING_ENERGY) != 0U) {
        s_attr_moving_energy = result->values.moving_energy;
        set_radar_attribute_unlocked(RADAR_ATTR_MOVING_ENERGY_ID,
                                     &s_attr_moving_energy);
    }
    if ((mask & RICH_REPORT_STATIONARY_ENERGY) != 0U) {
        s_attr_stationary_energy = result->values.stationary_energy;
        set_radar_attribute_unlocked(RADAR_ATTR_STATIONARY_ENERGY_ID,
                                     &s_attr_stationary_energy);
    }
}

static void enqueue_radar_update(const radar_publish_update_t *update)
{
    if (!update->occupancy.occupancy_changed && update->rich.report_mask == 0U) {
        return;
    }
    if (xQueueSend(s_radar_policy_queue, update, 0) != pdTRUE) {
        radar_publish_update_t latest = *update;
        xQueueReset(s_radar_policy_queue);
        latest.occupancy.occupancy_changed = true;
        latest.rich.report_mask = RICH_REPORT_ALL;
        (void)xQueueSend(s_radar_policy_queue, &latest, 0);
        ESP_LOGW(TAG, "Radar publish queue saturated; preserved latest full state");
    }
}

static rich_radar_sample_t rich_sample_from_event(const ld2410_state_event_t *event)
{
    const rich_radar_sample_t sample = {
        .presence = event->data.presence,
        .moving_target = event->data.moving_target,
        .stationary_target = event->data.stationary_target,
        .moving_distance_cm = event->data.moving_distance_cm,
        .stationary_distance_cm = event->data.stationary_distance_cm,
        .detection_distance_cm = event->data.detection_distance_cm,
        .moving_energy = event->data.moving_energy,
        .stationary_energy = event->data.stationary_energy,
    };
    return sample;
}

static void publish_radar_update(const radar_publish_update_t *update)
{
    if (!s_zigbee_ready || !esp_zigbee_lock_acquire(pdMS_TO_TICKS(1000))) {
        return;
    }
    if (update->occupancy.occupancy_changed) {
        publish_occupancy_unlocked(update->occupancy.occupancy, true);
    }
    if (update->rich.report_mask != 0U) {
        publish_rich_unlocked(&update->rich);
    }
    esp_zigbee_lock_release();
}

static void radar_state_callback(const ld2410_state_event_t *event, void *user_data)
{
    (void)user_data;
    radar_publish_update_t update = {0};

    portENTER_CRITICAL(&s_policy_lock);
    if (event->type == LD2410_STATE_SAMPLE) {
        const radar_sample_t occupancy_sample = {
            .presence = event->data.presence,
            .moving_target = event->data.moving_target,
            .stationary_target = event->data.stationary_target,
            .moving_distance_cm = event->data.moving_distance_cm,
            .stationary_distance_cm = event->data.stationary_distance_cm,
        };
        const rich_radar_sample_t rich_sample = rich_sample_from_event(event);
        update.occupancy = radar_policy_on_sample(
            &s_policy, event->last_valid_frame_ms, &occupancy_sample);
        update.rich = rich_reporting_policy_on_sample(
            &s_rich_policy, event->last_valid_frame_ms, &rich_sample);
    } else {
        const uint32_t offline_ms =
            event->last_valid_frame_ms + RADAR_OFFLINE_TIMEOUT_MS;
        const rich_radar_sample_t clear = {0};
        update.occupancy = radar_policy_poll(&s_policy, offline_ms);
        update.rich = rich_reporting_policy_on_sample(
            &s_rich_policy, offline_ms, &clear);
    }
    portEXIT_CRITICAL(&s_policy_lock);
    enqueue_radar_update(&update);
}

static void radar_publish_task(void *argument)
{
    (void)argument;
    radar_publish_update_t update;
    for (;;) {
        if (xQueueReceive(s_radar_policy_queue, &update, portMAX_DELAY) == pdTRUE) {
            publish_radar_update(&update);
        }
    }
}

static bool config_read_parameters(void *context,
                                   radar_config_values_t *out_values)
{
    ld2412_basic_config_t parameters;
    const esp_err_t error =
        ld2412_read_basic_config((ld2410_handle_t)context, &parameters);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Radar configuration parameter read failed: %s",
                 esp_err_to_name(error));
        return false;
    }
    *out_values = config_values_from_parameters(&parameters);
    return true;
}

static bool config_write_parameters(void *context,
                                    const radar_config_values_t *values)
{
    const ld2412_basic_config_t config = {
        .minimum_gate = values->minimum_gate,
        .maximum_gate = values->maximum_gate,
        .timeout_seconds = values->presence_clear_timeout_seconds,
        .out_polarity = values->out_polarity,
    };
    const esp_err_t error = ld2412_write_basic_config((ld2410_handle_t)context, &config);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Radar configuration write failed: %s",
                 esp_err_to_name(error));
    }
    return error == ESP_OK;
}

static const radar_config_operations_t RADAR_CONFIG_OPERATIONS = {
    .read = config_read_parameters,
    .write = config_write_parameters,
};

static void radar_config_task(void *argument)
{
    (void)argument;
    radar_config_request_t request;
    for (;;) {
        if (xQueueReceive(s_radar_config_queue, &request, portMAX_DELAY) !=
            pdTRUE) {
            continue;
        }

        radar_config_values_t confirmed;
        if (!get_confirmed_config(&confirmed)) {
            ESP_LOGW(TAG, "Rejected radar configuration without a confirmed baseline");
            continue;
        }

        const esp_err_t begin_error = ld2410_configuration_begin(s_radar);
        if (begin_error != ESP_OK) {
            ESP_LOGW(TAG, "Radar configuration session failed to start: %s",
                     esp_err_to_name(begin_error));
            continue;
        }
        const radar_config_result_t result = radar_config_transaction_execute(
            &request, &RADAR_CONFIG_OPERATIONS, s_radar, &confirmed);
        const esp_err_t end_error = ld2410_configuration_end(s_radar);
        if (end_error != ESP_OK) {
            ESP_LOGW(TAG, "Radar configuration session failed to close: %s",
                     esp_err_to_name(end_error));
        }

        if (result == RADAR_CONFIG_RESULT_SUCCESS) {
            store_confirmed_config(&confirmed);
            publish_confirmed_config(&confirmed);
            ESP_LOGI(TAG, "Radar configuration 0x%02x confirmed at %lu",
                     (unsigned)request.field, (unsigned long)request.value);
        } else if (result == RADAR_CONFIG_RESULT_FAILED_CONFIRMED) {
            store_confirmed_config(&confirmed);
            publish_confirmed_config(&confirmed);
            ESP_LOGW(TAG, "Radar configuration 0x%02x failed; final hardware state confirmed",
                     (unsigned)request.field);
        } else {
            ESP_LOGW(TAG, "Radar configuration 0x%02x failed without final readback",
                     (unsigned)request.field);
        }
    }
}

static esp_err_t start_radar_configuration(void)
{
    ld2412_basic_config_t parameters;
    const esp_err_t read_error = ld2412_read_basic_config(s_radar, &parameters);
    if (read_error != ESP_OK) {
        ESP_LOGW(TAG,
                 "Radar configuration controls disabled for this boot; initial read failed: %s",
                 esp_err_to_name(read_error));
        return ESP_OK;
    }

    const radar_config_values_t confirmed =
        config_values_from_parameters(&parameters);
    if (!ld2412_basic_config_valid(&parameters)) {
        ESP_LOGW(TAG,
                 "Radar configuration controls disabled for this boot; readback gates are invalid");
        return ESP_OK;
    }
    store_confirmed_config(&confirmed);
    s_attr_presence_clear_timeout = confirmed.presence_clear_timeout_seconds;
    s_attr_minimum_gate = confirmed.minimum_gate;
    s_attr_maximum_gate = confirmed.maximum_gate;

    s_radar_config_queue = xQueueCreate(RADAR_CONFIG_QUEUE_SIZE,
                                         sizeof(radar_config_request_t));
    if (s_radar_config_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(radar_config_task, "radar_config",
                    RADAR_CONFIG_TASK_STACK_SIZE, NULL, 5, NULL) != pdPASS) {
        vQueueDelete(s_radar_config_queue);
        s_radar_config_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG,
             "Radar configuration readback: timeout=%u minimum_gate=%u maximum_gate=%u",
             (unsigned)confirmed.presence_clear_timeout_seconds,
             (unsigned)confirmed.minimum_gate,
             (unsigned)confirmed.maximum_gate);
    return ESP_OK;
}

static ezb_zcl_status_t radar_config_check_value(uint16_t attribute_id,
                                                  uint8_t endpoint_id,
                                                  void *value)
{
    radar_config_values_t confirmed;
    if (endpoint_id != OCCUPANCY_ENDPOINT || value == NULL) {
        return EZB_ZCL_STATUS_INVALID_VALUE;
    }
    if (!get_confirmed_config(&confirmed) || s_radar_config_queue == NULL) {
        return EZB_ZCL_STATUS_WAIT_FOR_DATA;
    }
    switch (attribute_id) {
    case RADAR_ATTR_MOVING_TARGET_ID:
    case RADAR_ATTR_STATIONARY_TARGET_ID:
    case RADAR_ATTR_MOVING_DISTANCE_ID:
    case RADAR_ATTR_STATIONARY_DISTANCE_ID:
    case RADAR_ATTR_DETECTION_DISTANCE_ID:
    case RADAR_ATTR_MOVING_ENERGY_ID:
    case RADAR_ATTR_STATIONARY_ENERGY_ID:
        /* These attributes remain read-only over Zigbee. The handler is also
         * consulted for local firmware updates, which must stay valid. */
        return EZB_ZCL_STATUS_SUCCESS;
    case RADAR_ATTR_PRESENCE_CLEAR_TIMEOUT_ID:
        return *(const uint16_t *)value >= 5U ? EZB_ZCL_STATUS_SUCCESS
                                             : EZB_ZCL_STATUS_INVALID_VALUE;
    case RADAR_ATTR_MINIMUM_GATE_ID:
    case RADAR_ATTR_MAXIMUM_GATE_ID: {
        const uint8_t gate = *(const uint8_t *)value;
        return gate <= 13U ? EZB_ZCL_STATUS_SUCCESS
                                        : EZB_ZCL_STATUS_INVALID_VALUE;
    }
    default:
        return EZB_ZCL_STATUS_UNSUP_ATTRIB;
    }
}

static void radar_config_write_attribute(uint8_t endpoint_id,
                                         uint16_t attribute_id,
                                         void *new_value,
                                         uint16_t manufacturer_code)
{
    (void)manufacturer_code;
    radar_config_values_t confirmed;
    radar_config_request_t request;
    if (s_config_local_attribute_update ||
        endpoint_id != OCCUPANCY_ENDPOINT || new_value == NULL ||
        !get_confirmed_config(&confirmed)) {
        return;
    }

    switch (attribute_id) {
    case RADAR_ATTR_PRESENCE_CLEAR_TIMEOUT_ID:
        request = (radar_config_request_t){
            .field = RADAR_CONFIG_PRESENCE_CLEAR_TIMEOUT,
            .value = *(const uint16_t *)new_value,
        };
        restore_radar_attribute_unlocked(attribute_id,
                                         &confirmed.presence_clear_timeout_seconds);
        break;
    case RADAR_ATTR_MINIMUM_GATE_ID:
        request = (radar_config_request_t){
            .field = RADAR_CONFIG_MINIMUM_GATE,
            .value = *(const uint8_t *)new_value,
        };
        restore_radar_attribute_unlocked(attribute_id,
                                         &confirmed.minimum_gate);
        break;
    case RADAR_ATTR_MAXIMUM_GATE_ID:
        request = (radar_config_request_t){
            .field = RADAR_CONFIG_MAXIMUM_GATE,
            .value = *(const uint8_t *)new_value,
        };
        restore_radar_attribute_unlocked(attribute_id,
                                         &confirmed.maximum_gate);
        break;
    default:
        return;
    }

    if (s_radar_config_queue == NULL ||
        xQueueSend(s_radar_config_queue, &request, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Radar configuration queue full; request discarded");
    }
}

static void radar_custom_cluster_init(uint8_t endpoint_id)
{
    (void)endpoint_id;
    const ezb_zcl_custom_cluster_handlers_t handlers = {
        .cluster_id = RADAR_CLUSTER_ID,
        .cluster_role = EZB_ZCL_CLUSTER_SERVER,
        .check_value_cb = radar_config_check_value,
        .write_attr_cb = radar_config_write_attribute,
        .cmd_disc_cb = NULL,
        .process_cmd_cb = NULL,
    };
    const ezb_err_t error = ezb_zcl_custom_cluster_handlers_register(&handlers);
    ESP_ERROR_CHECK(esp_zigbee_err_to_esp(error));
}

static esp_err_t start_radar(void)
{
    ld2410_config_t config = LD2410_CONFIG_DEFAULT();
    config.ld2412 = true;
    config.baud_rate = 115200;
    config.offline_timeout_ms = RADAR_OFFLINE_TIMEOUT_MS;
    config.state_callback = radar_state_callback;
    s_radar_policy_queue = xQueueCreate(RADAR_POLICY_QUEUE_SIZE,
                                         sizeof(radar_publish_update_t));
    if (s_radar_policy_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(ld2410_create(&config, &s_radar), TAG,
                        "LD2412 driver creation failed");
    if (xTaskCreate(radar_publish_task, "radar_publish",
                    RADAR_PUBLISH_TASK_STACK_SIZE, NULL, 5, NULL) != pdPASS) {
        (void)ld2410_destroy(s_radar);
        s_radar = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void commissioning_action(void *context)
{
    ezb_bdb_comm_mode_mask_t mode = (ezb_bdb_comm_mode_mask_t)(uintptr_t)context;
    ezb_err_t error = ezb_bdb_start_top_level_commissioning(mode);
    if (error != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "Commissioning start failed: mode=0x%02x error=0x%x", mode, error);
    }
}

static void commission_retry_timer_callback(TimerHandle_t timer)
{
    void *mode = pvTimerGetTimerID(timer);
    if (esp_zigbee_task_queue_post(commissioning_action, mode) != ESP_OK) {
        ESP_LOGW(TAG, "Could not queue commissioning retry");
        (void)xTimerStart(timer, 0);
    }
}

static void schedule_commissioning_retry(ezb_bdb_comm_mode_mask_t mode)
{
    vTimerSetTimerID(s_commission_retry_timer, (void *)(uintptr_t)mode);
    (void)xTimerChangePeriod(s_commission_retry_timer, pdMS_TO_TICKS(STEERING_RETRY_MS), 0);
}

static bool zigbee_signal_handler(const ezb_app_signal_t *signal)
{
    ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);
    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        (void)ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION);
        break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        ezb_bdb_comm_status_t status = *(ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        if (status != EZB_BDB_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "Zigbee initialization failed: 0x%02x", status);
            schedule_commissioning_retry(EZB_BDB_MODE_INITIALIZATION);
            break;
        }

        s_zigbee_ready = true;
        bool has_sample;
        bool occupied;
        portENTER_CRITICAL(&s_policy_lock);
        has_sample = s_policy.has_sample;
        occupied = s_policy.occupancy;
        portEXIT_CRITICAL(&s_policy_lock);
        if (has_sample) {
            /* Application-signal handlers already execute in Zigbee context. */
            publish_occupancy_unlocked(occupied, true);
        }
        rich_reporting_result_t rich = {0};
        portENTER_CRITICAL(&s_policy_lock);
        if (s_rich_policy.initialized) {
            rich.report_mask = RICH_REPORT_ALL;
            rich.values = s_rich_policy.reported;
        }
        portEXIT_CRITICAL(&s_policy_lock);
        if (rich.report_mask != 0U) {
            publish_rich_unlocked(&rich);
        }
        radar_config_values_t confirmed_config;
        if (get_confirmed_config(&confirmed_config)) {
            publish_config_unlocked(&confirmed_config);
        }

        if (ezb_bdb_is_factory_new()) {
            ESP_LOGI(TAG, "Factory-new device; starting network steering");
            if (ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING) != EZB_ERR_NONE) {
                schedule_commissioning_retry(EZB_BDB_MODE_NETWORK_STEERING);
            }
        } else {
            ESP_LOGI(TAG, "Restored commissioned Zigbee network from NVS");
        }
        break;
    }
    case EZB_BDB_SIGNAL_STEERING: {
        ezb_bdb_comm_status_t status = *(ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        if (status == EZB_BDB_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "Network steering completed");
        } else {
            ESP_LOGW(TAG, "Network steering failed: 0x%02x; retrying", status);
            schedule_commissioning_retry(EZB_BDB_MODE_NETWORK_STEERING);
        }
        break;
    }
    default:
        break;
    }
    return true;
}

static esp_err_t register_occupancy_endpoint(void)
{
    ezb_af_device_desc_t device = ezb_af_create_device_desc();
    ezb_af_ep_config_t endpoint_config = {
        .ep_id = OCCUPANCY_ENDPOINT,
        .app_profile_id = EZB_AF_HA_PROFILE_ID,
        .app_device_id = EZB_ZHA_OCCUPANCY_SENSOR_DEVICE_ID,
        .app_device_version = 0,
    };
    ezb_af_ep_desc_t endpoint = ezb_af_create_endpoint_desc(&endpoint_config);

    ezb_zcl_basic_cluster_server_config_t basic_config = {
        .zcl_version = EZB_ZCL_BASIC_ZCL_VERSION_DEFAULT_VALUE,
        .power_source = EZB_ZCL_BASIC_POWER_SOURCE_DC_SOURCE,
    };
    ezb_zcl_cluster_desc_t basic =
        ezb_zcl_basic_create_cluster_desc(&basic_config, EZB_ZCL_CLUSTER_SERVER);
    ESP_RETURN_ON_ERROR(ezb_zcl_basic_cluster_desc_add_attr(
                            basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, MANUFACTURER_NAME),
                        TAG, "Manufacturer attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_basic_cluster_desc_add_attr(
                            basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, MODEL_IDENTIFIER),
                        TAG, "Model attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_basic_cluster_desc_add_attr(
                            basic, EZB_ZCL_ATTR_BASIC_SW_BUILD_ID_ID, SW_BUILD_ID),
                        TAG, "Software build attribute failed");

    ezb_zcl_identify_cluster_server_config_t identify_config = {.identify_time = 0};
    ezb_zcl_cluster_desc_t identify =
        ezb_zcl_identify_create_cluster_desc(&identify_config, EZB_ZCL_CLUSTER_SERVER);

    /* ZCL has no microwave/mmWave sensor type. 0xff (unknown) with a zero bitmap is
     * the standards-compliant representation that avoids falsely claiming PIR,
     * ultrasonic, or physical-contact sensing. */
    ezb_zcl_occupancy_sensing_cluster_server_config_t occupancy_config = {
        .occupancy = EZB_ZCL_OCCUPANCY_SENSING_OCCUPANCY_UNOCCUPIED,
        .occupancy_sensor_type = 0xff,
        .occupancy_sensor_type_bitmap = 0x00,
    };
    ezb_zcl_cluster_desc_t occupancy = ezb_zcl_occupancy_sensing_create_cluster_desc(
        &occupancy_config, EZB_ZCL_CLUSTER_SERVER);

    const ezb_zcl_custom_cluster_config_t radar_config = {
        .cluster_id = RADAR_CLUSTER_ID,
        .init_func = radar_custom_cluster_init,
        .deinit_func = NULL,
    };
    ezb_zcl_cluster_desc_t radar = ezb_zcl_custom_create_cluster_desc(
        &radar_config, EZB_ZCL_CLUSTER_SERVER);
    const uint8_t radar_attr_access =
        EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING;
    const uint8_t radar_config_attr_access =
        EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_WRITE;

    ESP_RETURN_ON_FALSE(device && endpoint && basic && identify && occupancy && radar,
                        ESP_ERR_NO_MEM,
                        TAG, "Could not allocate Zigbee endpoint descriptors");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_MOVING_TARGET_ID,
                            EZB_ZCL_ATTR_TYPE_BOOL, radar_attr_access,
                            &s_attr_moving_target),
                        TAG, "Moving-target attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_STATIONARY_TARGET_ID,
                            EZB_ZCL_ATTR_TYPE_BOOL, radar_attr_access,
                            &s_attr_stationary_target),
                        TAG, "Stationary-target attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_MOVING_DISTANCE_ID,
                            EZB_ZCL_ATTR_TYPE_UINT16, radar_attr_access,
                            &s_attr_moving_distance),
                        TAG, "Moving-distance attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_STATIONARY_DISTANCE_ID,
                            EZB_ZCL_ATTR_TYPE_UINT16, radar_attr_access,
                            &s_attr_stationary_distance),
                        TAG, "Stationary-distance attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_DETECTION_DISTANCE_ID,
                            EZB_ZCL_ATTR_TYPE_UINT16, radar_attr_access,
                            &s_attr_detection_distance),
                        TAG, "Detection-distance attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_MOVING_ENERGY_ID,
                            EZB_ZCL_ATTR_TYPE_UINT8, radar_attr_access,
                            &s_attr_moving_energy),
                        TAG, "Moving-energy attribute failed");
    ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                            radar, RADAR_ATTR_STATIONARY_ENERGY_ID,
                            EZB_ZCL_ATTR_TYPE_UINT8, radar_attr_access,
                            &s_attr_stationary_energy),
                        TAG, "Stationary-energy attribute failed");
    if (s_config_confirmed_valid) {
        ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                                radar, RADAR_ATTR_PRESENCE_CLEAR_TIMEOUT_ID,
                                EZB_ZCL_ATTR_TYPE_UINT16,
                                radar_config_attr_access,
                                &s_attr_presence_clear_timeout),
                            TAG, "Presence-clear-timeout attribute failed");
        ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                                radar, RADAR_ATTR_MINIMUM_GATE_ID,
                                EZB_ZCL_ATTR_TYPE_UINT8,
                                radar_config_attr_access,
                                &s_attr_minimum_gate),
                            TAG, "Minimum-gate attribute failed");
        ESP_RETURN_ON_ERROR(ezb_zcl_custom_cluster_desc_add_attr(
                                radar, RADAR_ATTR_MAXIMUM_GATE_ID,
                                EZB_ZCL_ATTR_TYPE_UINT8,
                                radar_config_attr_access,
                                &s_attr_maximum_gate),
                            TAG, "Maximum-gate attribute failed");
    }
    ESP_RETURN_ON_ERROR(ezb_af_endpoint_add_cluster_desc(endpoint, basic), TAG,
                        "Basic cluster registration failed");
    ESP_RETURN_ON_ERROR(ezb_af_endpoint_add_cluster_desc(endpoint, identify), TAG,
                        "Identify cluster registration failed");
    ESP_RETURN_ON_ERROR(ezb_af_endpoint_add_cluster_desc(endpoint, occupancy), TAG,
                        "Occupancy cluster registration failed");
    ESP_RETURN_ON_ERROR(ezb_af_endpoint_add_cluster_desc(endpoint, radar), TAG,
                        "Radar cluster registration failed");
    ESP_RETURN_ON_ERROR(ezb_af_device_add_endpoint_desc(device, endpoint), TAG,
                        "Endpoint registration failed");
    ESP_RETURN_ON_ERROR(ezb_af_device_desc_register(device), TAG,
                        "Device descriptor registration failed");
    return ESP_OK;
}

static void zigbee_task(void *argument)
{
    (void)argument;
    const esp_zigbee_config_t config = {
        .device_config = {
            .device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
            .install_code_policy = false,
            .zczr_config = {.max_children = ZIGBEE_MAX_CHILDREN},
        },
        .platform_config = {
            .storage_partition_name = "nvs",
            .radio_config = {.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE},
        },
    };

    ESP_ERROR_CHECK(esp_zigbee_init(&config));
    ESP_ERROR_CHECK(esp_zigbee_err_to_esp(ezb_bdb_set_primary_channel_set(ZIGBEE_CHANNEL_MASK)));
    ESP_ERROR_CHECK(esp_zigbee_err_to_esp(ezb_app_signal_add_handler(zigbee_signal_handler)));
    ESP_ERROR_CHECK(register_occupancy_endpoint());
    ESP_ERROR_CHECK(esp_zigbee_start(false));
    ESP_ERROR_CHECK(esp_zigbee_launch_mainloop());
    ESP_ERROR_CHECK(esp_zigbee_deinit());
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* Never discard commissioning data automatically on an NVS error. */
    ESP_ERROR_CHECK(nvs_flash_init());

    radar_policy_init(&s_policy, RADAR_OFFLINE_TIMEOUT_MS);
    rich_reporting_policy_init(&s_rich_policy);
    ESP_ERROR_CHECK(start_radar());
    ESP_LOGI(TAG, "LD2412S radar started on UART1 at 115200 baud");
    ld2410_firmware_version_t version;
    const esp_err_t version_error = ld2410_read_firmware_version(s_radar, &version);
    if (version_error == ESP_OK) {
        ESP_LOGI(TAG, "Radar firmware type=0x%04x version=%u.%02x.%08lx",
                 version.type, version.major, version.minor, (unsigned long)version.bugfix);
    } else {
        ESP_LOGW(TAG, "Radar firmware read failed: %s", esp_err_to_name(version_error));
    }
    /* Retain the prior Bluetooth-off policy, only after confirming LD2412 type. */
    if (version_error == ESP_OK && version.type == 0x2412U) {
        const esp_err_t bluetooth_error = ld2410_set_bluetooth_enabled(s_radar, false);
        if (bluetooth_error != ESP_OK)
            ESP_LOGW(TAG, "Could not disable LD2412 Bluetooth: %s", esp_err_to_name(bluetooth_error));
    }
    ESP_ERROR_CHECK(start_radar_configuration());

    s_commission_retry_timer = xTimerCreate("zb_retry", pdMS_TO_TICKS(STEERING_RETRY_MS),
                                             pdFALSE, NULL, commission_retry_timer_callback);
    ESP_ERROR_CHECK(s_commission_retry_timer ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(zigbee_task, "zigbee", 6144, NULL, 5, NULL) == pdPASS
                        ? ESP_OK
                        : ESP_ERR_NO_MEM);
#if CONFIG_LOG_DEFAULT_LEVEL >= 3
    vTaskDelay(pdMS_TO_TICKS(10000));
    ld2410_periodic_data_t sample;
    ld2410_parser_counters_t counters;
    if (ld2410_get_latest_state(s_radar, &sample) == ESP_OK &&
        ld2410_get_parser_counters(s_radar, &counters) == ESP_OK) {
        ESP_LOGI(TAG, "Radar sample: online=%u state=%u moving_cm=%u stationary_cm=%u frames=%lu malformed=%lu",
                 ld2410_is_online(s_radar), sample.target_state, sample.moving_distance_cm,
                 sample.stationary_distance_cm, (unsigned long)counters.valid_frames,
                 (unsigned long)counters.malformed_frames);
    }
#endif
}
