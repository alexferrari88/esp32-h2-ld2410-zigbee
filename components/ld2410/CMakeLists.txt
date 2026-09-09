idf_component_register(
    SRCS "ld2410_parser.c" "ld2410_driver_core.c" "ld2412_core.c" "ld2410.c"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_timer
)
