#include "power_mgr.h"
#include "drivers.h"
#include "app_config.h"
#include "tasks_api.h"
#include "board_pins.h"
#include "esp_sleep.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

static const char *TAG = "standby";
static bool s_request;
static bool s_woke_tof;
static uint32_t s_exit_ms;
static uint32_t s_enter_ms;

void standby_request_enter(void)
{
    s_request = true;
    xEventGroupSetBits(app_events(), EVT_ENTER_STANDBY);
}

bool standby_woke_from_tof(void)
{
    return s_woke_tof;
}

void standby_exit(const char *reason)
{
    app_state_t *st = app_state_get();
    app_state_lock();
    if (st->sys_mode != SYS_MODE_STANDBY) {
        app_state_unlock();
        return;
    }
    st->sys_mode = SYS_MODE_ACTIVE;
    app_state_unlock();

    s_exit_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    oled_power(true);
    if (app_cam_resume() != ESP_OK) {
        ESP_LOGW(TAG, "cam resume after standby failed");
    }
    xEventGroupSetBits(app_events(), EVT_EXIT_STANDBY | EVT_UI_REFRESH | EVT_TELEMETRY_PUSH);
    ESP_LOGI(TAG, "exit standby (%s)", reason ? reason : "?");
}

uint32_t standby_last_exit_ms(void)
{
    return s_exit_ms;
}

bool standby_tof_wake_allowed(void)
{
    app_state_t *st = app_state_get();
    app_state_lock();
    sys_mode_t mode = st->sys_mode;
    app_state_unlock();
    if (mode != SYS_MODE_STANDBY || s_enter_ms == 0) {
        return false;
    }
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    return (now - s_enter_ms) >= APP_STANDBY_WAKE_GRACE_MS;
}

void standby_service(void)
{
    if (!s_request) {
        return;
    }
    s_request = false;

    app_state_t *st = app_state_get();
    app_state_lock();
    if (st->sys_mode == SYS_MODE_STANDBY) {
        app_state_unlock();
        return;
    }
    st->sys_mode = SYS_MODE_STANDBY;
    app_state_unlock();

    s_enter_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    ESP_LOGI(TAG, "enter standby");
    oled_power(false);
    board_lte_power(false);
    app_cam_suspend();

#if APP_HARD_STANDBY
    /*
     * 硬待机：TOF 自主测距 + GPIO 唤醒 light sleep。
     * ToF INT 不可靠时保持 APP_HARD_STANDBY=0（软待机）。
     */
    tof_enter_autonomous_irq();
    /* 给 wifi_mqtt_task 一点时间处理 EVT_ENTER_STANDBY 并 stop */
    vTaskDelay(pdMS_TO_TICKS(50));
    if (PIN_TOF_INT >= 0) {
        gpio_wakeup_enable((gpio_num_t)PIN_TOF_INT, GPIO_INTR_LOW_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_light_sleep_start();
        s_woke_tof = tof_irq_pending() || (gpio_get_level((gpio_num_t)PIN_TOF_INT) == 0);
    } else {
        s_woke_tof = false;
    }
    tof_irq_clear();
    tof_enter_active_mode();
    standby_exit(s_woke_tof ? "tof_int" : "gpio_wake");
#else
    /*
     * 软待机：保持当前连续测距，勿再 tof_enter_active_mode（会卡数百 ms，空场易误醒）。
     * 唤醒：按键立刻；ToF 须过稳定窗 + 相对空场背景明显变近。
     */
    s_woke_tof = false;
    ESP_LOGI(TAG, "soft standby (poll/key wake, grace %d ms)", APP_STANDBY_WAKE_GRACE_MS);
#endif
}
