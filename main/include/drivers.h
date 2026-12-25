#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "hal/adc_types.h"
#include "app_config.h"

esp_err_t board_io_init(void);
esp_err_t board_adc_read(adc_channel_t ch, int *raw);
bool      board_key1_pressed(void);
bool      board_key2_pressed(void);
int       board_key_adc_raw(void); /* 调试分压；未按≈高，KEY1/KEY2 各一档 */
void      board_buzzer_beep(int pattern);
void      board_lte_power(bool on);
void      board_cam_power(bool on);

esp_err_t tof_init(void);
/** 在 tof_task 内调用：双机 soft-I2C 下固件（与 tof_probe 同序） */
esp_err_t tof_ensure_hw(void);
bool      tof_hw_a_ok(void);
bool      tof_hw_b_ok(void);
esp_err_t tof_read_both(uint16_t a[APP_TOF_ZONE_N], uint16_t b[APP_TOF_ZONE_N]);
esp_err_t tof_enter_autonomous_irq(void);
esp_err_t tof_enter_active_mode(void);
bool      tof_irq_pending(void);
void      tof_irq_clear(void);

/* 避免与 esp32-camera 内部 cam_init 符号冲突 */
esp_err_t app_cam_init(void);
bool      app_cam_sensor_ok(void); /* 真机探针成功后才为 true */
bool      app_cam_last_was_stub(void);
void      app_cam_allow_retry(void); /* 串口 cam 再测前清 give_up */
void      app_cam_suspend(void);     /* 待机断电 */
esp_err_t app_cam_resume(void);    /* 唤醒/保持常开 */
esp_err_t app_cam_capture_gray(uint8_t **out_buf, int *w, int *h);
void      app_cam_release(uint8_t *buf);

esp_err_t oled_init(void);
bool      oled_is_ok(void);
void      oled_clear(void);
/** 启动加载页：title + 可选副行（ToF 固件下载期间勿调用，免抢 I2C） */
void      oled_show_boot(const char *title, const char *sub);
void      oled_show_main(uint32_t in_c, uint32_t out_c, int32_t occ);
/** 状态页：阈值 / 待机秒 / 电量（标签与主页区分） */
void      oled_show_params(uint32_t thresh, uint32_t idle_s, uint8_t bat_pct);
void      oled_show_status(uint8_t bat, const char *net, uint8_t alarm);
void      oled_power(bool on);

/* Air780E UART AT */
esp_err_t lte_init(void);
esp_err_t lte_power_on_sequence(void);
esp_err_t lte_power_off(void);
esp_err_t lte_wait_network(int timeout_ms);
esp_err_t lte_mqtt_connect(const char *host, int port, const char *client_id);
esp_err_t lte_mqtt_disconnect(void);
esp_err_t lte_mqtt_publish(const char *topic, const char *payload);
bool      lte_mqtt_is_ready(void);
void      lte_poll(void);
