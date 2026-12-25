#include "board_pins.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "lte_at";

static void uart_deinit(void)
{
    uart_driver_delete(LTE_UART_NUM);
}

static void uart_init(int tx, int rx)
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
    ESP_ERROR_CHECK(uart_set_pin(LTE_UART_NUM, tx, rx,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static void at_send(const char *cmd)
{
    ESP_LOGI(TAG, ">> %s", cmd);
    uart_write_bytes(LTE_UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(LTE_UART_NUM, "\r\n", 2);
}

static int drain_rx(int ms)
{
    uint8_t buf[256];
    int total = 0;
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    while (xTaskGetTickCount() < end) {
        int n = uart_read_bytes(LTE_UART_NUM, buf, sizeof(buf) - 1, pdMS_TO_TICKS(50));
        if (n > 0) {
            buf[n] = 0;
            printf("%s", (char *)buf);
            fflush(stdout);
            total += n;
        }
    }
    return total;
}

static bool probe_at(int tx, int rx, const char *tag)
{
    ESP_LOGI(TAG, "---- try %s: ESP_TX=%d ESP_RX=%d ----", tag, tx, rx);
    uart_init(tx, rx);

    ESP_LOGI(TAG, "listen boot text 3s...");
    int boot = drain_rx(3000);
    if (boot > 0) {
        ESP_LOGI(TAG, "got %d boot bytes", boot);
    }

    for (int i = 0; i < 10; i++) {
        at_send("AT");
        int n = drain_rx(800);
        if (n > 0) {
            ESP_LOGI(TAG, "AT OK on %s (TX=%d RX=%d)", tag, tx, rx);
            return true;
        }
        ESP_LOGW(TAG, "AT try %d: no RX", i + 1);
    }
    uart_deinit();
    return false;
}

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/lte_at ====");
    ESP_LOGI(TAG, "原理图默认: TX=%d(→4G_RX) RX=%d(←4G_TX) EN=%d",
             PIN_LTE_TX, PIN_LTE_RX, PIN_LTE_PWR_EN);
    ESP_LOGI(TAG, "灯亮=有电；无 OK=多半串口脚反了或没接到 AT 口");
    nvs_flash_init();

    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_LTE_PWR_EN),
    };
    gpio_config(&out);
    gpio_set_level(PIN_LTE_PWR_EN, 1);
    ESP_LOGI(TAG, "4G_EN=1, wait module boot 5s...");
    vTaskDelay(pdMS_TO_TICKS(5000));

    /* 1) 原理图方向  2) TX/RX 对调 */
    bool ok = probe_at(PIN_LTE_TX, PIN_LTE_RX, "schematic");
    if (!ok) {
        ok = probe_at(PIN_LTE_RX, PIN_LTE_TX, "swapped");
    }

    if (!ok) {
        ESP_LOGE(TAG, "两种接线都无回包 — 查 16/17 是否焊到模组 AT UART，或量模组 TX 有无波形");
        return;
    }

    ESP_LOGI(TAG, "AT 通了，继续查卡与注网...");
    const char *cmds[] = {
        "ATI",
        "AT+CPIN?",
        "AT+CSQ",
        "AT+CEREG?",
        "AT+CGATT?",
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        at_send(cmds[i]);
        drain_rx(2500);
    }
    ESP_LOGI(TAG, "done — 期望 OK / READY / +CSQ");
}
