idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "." "../../common"
    REQUIRES nvs_flash esp_driver_uart esp_driver_gpio freertos
)
