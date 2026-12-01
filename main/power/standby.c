#include "power_mgr.h"
#include "drivers.h"
#include "app_config.h"
#include "tasks_api.h"
#include "board_pins.h"
#include "esp_sleep.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

static const char *TAG = "standby";
static bool s_request;
static bool s_woke_tof;

void standby_request_enter(void)
{
    s_request = true;
    xEventGroupSetBits(app_events(), EVT_ENTER_STANDBY);
}

bool standby_woke_from_tof(void)
{
    return s_woke_tof;
}

void standby_service(void)
{
    if (!s_request) return;
    s_request = false;

    app_state_t *st = app_state_get();
    app_state_lock();
    st->sys_mode = SYS_MODE_STANDBY;
    app_state_unlock();

    ESP_LOGI(TAG, "enter standby");
    oled_power(false);
    board_lte_power(false);
    board_cam_power(false);

#if defined(BOARD_S3_BRINGUP) && BOARD_S3_BRINGUP
    /*
     * 飞线联调：软 I2C + INT 常未接，light sleep 后挥手无法唤醒。
     * 只做“软待机”，由 tof_task 轮询近距后清 SYS_MODE 拉回 ACTIVE。
     */
    tof_enter_active_mode();
    ESP_LOGI(TAG, "soft standby (poll wake, no light sleep)");
    return;
#else
    tof_enter_autonomous_irq();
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
    oled_power(true);

    app_state_lock();
    st->sys_mode = SYS_MODE_ACTIVE;
    app_state_unlock();

    xEventGroupSetBits(app_events(), EVT_EXIT_STANDBY | EVT_UI_REFRESH | EVT_TELEMETRY_PUSH);
    ESP_LOGI(TAG, "exit standby, tof_wake=%d", (int)s_woke_tof);
#endif
}