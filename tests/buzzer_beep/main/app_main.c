#include "board_pins_bringup.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "buzzer";

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/buzzer_beep ====");
    ESP_LOGI(TAG, "BUZZ_EN = GPIO%d (active high)", PIN_BUZZER);

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_BUZZER),
    };
    gpio_config(&out);

    while (1) {
        ESP_LOGI(TAG, "beep long");
        gpio_set_level(PIN_BUZZER, 1);
        vTaskDelay(pdMS_TO_TICKS(300));
        gpio_set_level(PIN_BUZZER, 0);
        vTaskDelay(pdMS_TO_TICKS(700));

        ESP_LOGI(TAG, "beep short x3");
        for (int i = 0; i < 3; i++) {
            gpio_set_level(PIN_BUZZER, 1);
            vTaskDelay(pdMS_TO_TICKS(80));
            gpio_set_level(PIN_BUZZER, 0);
            vTaskDelay(pdMS_TO_TICKS(80));
        }
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
}
