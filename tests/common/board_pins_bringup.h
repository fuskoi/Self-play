#pragma once

/*
 * ESP32-S3-CAM 联调公共引脚（与 main/include/board_pins_s3_bringup.h 一致）
 * 各 tests/*/main 通过 INCLUDE_DIRS 引用本文件。
 *
 * OLED/ToF: SDA=21 SCL=14
 * ToF-A XSHUT=38  ToF-B XSHUT=39  INT=40
 * 蜂鸣器=1
 * 4G: TX=41 RX=42 EN=47（模组另供 VBAT，共地）
 * 相机: Freenove 类板载 DVP
 */

#define PIN_I2C_SDA           21
#define PIN_I2C_SCL           14
#define PIN_TOF_A_XSHUT       38
#define PIN_TOF_B_XSHUT       39
#define PIN_TOF_INT           40

#define PIN_LTE_TX            41
#define PIN_LTE_RX            42
#define PIN_LTE_PWR_EN        47
#define PIN_LTE_RST           (-1)

#define PIN_BUZZER            1
#define PIN_KEY_ADC           2

#define PIN_CAM_PWR_EN        (-1)
#define PIN_CAM_XCLK          15
#define PIN_CAM_PCLK          13
#define PIN_CAM_VSYNC         6
#define PIN_CAM_HREF          7
#define PIN_CAM_SCCB_SDA      4
#define PIN_CAM_SCCB_SCL      5
#define PIN_CAM_D0            11
#define PIN_CAM_D1            9
#define PIN_CAM_D2            8
#define PIN_CAM_D3            10
#define PIN_CAM_D4            12
#define PIN_CAM_D5            18
#define PIN_CAM_D6            17
#define PIN_CAM_D7            16
#define PIN_CAM_PWDN          (-1)
#define PIN_CAM_RESET         (-1)

#define I2C_PORT_NUM          0
#define I2C_FREQ_HZ           400000
#define LTE_UART_NUM          1
#define LTE_UART_BAUD         115200
