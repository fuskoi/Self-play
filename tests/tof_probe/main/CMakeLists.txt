idf_component_register(
    SRCS "app_main.c" "i2c_bus_local.c"
    INCLUDE_DIRS "." "../../common"
    REQUIRES
        nvs_flash
        esp_driver_gpio
        esp_driver_i2c
        esp_timer
        freertos
        vl53l5cx
)
