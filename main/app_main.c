#include <stdio.h>
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_system.h"
#include "app_config.h"
#include "board_pins.h"
#include "drivers.h"
#include "power_mgr.h"
#include "net_proto.h"
#include "tasks_api.h"
#include "tof_api.h"

static const char *TAG = "app";

static EventGroupHandle_t s_events;
static QueueHandle_t s_count_q;

EventGroupHandle_t app_events(void) { return s_events; }
QueueHandle_t count_queue(void) { return s_count_q; }

#if APP_RUN_TOF_PROBE
void app_run_tof_probe(void);
#endif

void tasks_start_all(void)
{
    xTaskCreate(tof_task, "tof", 12288, NULL, 5, NULL);
    xTaskCreate(cam_task, "cam", 4096, NULL, 4, NULL);
    xTaskCreate(count_task, "count", 3072, NULL, 5, NULL);
    xTaskCreate(ui_task, "ui", 3072, NULL, 3, NULL);
    xTaskCreate(ble_task, "ble", 6144, NULL, 3, NULL);
    xTaskCreate(wifi_mqtt_task, "wifi", 8192, NULL, 3, NULL);
    xTaskCreate(lte_task, "lte", 4096, NULL, 3, NULL);
    xTaskCreate(power_task, "power", 3072, NULL, 4, NULL);
    xTaskCreate(telemetry_task, "telem", 3072, NULL, 3, NULL);
    xTaskCreate(console_task, "console", 3072, NULL, 2, NULL);
}

void app_main(void)
{
#if APP_RUN_TOF_PROBE
    ESP_LOGI(TAG, "mode: TOF_PROBE only (set APP_RUN_TOF_PROBE 0 for full app)");
    app_run_tof_probe();
    return;
#endif

    ESP_LOGI(TAG, "ridership boot");
    {
        esp_reset_reason_t rr = esp_reset_reason();
        ESP_LOGI(TAG, "reset_reason=%d (%s)", (int)rr,
                 rr == ESP_RST_POWERON ? "POWERON" :
                 rr == ESP_RST_BROWNOUT ? "BROWNOUT" :
                 rr == ESP_RST_SW ? "SW" :
                 rr == ESP_RST_PANIC ? "PANIC" :
                 rr == ESP_RST_INT_WDT ? "INT_WDT" :
                 rr == ESP_RST_TASK_WDT ? "TASK_WDT" :
                 rr == ESP_RST_WDT ? "WDT" :
                 rr == ESP_RST_USB ? "USB" :
                 rr == ESP_RST_DEEPSLEEP ? "DEEPSLEEP" : "OTHER");
    }
    ESP_LOGI(TAG,
             "pins I2C SDA=%d SCL=%d | ToF LPN_A=%d LPN_B=%d INT=%d | "
             "CAM_EN=%d | LTE TX=%d RX=%d EN=%d | BUZZ=%d KEY_ADC=%d BAT_ADC=%d",
             PIN_I2C_SDA, PIN_I2C_SCL, PIN_TOF_A_XSHUT, PIN_TOF_B_XSHUT, PIN_TOF_INT,
             PIN_CAM_PWR_EN, PIN_LTE_TX, PIN_LTE_RX, PIN_LTE_PWR_EN,
             PIN_BUZZER, PIN_KEY_ADC, PIN_BAT_ADC);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_LOGI(TAG, "nvs ok");
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    app_state_init();
    app_state_load_nvs();
    s_events = xEventGroupCreate();
    s_count_q = xQueueCreate(16, sizeof(count_msg_t));
    mqtt_route_init();
    ESP_LOGI(TAG, "state ok");

    ESP_ERROR_CHECK(board_io_init());
    ESP_LOGI(TAG, "board_io ok");
    ESP_ERROR_CHECK(battery_init());
    ESP_LOGI(TAG, "battery ok");
    /* 屏尽量早亮；与 ToF 共 I2C，仅占地址 0x3C，不影响后续双 ToF 改址/下固件 */
    ESP_ERROR_CHECK(oled_init());
    ESP_LOGI(TAG, "oled ok");
    oled_show_boot("LOADING ToF...", "please wait");
    ESP_ERROR_CHECK(tof_init());
    /*
     * 双 ToF 软 I2C 下固件必须在 BLE/WiFi/LTE/CAM 之前完成。
     * 单测能 A=1 B=1；整机若先开射频再开 B，常见 B 不出 0x29 → B=0。
     * 下载固件期间勿再刷 OLED，避免抢总线。
     */
    ESP_LOGI(TAG, "tof init before RF...");
    if (tof_ensure_hw() != ESP_OK) {
        ESP_LOGW(TAG, "tof init incomplete — continue with whatever sensors came up");
    }
    ESP_LOGI(TAG, "tof ok");
    oled_show_boot("LOADING CAM...", "please wait");
    ESP_ERROR_CHECK(app_cam_init());
    ESP_LOGI(TAG, "cam ok");
    oled_show_boot("READY", "starting...");

    tasks_start_all();

    /* 上电空场背景标定（无 ToF 时会跳过） */
    tof_start_bg_calibrate();

    ESP_LOGI(TAG, "all tasks started");
}
