#include "tasks_api.h"
#include "drivers.h"
#include "algo.h"
#include "tof_api.h"
#include "app_config.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "cam_task";

/* 多人嫌疑冷却，避免连拍刷屏 */
#define CAM_CAPTURE_COOLDOWN_MS  3000

/** 连拍取稳：偏防漏计，取各帧人数最大值（上限 3） */
static int cam_burst_person_hint(void)
{
    int best = 0;
    int ok_n = 0;
    const int n = APP_CAM_BURST_FRAMES > 0 ? APP_CAM_BURST_FRAMES : 3;

    for (int i = 0; i < n; i++) {
        if (i > 0) {
            vTaskDelay(pdMS_TO_TICKS(APP_CAM_BURST_GAP_MS));
        }
        uint8_t *gray = NULL;
        int w = 0, h = 0;
        if (app_cam_capture_gray(&gray, &w, &h) != ESP_OK) {
            continue;
        }
        int hint = algo_cam_count_people(gray, w, h);
        app_cam_release(gray);
        if (app_cam_last_was_stub()) {
            ESP_LOGW(TAG, "burst[%d] stub skip", i);
            continue;
        }
        ok_n++;
        if (hint > best) {
            best = hint;
        }
        ESP_LOGI(TAG, "burst[%d] hint=%d", i, hint);
    }

    if (ok_n == 0) {
        return 0;
    }
    if (best > 3) {
        best = 3;
    }
    return best;
}

void cam_task(void *arg)
{
    (void)arg;
    uint32_t last_cap_ms = 0;
    ESP_LOGI(TAG, "start (burst=%d gap=%dms)", APP_CAM_BURST_FRAMES, APP_CAM_BURST_GAP_MS);
    while (1) {
        EventBits_t bits = xEventGroupWaitBits(app_events(), EVT_MULTI_SUSPECT,
                                               pdTRUE, pdFALSE, portMAX_DELAY);
        if (!(bits & EVT_MULTI_SUSPECT)) {
            continue;
        }

        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if (last_cap_ms != 0 && (now - last_cap_ms) < CAM_CAPTURE_COOLDOWN_MS) {
            continue;
        }
        last_cap_ms = now;

        int hint = cam_burst_person_hint();
        ESP_LOGI(TAG, "person_hint=%d (burst max)", hint);

        /* 写入过线校正窗口，由 tof_task 在真正过线时消费 */
        if (hint >= 2) {
            tof_set_pending_person_hint(hint);
        }
    }
}
