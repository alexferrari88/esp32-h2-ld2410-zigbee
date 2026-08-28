idf_component_register(
    SRCS "occupancy_firmware.c" "radar_policy.c" "rich_reporting_policy.c"
         "radar_config_transaction.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_timer nvs_flash ld2410 espressif__esp-zigbee-lib
)
