idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "." "../../common"
    REQUIRES esp_driver_gpio freertos
)
