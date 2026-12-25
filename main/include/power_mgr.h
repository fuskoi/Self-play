#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

esp_err_t battery_init(void);
uint16_t  battery_read_mv(void);
uint8_t   battery_percent(void);
bool      battery_is_low(void);
bool      battery_is_crit(void);
/* 验收用例T5：毫伏>0 强制模拟电压；为 0 则取消模拟 */
void      battery_set_sim_mv(uint16_t mv);

void standby_request_enter(void);
void standby_service(void); /* 在电源任务中调用 */
/* 软待机退出：来人 / 按键；reason 仅用于日志 */
void standby_exit(const char *reason);
uint32_t standby_last_exit_ms(void); /* 0=从未退出；用于空闲计时防立刻再睡 */
/* 进待机后的 ToF 唤醒是否已过稳定窗（按键唤醒不受限） */
bool standby_tof_wake_allowed(void);
bool standby_woke_from_tof(void);