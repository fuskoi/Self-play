#include "net_proto.h"
#include "tasks_api.h"
#include "tof_api.h"
#include "drivers.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "esp_mac.h"

void proto_device_id(char *buf, int buflen)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(buf, buflen, "%s-%02x%02x%02x",
             APP_DEVICE_ID_PREFIX, mac[3], mac[4], mac[5]);
}

int proto_build_telemetry(const app_state_t *st, char *buf, int buflen)
{
    const char *net = "wifi";
    if (st->net_mode == NET_MODE_LTE) net = "lte";
    else if (st->net_mode == NET_MODE_AUTO) net = "auto";

    char device_id[24];
    proto_device_id(device_id, sizeof(device_id));

    const unsigned tof_a = tof_hw_a_ok() ? 1u : 0u;
    const unsigned tof_b = tof_hw_b_ok() ? 1u : 0u;
    const unsigned cam = app_cam_sensor_ok() ? 1u : 0u;
    const unsigned oled = oled_is_ok() ? 1u : 0u;
    const unsigned cal = st->bg_calibrated ? 1u : 0u;
    /* 业务就绪：双 ToF + OLED + 已标定；相机为辅助，单独上报 */
    const unsigned ready = (tof_a && tof_b && oled && cal) ? 1u : 0u;

    return snprintf(buf, buflen,
                    "{\"device_id\":\"%s\",\"in\":%lu,\"out\":%lu,\"occ\":%ld,"
                    "\"bat\":%u,\"alarm\":%u,\"net\":\"%s\",\"cal\":%u,"
                    "\"tof_a\":%u,\"tof_b\":%u,\"cam\":%u,\"oled\":%u,\"ready\":%u,"
                    "\"h\":%.2f,\"gate\":%.2f,\"thr\":%u,\"idle\":%u,\"ts\":%lld}",
                    device_id,
                    (unsigned long)st->in_count,
                    (unsigned long)st->out_count,
                    (long)st->occ,
                    st->bat_percent,
                    st->alarm,
                    net,
                    cal,
                    tof_a, tof_b, cam, oled, ready,
                    (double)st->install_h_m,
                    (double)st->gate_y,
                    (unsigned)st->occ_threshold,
                    (unsigned)(st->idle_ms / 1000u),
                    (long long)(esp_timer_get_time() / 1000000LL));
}

bool proto_handle_command(const char *json, app_state_t *st)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    cJSON *cmd = cJSON_GetObjectItem(root, "cmd");
    if (!cJSON_IsString(cmd)) {
        cJSON_Delete(root);
        return false;
    }

    if (strcmp(cmd->valuestring, "clear_daily") == 0) {
        st->in_count = 0;
        st->out_count = 0;
        st->occ = 0;
    } else if (strcmp(cmd->valuestring, "set_threshold") == 0) {
        cJSON *th = cJSON_GetObjectItem(root, "occ_threshold");
        if (cJSON_IsNumber(th)) {
            st->occ_threshold = (uint16_t)th->valuedouble;
            app_state_persist_params();
        }
    } else if (strcmp(cmd->valuestring, "set_net_mode") == 0) {
        cJSON *m = cJSON_GetObjectItem(root, "mode");
        if (cJSON_IsString(m)) {
            if (strcmp(m->valuestring, "wifi") == 0) st->net_mode = NET_MODE_WIFI;
            else if (strcmp(m->valuestring, "lte") == 0) st->net_mode = NET_MODE_LTE;
            else st->net_mode = NET_MODE_AUTO;
            app_state_persist_params();
        }
    } else if (strcmp(cmd->valuestring, "set_idle_sec") == 0) {
        cJSON *s = cJSON_GetObjectItem(root, "idle_sec");
        if (cJSON_IsNumber(s) && s->valuedouble >= 3.0 && s->valuedouble <= 3600.0) {
            st->idle_ms = (uint32_t)(s->valuedouble * 1000.0);
            app_state_persist_params();
        }
    } else if (strcmp(cmd->valuestring, "set_install_h") == 0) {
        cJSON *h = cJSON_GetObjectItem(root, "install_h_m");
        if (cJSON_IsNumber(h) && h->valuedouble >= 1.5 && h->valuedouble <= 3.5) {
            st->install_h_m = (float)h->valuedouble;
            app_state_persist_params();
        }
    } else if (strcmp(cmd->valuestring, "set_gate_y") == 0) {
        cJSON *g = cJSON_GetObjectItem(root, "gate_y");
        if (cJSON_IsNumber(g) && g->valuedouble >= 1.0 && g->valuedouble <= 7.0) {
            st->gate_y = (float)g->valuedouble;
            app_state_persist_params();
        }
    } else if (strcmp(cmd->valuestring, "get_status") == 0) {
        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH);
    } else if (strcmp(cmd->valuestring, "calibrate") == 0) {
        /* 空场背景标定（与串口 cal 相同） */
        tof_start_bg_calibrate();
        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH);
    }

    cJSON_Delete(root);
    return true;
}