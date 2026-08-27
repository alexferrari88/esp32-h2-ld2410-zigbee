idf_component_register(
    SRCS "uart_diag_main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_uart esp_timer ld2410
)
