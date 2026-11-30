#include "board_pins_bringup.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "oled_probe";

#define OLED_ADDR 0x3C

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;

static esp_err_t oled_write(const uint8_t *data, size_t len)
{
    return i2c_master_transmit(s_dev, data, len, 100);
}

static esp_err_t oled_cmd(uint8_t c)
{
    uint8_t buf[2] = {0x00, c};
    return oled_write(buf, 2);
}

static esp_err_t oled_init_hw(void)
{
    i2c_master_bus_config_t bcfg = {
        .i2c_port = I2C_PORT_NUM,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bcfg, &s_bus));

    i2c_device_config_t dcfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_ADDR,
        .scl_speed_hz = I2C_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(s_bus, &dcfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x3C fail — try 0x3D?");
        dcfg.device_address = 0x3D;
        err = i2c_master_bus_add_device(s_bus, &dcfg, &s_dev);
    }
    if (err != ESP_OK) {
        return err;
    }

    const uint8_t init_seq[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14,
        0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0xCF, 0xD9, 0xF1,
        0xDB, 0x40, 0xA4, 0xA6, 0xAF,
    };
    for (size_t i = 0; i < sizeof(init_seq); i++) {
        ESP_ERROR_CHECK(oled_cmd(init_seq[i]));
    }
    return ESP_OK;
}

static void oled_fill(bool on)
{
    oled_cmd(0x21); oled_cmd(0); oled_cmd(127);
    oled_cmd(0x22); oled_cmd(0); oled_cmd(7);
    uint8_t buf[129];
    buf[0] = 0x40;
    memset(buf + 1, on ? 0xFF : 0x00, 128);
    for (int page = 0; page < 8; page++) {
        oled_write(buf, sizeof(buf));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/oled_probe ====");
    ESP_LOGI(TAG, "SDA=%d SCL=%d addr=0x3C", PIN_I2C_SDA, PIN_I2C_SCL);
    nvs_flash_init();

    if (oled_init_hw() != ESP_OK) {
        ESP_LOGE(TAG, "FAIL: OLED not found");
        return;
    }
    ESP_LOGI(TAG, "OLED OK — blinking full/empty");

    while (1) {
        oled_fill(true);
        vTaskDelay(pdMS_TO_TICKS(800));
        oled_fill(false);
        vTaskDelay(pdMS_TO_TICKS(800));
    }
}
