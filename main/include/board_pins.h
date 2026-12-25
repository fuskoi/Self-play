#pragma once

#include "hal/adc_types.h"

/*
 * 板级引脚（对齐 docs/SCH_Schematic1_2026-12-23.pdf）
 * 4G_RST 仅座子预留、不进 MCU；复位靠 EN 断电 + AT。
 *
 * 相对旧版 docs/4.pdf：CAM_CTRL↔HREF 对调；XCLK/PCLK/Y 数据脚重排；
 * TOF_INT→IO40、相机 RESET→IO43(TXD0)。
 */

/* I²C0：双 ToF + OLED */
#define PIN_I2C_SDA           6
#define PIN_I2C_SCL           5

/* ToF */
#define PIN_TOF_A_XSHUT       44  /* LPN1 */
#define PIN_TOF_B_XSHUT       7   /* LPN2 */
#define PIN_TOF_INT           40  /* 共网 TOF_INT */

/* 4G：EN + UART（TX/RX 与网名对调后 AT 通） */
#define PIN_LTE_TX            16
#define PIN_LTE_RX            17
#define PIN_LTE_PWR_EN        4
#define PIN_LTE_RST           (-1)
#define PIN_LTE_PWRKEY        PIN_LTE_RST

#define PIN_CAM_PWR_EN        45  /* CAM_CTRL → 1V5/2V8 LDO CE */

/* GC0308 DVP（8bit=Y2..Y9） */
#define PIN_CAM_XCLK          46  /* MCIK */
#define PIN_CAM_PCLK          11
#define PIN_CAM_VSYNC         39
#define PIN_CAM_HREF          18
#define PIN_CAM_SCCB_SDA      42
#define PIN_CAM_SCCB_SCL      41
#define PIN_CAM_D0            13  /* Y2 */
#define PIN_CAM_D1            21  /* Y3 */
#define PIN_CAM_D2            47  /* Y4 */
#define PIN_CAM_D3            14  /* Y5 */
#define PIN_CAM_D4            12  /* Y6 */
#define PIN_CAM_D5            10  /* Y7 */
#define PIN_CAM_D6            9   /* Y8 */
#define PIN_CAM_D7            3   /* Y9 */
#define PIN_CAM_PWDN          38
#define PIN_CAM_RESET         43  /* TXD0 */

#define PIN_BUZZER            15
#define PIN_KEY_ADC           2
#define PIN_BAT_ADC           1
#define PIN_CHAG_EN           (-1)

#define PIN_KEY1              PIN_KEY_ADC
#define PIN_KEY2              PIN_KEY_ADC

#define I2C_PORT_NUM          I2C_NUM_0
#define I2C_FREQ_HZ           400000

#define LTE_UART_NUM          UART_NUM_1
#define LTE_UART_BAUD         115200

#define BAT_ADC_CHANNEL       ADC_CHANNEL_0  /* GPIO1 */
#define KEY_ADC_CHANNEL       ADC_CHANNEL_1  /* GPIO2 */

/* 1=根目录只跑双 ToF 单测；0=整机。备份入口见 tests/ridership_full/ */
#ifndef APP_RUN_TOF_PROBE
#define APP_RUN_TOF_PROBE 0
#endif
