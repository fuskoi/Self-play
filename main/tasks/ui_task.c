#include "tasks_api.h"
#include "app_config.h"
#include "drivers.h"
#include "net_proto.h"
#include "power_mgr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"

extern void ui_render_main(void);

static const char *TAG = "ui";

void ui_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "start");
    uint8_t page = 0;
    uint32_t key1_down_ms = 0;
    bool key1_long_done = false;

    while (1) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);

        /* 软待机：任意键唤醒（验收 T6） */
        {
            app_state_t *st = app_state_get();
            app_state_lock();
            sys_mode_t mode = st->sys_mode;
            app_state_unlock();
            if (mode == SYS_MODE_STANDBY) {
                if (board_key1_pressed() || board_key2_pressed()) {
                    standby_exit("key");
                    key1_down_ms = 0;
                    key1_long_done = false;
                    vTaskDelay(pdMS_TO_TICKS(280));
                }
                vTaskDelay(pdMS_TO_TICKS(APP_UI_PERIOD_MS));
                continue;
            }
        }

        /* KEY1：短按切页；长按 5s 清零 */
        if (board_key1_pressed()) {
            if (key1_down_ms == 0) {
                key1_down_ms = now;
                key1_long_done = false;
            } else {
                uint32_t held = now - key1_down_ms;
                if (!key1_long_done && held >= 5000) {
                    app_state_t *st = app_state_get();
                    app_state_lock();
                    proto_handle_command("{\"cmd\":\"clear_daily\"}", st);
                    app_state_persist_counts();
                    app_state_unlock();
                    board_buzzer_beep(2);
                    key1_long_done = true;
                    xEventGroupSetBits(app_events(), EVT_UI_REFRESH | EVT_TELEMETRY_PUSH);
                    ESP_LOGI(TAG, "long press clear_daily");
                }
            }
        } else {
            if (key1_down_ms != 0 && !key1_long_done) {
                uint32_t held = now - key1_down_ms;
                if (held < 800) {
                    page ^= 1;
                    xEventGroupSetBits(app_events(), EVT_UI_REFRESH);
                }
            }
            key1_down_ms = 0;
            key1_long_done = false;
        }

        /* KEY2：短按切换 wifi/lte/auto；长按 3s 软复位重启 */
        {
            static uint32_t key2_down_ms = 0;
            static bool key2_long_done = false;
            bool key2 = board_key2_pressed();
            if (key2) {
                if (key2_down_ms == 0) {
                    key2_down_ms = now;
                    key2_long_done = false;
                } else if (!key2_long_done && (now - key2_down_ms) >= 3000) {
                    key2_long_done = true;
                    ESP_LOGW(TAG, "KEY2 long press — board reset (esp_restart)");
                    board_buzzer_beep(2);
                    vTaskDelay(pdMS_TO_TICKS(150));
                    esp_restart(); /* 整机软复位，等同重新上电跑 app_main */
                }
            } else {
                if (key2_down_ms != 0 && !key2_long_done) {
                    uint32_t held = now - key2_down_ms;
                    if (held < 800) {
                        app_state_t *st = app_state_get();
                        app_state_lock();
                        st->net_mode = (net_mode_t)((st->net_mode + 1) % 3);
                        net_mode_t nm = st->net_mode;
                        app_state_persist_params();
                        app_state_unlock();
                        const char *net = (nm == NET_MODE_WIFI) ? "wifi" :
                                          (nm == NET_MODE_LTE) ? "lte" : "auto";
                        ESP_LOGI(TAG, "KEY2 net -> %s (adc=%d)", net, board_key_adc_raw());
                        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH | EVT_UI_REFRESH);
                    }
                }
                key2_down_ms = 0;
                key2_long_done = false;
            }
        }

        xEventGroupWaitBits(app_events(), EVT_UI_REFRESH, pdTRUE, pdFALSE,
                            pdMS_TO_TICKS(APP_UI_PERIOD_MS));
        if (page == 0) {
            ui_render_main();
        } else {
            /* 状态页：复用 status 行，主区显示阈值/待机 */
            app_state_t *st = app_state_get();
            app_state_lock();
            uint32_t thr = st->occ_threshold;
            uint32_t idle_s = st->idle_ms / 1000;
            uint8_t bat = st->bat_percent;
            uint8_t alarm = st->alarm;
            net_mode_t nm = st->net_mode;
            app_state_unlock();
            const char *net = (nm == NET_MODE_WIFI) ? "wifi" :
                              (nm == NET_MODE_LTE) ? "lte" : "auto";
            oled_show_params(thr, idle_s, bat);
            oled_show_status(bat, net, alarm);
        }
    }
}
