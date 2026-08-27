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
#include "radar_policy.h"
#include "radar_zigbee_contract.h"
#include "rich_reporting_policy.h"

#define OCCUPANCY_ENDPOINT 1
#define RADAR_OFFLINE_TIMEOUT_MS 3000U
#define RADAR_POLICY_QUEUE_SIZE 8U
#define RADAR_PUBLISH_TASK_STACK_SIZE 3072U
#define STEERING_RETRY_MS 5000U
#define ZIGBEE_MAX_CHILDREN 10
#define ZIGBEE_CHANNEL_MASK 0x07FFF800UL

static const char *TAG = "occupancy";
static const uint8_t MANUFACTURER_NAME[] = "\x04" "Alex";
static const uint8_t MODEL_IDENTIFIER[] = "\x10" "ESP32-H2-LD2410C";
static const uint8_t SW_BUILD_ID[] = "\x05" "0.1.0";

static QueueHandle_t s_radar_policy_queue;
static ld2410_handle_t s_radar;
static TimerHandle_t s_commission_retry_timer;
static radar_policy_t s_policy;
static rich_reporting_policy_t s_rich_policy;
static portMUX_TYPE s_policy_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_zigbee_ready;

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

static esp_err_t start_radar(void)
{
    ld2410_config_t config = LD2410_CONFIG_DEFAULT();
    config.offline_timeout_ms = RADAR_OFFLINE_TIMEOUT_MS;
    config.state_callback = radar_state_callback;
    s_radar_policy_queue = xQueueCreate(RADAR_POLICY_QUEUE_SIZE,
                                         sizeof(radar_publish_update_t));
    if (s_radar_policy_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(ld2410_create(&config, &s_radar), TAG,
                        "LD2410 driver creation failed");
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
        .init_func = NULL,
        .deinit_func = NULL,
    };
    ezb_zcl_cluster_desc_t radar = ezb_zcl_custom_create_cluster_desc(
        &radar_config, EZB_ZCL_CLUSTER_SERVER);
    const uint8_t radar_attr_access =
        EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING;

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
    esp_err_t error = nvs_flash_init();
    if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(error);
    }

    radar_policy_init(&s_policy, RADAR_OFFLINE_TIMEOUT_MS);
    rich_reporting_policy_init(&s_rich_policy);
    ESP_ERROR_CHECK(start_radar());
    ESP_LOGI(TAG, "LD2410 radar started on UART1");

    s_commission_retry_timer = xTimerCreate("zb_retry", pdMS_TO_TICKS(STEERING_RETRY_MS),
                                             pdFALSE, NULL, commission_retry_timer_callback);
    ESP_ERROR_CHECK(s_commission_retry_timer ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(zigbee_task, "zigbee", 6144, NULL, 5, NULL) == pdPASS
                        ? ESP_OK
                        : ESP_ERR_NO_MEM);
}
