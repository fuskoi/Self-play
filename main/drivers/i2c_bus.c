#include "i2c_bus.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include <stdbool.h>

/*
 * 软件 I2C：引脚一次配成开漏，bit-bang 只用 W1TS/W1TC（不调 gpio_set_direction）。
 * 每位改 direction 会进临界区，扫总线/下固件时会饿死中断 → Interrupt WDT。
 */

static const char *TAG = "i2c_bus";
static SemaphoreHandle_t s_mtx;
static bool s_inited;

#define SDA_NUM PIN_I2C_SDA
#define SCL_NUM PIN_I2C_SCL
#define HALF_US 4
#define STRETCH_US 300

static void soft_yield_occasionally(void)
{
    static uint16_t s_n;
    if ((++s_n & 0x07) == 0) {
        vTaskDelay(1);
    } else {
        taskYIELD();
    }
}

/* 开漏：写 0=拉低，写 1=释放（靠上拉）——不改 direction */
static inline void sda_rel(void)
{
    gpio_ll_set_level(&GPIO, SDA_NUM, 1);
}

static inline void sda_drv0(void)
{
    gpio_ll_set_level(&GPIO, SDA_NUM, 0);
}

static inline int sda_read(void)
{
    return gpio_ll_get_level(&GPIO, SDA_NUM);
}

static inline void scl_drv0(void)
{
    gpio_ll_set_level(&GPIO, SCL_NUM, 0);
}

static inline void scl_rel(void)
{
    gpio_ll_set_level(&GPIO, SCL_NUM, 1);
    int n = STRETCH_US;
    while (!gpio_ll_get_level(&GPIO, SCL_NUM) && n-- > 0) {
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
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config: %s", esp_err_to_name(err));
        return err;
    }
    sda_rel();
    scl_rel();

    s_inited = true;
    ESP_LOGI(TAG, "I2C soft-OD SDA=%d SCL=%d (ll, no dir-toggle)",
             PIN_I2C_SDA, PIN_I2C_SCL);
    return ESP_OK;
}

void *i2c_bus_handle(void)
{
    return NULL;
}

esp_err_t i2c_bus_write(uint8_t addr7, const uint8_t *data, size_t len, int timeout_ms)
{
    (void)timeout_ms;
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    i2c_bus_lock();
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 0))) {
        soft_stop();
        i2c_bus_unlock();
        return ESP_FAIL;
    }
    for (size_t i = 0; i < len; i++) {
        if (!soft_write_byte(data[i])) {
            soft_stop();
            i2c_bus_unlock();
            return ESP_FAIL;
        }
    }
    soft_stop();
    i2c_bus_unlock();
    soft_yield_occasionally();
    return ESP_OK;
}

esp_err_t i2c_bus_write_read(uint8_t addr7, const uint8_t *wdata, size_t wlen,
                             uint8_t *rdata, size_t rlen, int timeout_ms)
{
    (void)timeout_ms;
    if (!s_inited || !rdata || rlen == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    i2c_bus_lock();
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 0))) {
        soft_stop();
        i2c_bus_unlock();
        return ESP_FAIL;
    }
    for (size_t i = 0; i < wlen; i++) {
        if (!soft_write_byte(wdata[i])) {
            soft_stop();
            i2c_bus_unlock();
            return ESP_FAIL;
        }
    }
    soft_start();
    if (!soft_write_byte((uint8_t)((addr7 << 1) | 1))) {
        soft_stop();
        i2c_bus_unlock();
        return ESP_FAIL;
    }
    for (size_t i = 0; i < rlen; i++) {
        rdata[i] = soft_read_byte(i + 1 == rlen);
    }
    soft_stop();
    i2c_bus_unlock();
    soft_yield_occasionally();
    return ESP_OK;
}

void i2c_bus_lock(void)
{
    if (s_mtx) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
    }
}

void i2c_bus_unlock(void)
{
    if (s_mtx) {
        xSemaphoreGive(s_mtx);
    }
}

bool i2c_bus_probe(uint8_t addr7)
{
    if (!s_inited || addr7 == 0 || addr7 >= 127) {
        return false;
    }
    i2c_bus_lock();
    soft_start();
    int ack = soft_write_byte((uint8_t)((addr7 << 1) | 0));
    soft_stop();
    i2c_bus_unlock();
    return ack != 0;
}

void i2c_bus_scan(const char *tag)
{
    if (!s_inited) {
        ESP_LOGW(TAG, "scan skipped (bus not ready)");
        return;
    }
    ESP_LOGI(TAG, "scan [%s] ...", tag ? tag : "");
    int n = 0;
    for (uint8_t a = 1; a < 127; a++) {
        if (i2c_bus_probe(a)) {
            ESP_LOGI(TAG, "  found 0x%02X", a);
            n++;
        }
        if ((a & 0x0F) == 0) {
            vTaskDelay(1);
        }
    }
    if (n == 0) {
        ESP_LOGW(TAG, "  (none)");
    }
}
