#include "board_pins_bringup.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "key_adc";

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/key_adc ====");
    ESP_LOGI(TAG, "KEY on GPIO%d (ADC1 CH1) — press keys, watch raw", PIN_KEY_ADC);
    nvs_flash_init();

    adc_oneshot_unit_handle_t adc;
    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &adc));
    adc_oneshot_chan_cfg_t ch = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, ADC_CHANNEL_1, &ch));

    while (1) {
        int raw = 0;
        if (adc_oneshot_read(adc, ADC_CHANNEL_1, &raw) == ESP_OK) {
            const char *hint = "idle";
            if (raw > 200 && raw < 1100) {
                hint = "KEY1?";
            } else if (raw > 1400 && raw < 2800) {
                hint = "KEY2?";
            }
            ESP_LOGI(TAG, "raw=%d  %s", raw, hint);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
