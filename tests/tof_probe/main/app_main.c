#include "board_pins_bringup.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vl53l5cx_api.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "tof_probe";

#define ADDR_DEFAULT  VL53L5CX_DEFAULT_I2C_ADDRESS
#define ADDR_A        ((uint16_t)0x54)

extern esp_err_t i2c_bus_ensure_init(void);
extern void i2c_scan(void);

static void xshut(int pin, int level)
{
    gpio_set_level((gpio_num_t)pin, level);
}

static uint8_t cfg_one(VL53L5CX_Configuration *dev, const char *name)
{
    uint8_t alive = 0;
    uint8_t st = vl53l5cx_is_alive(dev, &alive);
    if (st != VL53L5CX_STATUS_OK || !alive) {
        ESP_LOGE(TAG, "%s not alive st=%u alive=%u", name, st, alive);
        return VL53L5CX_STATUS_ERROR;
    }
    st = vl53l5cx_init(dev);
    if (st != VL53L5CX_STATUS_OK) {
        ESP_LOGE(TAG, "%s init fail %u", name, st);
        return st;
    }
    st |= vl53l5cx_set_resolution(dev, VL53L5CX_RESOLUTION_8X8);
    st |= vl53l5cx_set_ranging_frequency_hz(dev, 15);
    st |= vl53l5cx_set_ranging_mode(dev, VL53L5CX_RANGING_MODE_CONTINUOUS);
    ESP_LOGI(TAG, "%s OK @0x%02X", name, (unsigned)dev->platform.address);
    return st;
}

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/tof_probe ====");
    ESP_LOGI(TAG, "SDA=%d SCL=%d XSHUT_A=%d XSHUT_B=%d INT=%d",
             PIN_I2C_SDA, PIN_I2C_SCL, PIN_TOF_A_XSHUT, PIN_TOF_B_XSHUT, PIN_TOF_INT);

    nvs_flash_init();
    ESP_ERROR_CHECK(i2c_bus_ensure_init());

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_TOF_A_XSHUT) | (1ULL << PIN_TOF_B_XSHUT),
    };
    gpio_config(&out);
    gpio_config_t in = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << PIN_TOF_INT),
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&in);

    xshut(PIN_TOF_A_XSHUT, 0);
    xshut(PIN_TOF_B_XSHUT, 0);
    vTaskDelay(pdMS_TO_TICKS(50));

    ESP_LOGI(TAG, "both XSHUT low — bus scan (expect OLED 0x3C only)");
    i2c_scan();

    xshut(PIN_TOF_A_XSHUT, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_LOGI(TAG, "A XSHUT high — expect +0x29 (7bit of 0x52)");
    i2c_scan();

    VL53L5CX_Configuration dev_a = {0}, dev_b = {0};
    bool ok_a = false, ok_b = false;

    vl53l5cx_esp_platform_init(&dev_a.platform, ADDR_DEFAULT);
    if (vl53l5cx_set_i2c_address(&dev_a, ADDR_A) == VL53L5CX_STATUS_OK &&
        cfg_one(&dev_a, "ToF-A") == VL53L5CX_STATUS_OK) {
        ok_a = true;
    } else {
        ESP_LOGW(TAG, "A fail — drop A XSHUT, try B alone");
        xshut(PIN_TOF_A_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    xshut(PIN_TOF_B_XSHUT, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_LOGI(TAG, "B XSHUT high — bus scan");
    i2c_scan();

    vl53l5cx_esp_platform_init(&dev_b.platform, ADDR_DEFAULT);
    if (cfg_one(&dev_b, "ToF-B") == VL53L5CX_STATUS_OK) {
        ok_b = true;
    } else {
        xshut(PIN_TOF_B_XSHUT, 0);
    }

    /* 仍失败：交换试「只开 A / 只开 B」默认地址 */
    if (!ok_a && !ok_b) {
        ESP_LOGW(TAG, "retry only-A then only-B @0x52");
        xshut(PIN_TOF_A_XSHUT, 0);
        xshut(PIN_TOF_B_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
        xshut(PIN_TOF_A_XSHUT, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
        i2c_scan();
        vl53l5cx_esp_platform_init(&dev_a.platform, ADDR_DEFAULT);
        if (cfg_one(&dev_a, "ToF-A@def") == VL53L5CX_STATUS_OK) {
            ok_a = true;
        } else {
            xshut(PIN_TOF_A_XSHUT, 0);
            vTaskDelay(pdMS_TO_TICKS(20));
            xshut(PIN_TOF_B_XSHUT, 1);
            vTaskDelay(pdMS_TO_TICKS(50));
            i2c_scan();
            vl53l5cx_esp_platform_init(&dev_b.platform, ADDR_DEFAULT);
            if (cfg_one(&dev_b, "ToF-B@def") == VL53L5CX_STATUS_OK) {
                ok_b = true;
            }
        }
    }

    ESP_LOGI(TAG, "RESULT A=%d B=%d (want 1 1)", (int)ok_a, (int)ok_b);
    if (!ok_a && !ok_b) {
        ESP_LOGE(TAG, "FAIL: no ToF — 3V3/GND/SDA21/SCL14/XSHUT38|39; scan 无 0x29=传感器没上电或不在总线上");
        return;
    }

    if (ok_a) {
        vl53l5cx_start_ranging(&dev_a);
    }
    if (ok_b) {
        vl53l5cx_start_ranging(&dev_b);
    }

    VL53L5CX_ResultsData res;
    while (1) {
        if (ok_a) {
            uint8_t ready = 0;
            if (vl53l5cx_check_data_ready(&dev_a, &ready) == VL53L5CX_STATUS_OK && ready) {
                vl53l5cx_get_ranging_data(&dev_a, &res);
                ESP_LOGI(TAG, "A center~ %d mm (zone32)", (int)res.distance_mm[32]);
            }
        }
        if (ok_b) {
            uint8_t ready = 0;
            if (vl53l5cx_check_data_ready(&dev_b, &ready) == VL53L5CX_STATUS_OK && ready) {
                vl53l5cx_get_ranging_data(&dev_b, &res);
                ESP_LOGI(TAG, "B center~ %d mm (zone32)", (int)res.distance_mm[32]);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
