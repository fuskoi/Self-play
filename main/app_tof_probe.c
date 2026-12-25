#include "board_pins.h"
#include "i2c_bus.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vl53l5cx_api.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "tof_probe";

#define ADDR_DEFAULT  VL53L5CX_DEFAULT_I2C_ADDRESS /* 0x52 → 7bit 0x29 */
#define ADDR_A        ((uint16_t)0x54)             /* 7bit 0x2A */

static void xshut(int pin, int level)
{
    gpio_set_level((gpio_num_t)pin, level);
}

/** 只探已知地址，避免全总线扫描拖太久 */
static void scan_known(const char *tag)
{
    static const uint8_t addrs[] = {0x29, 0x2A, 0x3C, 0x3D};
    ESP_LOGI(TAG, "probe [%s]", tag ? tag : "");
    for (size_t i = 0; i < sizeof(addrs); i++) {
        if (i2c_bus_probe(addrs[i])) {
            ESP_LOGI(TAG, "  found 0x%02X", addrs[i]);
        }
    }
}

static uint8_t cfg_one(VL53L5CX_Configuration *dev, const char *name)
{
    uint8_t alive = 0;
    uint8_t st = vl53l5cx_is_alive(dev, &alive);
    if (st != VL53L5CX_STATUS_OK || !alive) {
        ESP_LOGE(TAG, "%s not alive st=%u alive=%u (addr8=0x%02X)",
                 name, st, alive, (unsigned)dev->platform.address);
        return VL53L5CX_STATUS_ERROR;
    }
    ESP_LOGI(TAG, "%s alive, init (FW download via soft-I2C, may take ~30s)...", name);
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

static bool bringup_one(VL53L5CX_Configuration *dev, int xshut_pin, uint16_t want_addr8,
                        bool do_readdr, const char *name)
{
    xshut(xshut_pin, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    xshut(xshut_pin, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    bool at29 = i2c_bus_probe(0x29);
    bool at2a = i2c_bus_probe(0x2A);
    ESP_LOGI(TAG, "%s probe 7bit: 0x29=%d 0x2A=%d", name, (int)at29, (int)at2a);

    uint16_t cur;
    if (do_readdr) {
        /* A：0x29 或已在 0x2A 都可以 */
        if (at29) {
            cur = ADDR_DEFAULT;
        } else if (at2a) {
            cur = ADDR_A;
        } else {
            ESP_LOGE(TAG, "%s no ACK", name);
            return false;
        }
    } else {
        /* B：必须是默认 0x29，不能误用 A 的 0x2A */
        if (!at29) {
            ESP_LOGW(TAG, "%s need 0x29=1 (got 0x2A=%d) — not a real B", name, (int)at2a);
            return false;
        }
        cur = ADDR_DEFAULT;
    }

    vl53l5cx_esp_platform_init(&dev->platform, cur);

    if (do_readdr && cur != want_addr8) {
        if (vl53l5cx_set_i2c_address(dev, want_addr8) != VL53L5CX_STATUS_OK) {
            ESP_LOGW(TAG, "%s set_i2c_address 0x%02X fail (cur was 0x%02X)",
                     name, want_addr8, cur);
            return false;
        }
    } else if (do_readdr && cur == want_addr8) {
        ESP_LOGI(TAG, "%s already @0x%02X, skip readdr", name, want_addr8);
        dev->platform.address = want_addr8;
    }

    return cfg_one(dev, name) == VL53L5CX_STATUS_OK;
}

static void tof_probe_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "==== APP_RUN_TOF_PROBE (heap cfg, task stack 8K) ====");
    ESP_LOGI(TAG, "SDA=%d SCL=%d XSHUT_A=%d XSHUT_B=%d INT=%d",
             PIN_I2C_SDA, PIN_I2C_SCL, PIN_TOF_A_XSHUT, PIN_TOF_B_XSHUT, PIN_TOF_INT);
    ESP_LOGI(TAG, "sizeof(VL53L5CX_Configuration)=%u (must NOT be on main stack)",
             (unsigned)sizeof(VL53L5CX_Configuration));

    nvs_flash_init();
    ESP_ERROR_CHECK(i2c_bus_ensure_init());

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_TOF_A_XSHUT) | (1ULL << PIN_TOF_B_XSHUT),
    };
    gpio_config(&out);
    if (PIN_TOF_INT >= 0) {
        gpio_config_t in = {
            .mode = GPIO_MODE_INPUT,
            .pin_bit_mask = (1ULL << PIN_TOF_INT),
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&in);
    }

    xshut(PIN_TOF_A_XSHUT, 0);
    xshut(PIN_TOF_B_XSHUT, 0);
    vTaskDelay(pdMS_TO_TICKS(200));

    ESP_LOGI(TAG, "both XSHUT low — expect OLED only");
    scan_known("both LPN low");

    /* ~2KB+/个，绝不能放 main_task(3.5KB) 栈上 */
    VL53L5CX_Configuration *dev_a = calloc(1, sizeof(*dev_a));
    VL53L5CX_Configuration *dev_b = calloc(1, sizeof(*dev_b));
    if (!dev_a || !dev_b) {
        ESP_LOGE(TAG, "calloc Configuration failed");
        free(dev_a);
        free(dev_b);
        vTaskDelete(NULL);
        return;
    }

    bool ok_a = false, ok_b = false;

    ESP_LOGI(TAG, "--- bring up ToF-A (readdr → 0x54) ---");
    ok_a = bringup_one(dev_a, PIN_TOF_A_XSHUT, ADDR_A, true, "ToF-A");
    if (!ok_a) {
        ESP_LOGW(TAG, "A fail — drop A XSHUT, try B alone");
        xshut(PIN_TOF_A_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    ESP_LOGI(TAG, "--- bring up ToF-B (stay @0x52) ---");
    ok_b = bringup_one(dev_b, PIN_TOF_B_XSHUT, ADDR_DEFAULT, false, "ToF-B");
    if (!ok_b) {
        xshut(PIN_TOF_B_XSHUT, 0);
    }

    if (!ok_a && !ok_b) {
        ESP_LOGW(TAG, "retry only-A then only-B");
        xshut(PIN_TOF_A_XSHUT, 0);
        xshut(PIN_TOF_B_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(100));
        ok_a = bringup_one(dev_a, PIN_TOF_A_XSHUT, ADDR_DEFAULT, false, "ToF-A@alone");
        if (!ok_a) {
            xshut(PIN_TOF_A_XSHUT, 0);
            vTaskDelay(pdMS_TO_TICKS(50));
            ok_b = bringup_one(dev_b, PIN_TOF_B_XSHUT, ADDR_DEFAULT, false, "ToF-B@alone");
        }
    }

    ESP_LOGI(TAG, "RESULT A=%d B=%d (want 1 1)", (int)ok_a, (int)ok_b);
    if (!ok_a && !ok_b) {
        ESP_LOGE(TAG, "FAIL: no ToF — check 3V3/GND/SDA%d/SCL%d/XSHUT%d|%d",
                 PIN_I2C_SDA, PIN_I2C_SCL, PIN_TOF_A_XSHUT, PIN_TOF_B_XSHUT);
        free(dev_a);
        free(dev_b);
        vTaskDelete(NULL);
        return;
    }

    if (ok_a) {
        vl53l5cx_start_ranging(dev_a);
    }
    if (ok_b) {
        vl53l5cx_start_ranging(dev_b);
    }

    VL53L5CX_ResultsData *res = calloc(1, sizeof(*res));
    if (!res) {
        ESP_LOGE(TAG, "calloc ResultsData failed");
        free(dev_a);
        free(dev_b);
        vTaskDelete(NULL);
        return;
    }

    while (1) {
        if (ok_a) {
            uint8_t ready = 0;
            if (vl53l5cx_check_data_ready(dev_a, &ready) == VL53L5CX_STATUS_OK && ready) {
                vl53l5cx_get_ranging_data(dev_a, res);
                ESP_LOGI(TAG, "A center~ %d mm (zone32)", (int)res->distance_mm[32]);
            }
        }
        if (ok_b) {
            uint8_t ready = 0;
            if (vl53l5cx_check_data_ready(dev_b, &ready) == VL53L5CX_STATUS_OK && ready) {
                vl53l5cx_get_ranging_data(dev_b, res);
                ESP_LOGI(TAG, "B center~ %d mm (zone32)", (int)res->distance_mm[32]);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void app_run_tof_probe(void)
{
    /* Configuration ~2KB+ each；main_task 默认仅 3584，必须独立大栈任务 */
    BaseType_t ok = xTaskCreate(tof_probe_task, "tof_probe", 8192, NULL, 5, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreate tof_probe failed");
        return;
    }
    /* app_main 返回后 main_task 仍在；本任务自己跑 */
    vTaskDelay(portMAX_DELAY);
}
