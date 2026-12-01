#include "board_pins_bringup.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 与主工程一致：软 I2C，避开 IDF6 硬件中断崩溃 */

static const char *TAG = "i2c_bus";
static SemaphoreHandle_t s_mtx;
static bool s_inited;

#define SDA ((gpio_num_t)PIN_I2C_SDA)
#define SCL ((gpio_num_t)PIN_I2C_SCL)
#define HALF_US 5
#define STRETCH_US 2000

static inline void sda_rel(void) { gpio_set_direction(SDA, GPIO_MODE_INPUT); }
static inline void sda_drv0(void)
{
    gpio_set_level(SDA, 0);
    gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
}
static inline int sda_read(void) { return gpio_get_level(SDA); }
static inline void scl_drv0(void)
{
    gpio_set_level(SCL, 0);
    gpio_set_direction(SCL, GPIO_MODE_OUTPUT);
}
static inline void scl_rel(void)
{
    gpio_set_direction(SCL, GPIO_MODE_INPUT);
    int n = STRETCH_US;
    while (!gpio_get_level(SCL) && n-- > 0) {
        esp_rom_delay_us(1);
    }
}

static void soft_start(void)
{
    sda_rel();
    scl_rel();
    esp_rom_delay_us(HALF_US);
    sda_drv0();
    esp_rom_delay_us(HALF_US);
    scl_drv0();
}

static void soft_stop(void)
{
    sda_drv0();
    esp_rom_delay_us(HALF_US);
    scl_rel();
    esp_rom_delay_us(HALF_US);
    sda_rel();
    esp_rom_delay_us(HALF_US);
}

static int soft_write_byte(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        if ((b >> i) & 1) {
            sda_rel();
        } else {
            sda_drv0();
        }
        esp_rom_delay_us(HALF_US);
        scl_rel();
        esp_rom_delay_us(HALF_US);
        scl_drv0();
    }
    sda_rel();
    esp_rom_delay_us(HALF_US);
    scl_rel();
    esp_rom_delay_us(HALF_US);
    int ack = !sda_read();
    scl_drv0();
    return ack;
}

static uint8_t soft_read_byte(int nack)
{
    uint8_t b = 0;
    sda_rel();
    for (int i = 7; i >= 0; i--) {
        esp_rom_delay_us(HALF_US);
        scl_rel();
        esp_rom_delay_us(HALF_US);
        if (sda_read()) {
            b |= (uint8_t)(1u << i);
        }
        scl_drv0();
    }
    if (nack) {
        sda_rel();
    } else {
        sda_drv0();
    }
    esp_rom_delay_us(HALF_US);
    scl_rel();
    esp_rom_delay_us(HALF_US);
    scl_drv0();
    sda_rel();
    return b;
}

esp_err_t i2c_bus_ensure_init(void)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutex();
        if (!s_mtx) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_inited) {
        return ESP_OK;
    }
    gpio_config_t io = {
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pin_bit_mask = (1ULL << PIN_I2C_SDA) | (1ULL << PIN_I2C_SCL),
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        return err;
    }
    sda_rel();
    scl_rel();
    s_inited = true;
    ESP_LOGI(TAG, "I2C soft SDA=%d SCL=%d (no HW IRQ)", PIN_I2C_SDA, PIN_I2C_SCL);
    return ESP_OK;
}

esp_err_t i2c_bus_write(uint8_t addr7, const uint8_t *data, size_t len, int timeout_ms)
{
    (void)timeout_ms;
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 0))) {
        soft_stop();
        xSemaphoreGive(s_mtx);
        return ESP_FAIL;
    }
    for (size_t i = 0; i < len; i++) {
        if (!soft_write_byte(data[i])) {
            soft_stop();
            xSemaphoreGive(s_mtx);
            return ESP_FAIL;
        }
    }
    soft_stop();
    xSemaphoreGive(s_mtx);
    return ESP_OK;
}

esp_err_t i2c_bus_write_read(uint8_t addr7, const uint8_t *wdata, size_t wlen,
                             uint8_t *rdata, size_t rlen, int timeout_ms)
{
    (void)timeout_ms;
    if (!s_inited || !rdata || rlen == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 0))) {
        soft_stop();
        xSemaphoreGive(s_mtx);
        return ESP_FAIL;
    }
    for (size_t i = 0; i < wlen; i++) {
        if (!soft_write_byte(wdata[i])) {
            soft_stop();
            xSemaphoreGive(s_mtx);
            return ESP_FAIL;
        }
    }
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 1))) {
        soft_stop();
        xSemaphoreGive(s_mtx);
        return ESP_FAIL;
    }
    for (size_t i = 0; i < rlen; i++) {
        rdata[i] = soft_read_byte(i + 1 == rlen);
    }
    soft_stop();
    xSemaphoreGive(s_mtx);
    return ESP_OK;
}

void i2c_scan(void)
{
    if (!s_inited) {
        return;
    }
    ESP_LOGI(TAG, "scan ...");
    int n = 0;
    for (uint8_t a = 1; a < 127; a++) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        soft_start();
        int ack = soft_write_byte((uint8_t)((a << 1) | 0));
        soft_stop();
        xSemaphoreGive(s_mtx);
        if (ack) {
            ESP_LOGI(TAG, "  found 0x%02X", a);
            n++;
        }
    }
    if (!n) {
        ESP_LOGW(TAG, "  (none)");
    }
}

void *i2c_bus_handle(void)
{
    return NULL;
}
