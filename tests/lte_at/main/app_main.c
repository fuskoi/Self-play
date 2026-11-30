#include "board_pins_bringup.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "lte_at";

static void uart_init(void)
{
    uart_config_t cfg = {
        .baud_rate = LTE_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(LTE_UART_NUM, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LTE_UART_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LTE_UART_NUM, PIN_LTE_TX, PIN_LTE_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static void at_send(const char *cmd)
{
    ESP_LOGI(TAG, ">> %s", cmd);
    uart_write_bytes(LTE_UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(LTE_UART_NUM, "\r\n", 2);
}

static void drain_rx(int ms)
{
    uint8_t buf[256];
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    while (xTaskGetTickCount() < end) {
        int n = uart_read_bytes(LTE_UART_NUM, buf, sizeof(buf) - 1, pdMS_TO_TICKS(50));
        if (n > 0) {
            buf[n] = 0;
            printf("%s", (char *)buf);
            fflush(stdout);
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/lte_at ====");
    ESP_LOGI(TAG, "ESP_TX=%d ESP_RX=%d EN=%d (mod needs own VBAT+GND)",
             PIN_LTE_TX, PIN_LTE_RX, PIN_LTE_PWR_EN);
    nvs_flash_init();

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_LTE_PWR_EN),
    };
    gpio_config(&out);
    gpio_set_level(PIN_LTE_PWR_EN, 1);
    ESP_LOGI(TAG, "EN=1, wait module boot...");
    vTaskDelay(pdMS_TO_TICKS(3000));

    uart_init();
    const char *cmds[] = {"AT", "ATI", "AT+CPIN?", "AT+CSQ", "AT+CGATT?"};
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        at_send(cmds[i]);
        drain_rx(2000);
    }
    ESP_LOGI(TAG, "done — if no OK, check wiring/power/SIM");
}
