# 开发板飞线：idf.py build -DBOARD_S3_BRINGUP=1
# 或 set(BOARD_S3_BRINGUP 1) 后重新配置
if(BOARD_S3_BRINGUP)
    idf_build_set_property(COMPILE_DEFINITIONS "BOARD_S3_BRINGUP=1" APPEND)
    message(STATUS "Board profile: S3 bring-up (Dupont)")
else()
    message(STATUS "Board profile: custom schematic (docs/4.pdf)")
endif()

idf_component_register(
    SRCS
        "app_main.c"
        "app_tof_probe.c"
        "app_state.c"
        "algo/cluster.c"
        "algo/tracker.c"
        "algo/line_cross.c"
        "algo/depth_fuse.c"
        "algo/cam_count.c"
        "drivers/tof_vl53l5cx.c"
        "drivers/cam_gc0308.c"
        "drivers/oled_ssd1306.c"
        "drivers/lte_air780e.c"
        "drivers/board_io.c"
        "drivers/i2c_bus.c"
        "tasks/tof_task.c"
        "tasks/cam_task.c"
        "tasks/count_task.c"
        "tasks/ui_task.c"
        "tasks/ble_task.c"
        "tasks/wifi_mqtt_task.c"
        "tasks/lte_task.c"
        "tasks/power_task.c"
        "tasks/telemetry_task.c"
        "tasks/console_task.c"
        "net/proto_json.c"
        "net/mqtt_route.c"
        "power/battery.c"
        "power/standby.c"
        "ui/ui_pages.c"
    INCLUDE_DIRS
        "include"
        "."
    REQUIRES
        nvs_flash
        driver
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_uart
        esp_adc
        esp_wifi
        esp_event
        esp_netif
        esp_timer
        mqtt
        bt
        espressif__cjson
        freertos
        vl53l5cx
        esp32-camera
)