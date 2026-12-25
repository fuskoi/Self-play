#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* I2C0：ToF + OLED（软件 bit-bang，避开 IDF6 硬件 I2C 中断崩溃） */
esp_err_t i2c_bus_ensure_init(void);

/** 兼容旧接口；软总线恒为 NULL */
void *i2c_bus_handle(void);

/** 7-bit 地址写 */
esp_err_t i2c_bus_write(uint8_t addr7, const uint8_t *data, size_t len, int timeout_ms);

/** 7-bit 地址：先写后读（repeated start） */
esp_err_t i2c_bus_write_read(uint8_t addr7, const uint8_t *wdata, size_t wlen,
                             uint8_t *rdata, size_t rlen, int timeout_ms);

void i2c_bus_lock(void);
void i2c_bus_unlock(void);

void i2c_bus_scan(const char *tag);
bool i2c_bus_probe(uint8_t addr7);
/** 总线恢复：释放 SDA 后拨 SCL，避免从设备卡死后新器件扫不到 */
void i2c_bus_recover(void);
