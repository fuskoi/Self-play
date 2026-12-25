#pragma once

/*
 * 与主固件 main/include/board_pins.h 同一套引脚
 * （docs/SCH_Schematic1_2026-12-23.pdf）
 * 各 tests/*/main 经 INCLUDE_DIRS 引用本文件。
 */

#define PIN_I2C_SDA           6
#define PIN_I2C_SCL           5
#define PIN_TOF_A_XSHUT       44
#define PIN_TOF_B_XSHUT       7
#define PIN_TOF_INT           40

#define PIN_LTE_TX            16
#define PIN_LTE_RX            17
#define PIN_LTE_PWR_EN        4
#define PIN_LTE_RST           (-1)

#define PIN_BUZZER            15
#define PIN_KEY_ADC           2
#define PIN_BAT_ADC           1

#define PIN_CAM_PWR_EN        45  /* CAM_CTRL */
#define PIN_CAM_XCLK          46
#define PIN_CAM_PCLK          11
#define PIN_CAM_VSYNC         39
#define PIN_CAM_HREF          18
#define PIN_CAM_SCCB_SDA      42
#define PIN_CAM_SCCB_SCL      41
#define PIN_CAM_D0            13
#define PIN_CAM_D1            21
#define PIN_CAM_D2            47
#define PIN_CAM_D3            14
#define PIN_CAM_D4            12
#define PIN_CAM_D5            10
#define PIN_CAM_D6            9
#define PIN_CAM_D7            3
#define PIN_CAM_PWDN          38
#define PIN_CAM_RESET         43

#define I2C_PORT_NUM          0
#define I2C_FREQ_HZ           400000
#define LTE_UART_NUM          1
#define LTE_UART_BAUD         115200
