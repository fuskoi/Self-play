#include "tasks_api.h"
#include "net_proto.h"
#include "power_mgr.h"
#include "drivers.h"
#include "tof_api.h"
#include "algo.h"
#include "wifi_mqtt.h"
#include "esp_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static const char *TAG = "console";

static void strip_line(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || isspace((unsigned char)s[n - 1]))) {
        s[--n] = '\0';
    }
    size_t i = 0;
    while (s[i] && isspace((unsigned char)s[i])) {
        i++;
    }
    if (i > 0) {
        memmove(s, s + i, strlen(s + i) + 1);
    }
}

static void inject_count(int din, int dout)
{
    count_msg_t msg = { .delta_in = din, .delta_out = dout, .person_hint = 0 };
    xQueueSend(count_queue(), &msg, 0);
}

static void print_help(void)
{
    printf(
        "\n[验收串口命令]\n"
        "  help                 本帮助\n"
        "  status               打印遥测 JSON\n"
        "  in [n] / out [n]     注入进出计数\n"
        "  clear                清零日计数\n"
        "  thresh N             超员阈值\n"
        "  idle N               无人待机秒数\n"
        "  net wifi|lte|auto    网络模式\n"
        "  wifi SSID [PASS]     写 Wi‑Fi 凭证并重连（无密码可省略）\n"
        "  height M             安装高度米，如 2.3\n"
        "  gate Y               门线网格 Y，如 3.5\n"
        "  desk on|off          桌面近距联调（手跨门线看 in/out）\n"
        "  cal                  空场背景标定\n"
        "  tof                  读一帧 ToF 深度摘要（晃手看 min/mean 是否变）\n"
        "  standby              进入待机\n"
        "  bat_mv N             模拟电池毫伏，0=取消\n"
        "  key                  采样按键 ADC 约 8s（交替按 KEY1/KEY2）\n"
        "  cam                  强制采一帧灰度并点数（测 GC0308）\n"
        "  save                 保存参数到 NVS\n\n");
}

static void zone_stats(const uint16_t z[APP_TOF_ZONE_N], int *good, int *min_mm, int *max_mm, int *mean_mm)
{
    int g = 0;
    uint32_t sum = 0;
    int mn = 9999, mx = 0;
    for (int i = 0; i < APP_TOF_ZONE_N; i++) {
        uint16_t d = z[i];
        if (d > 100 && d < TOF_INVALID_MM) {
            g++;
            sum += d;
            if (d < mn) {
                mn = d;
            }
            if (d > mx) {
                mx = d;
            }
        }
    }
    *good = g;
    *min_mm = g ? mn : -1;
    *max_mm = g ? mx : -1;
    *mean_mm = g ? (int)(sum / (uint32_t)g) : -1;
}

static void cmd_tof(void)
{
    uint16_t a[APP_TOF_ZONE_N], b[APP_TOF_ZONE_N], fused[APP_TOF_ZONE_N];
    esp_err_t rd = ESP_ERR_NOT_FINISHED;
    for (int try = 0; try < 30; try++) {
        rd = tof_read_both(a, b);
        if (rd == ESP_OK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (rd != ESP_OK) {
        printf("tof: read fail err=%s (sensor not ready / init fail)\n", esp_err_to_name(rd));
        return;
    }

    float pa = 0, pb = 0;
    algo_fuse_dual_depth(a, b, fused, &pa, &pb);

    int ga, gb, gf, mna, mxa, mea, mnb, mxb, meb, mnf, mxf, mef;
    zone_stats(a, &ga, &mna, &mxa, &mea);
    zone_stats(b, &gb, &mnb, &mxb, &meb);
    zone_stats(fused, &gf, &mnf, &mxf, &mef);

    printf("tof: A good=%d min=%d mean=%d max=%d mm\n", ga, mna, mea, mxa);
    printf("tof: B good=%d min=%d mean=%d max=%d mm\n", gb, mnb, meb, mxb);
    printf("tof: F good=%d min=%d mean=%d max=%d mm  presentA=%.0f%% B=%.0f%%\n",
           gf, mnf, mef, mxf, pa * 100.f, pb * 100.f);
    printf("tof: tip — 手靠近传感器再打 tof；计数要走过门线，不是晃手\n");
}

static void cmd_cam(void)
{
    uint8_t *gray = NULL;
    int w = 0, h = 0;
    app_cam_allow_retry(); /* 允许再次上电探测（上次 NOT_SUPPORTED 后） */
    printf("cam: capturing...\n");
    esp_err_t err = app_cam_capture_gray(&gray, &w, &h);
    if (err != ESP_OK || !gray) {
        printf("cam: capture fail err=%s\n", esp_err_to_name(err));
        return;
    }

    uint32_t sum = 0;
    uint8_t mn = 255, mx = 0;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        uint8_t v = gray[i];
        sum += v;
        if (v < mn) {
            mn = v;
        }
        if (v > mx) {
            mx = v;
        }
    }
    int mean = (int)(sum / (n ? n : 1));
    int hint = algo_cam_count_people(gray, w, h);
    bool stub = app_cam_last_was_stub() || !app_cam_sensor_ok();
    app_cam_release(gray);

    printf("cam: %dx%d mean=%d min=%d max=%d person_hint=%d\n",
           w, h, mean, (int)mn, (int)mx, hint);
    if (stub) {
        printf("cam: STUB (SCCB 未认出 GC0308；看日志 esp_camera_init / PID)\n");
    } else {
        printf("cam: REAL sensor frame (GC0308)\n");
    }
}

static void cmd_status(void)
{
    char buf[TELEMETRY_JSON_MAX];
    app_state_t *st = app_state_get();
    app_state_lock();
    proto_build_telemetry(st, buf, sizeof(buf));
    app_state_unlock();
    printf("telemetry: %s\n", buf);
}

static void handle_line(char *line)
{
    strip_line(line);
    if (line[0] == '\0') {
        return;
    }

    char *argv[4] = {0};
    int argc = 0;
    char *tok = strtok(line, " \t");
    while (tok && argc < 4) {
        argv[argc++] = tok;
        tok = strtok(NULL, " \t");
    }
    if (argc == 0) {
        return;
    }

    if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0) {
        print_help();
        return;
    }
    if (strcmp(argv[0], "status") == 0 || strcmp(argv[0], "get_status") == 0) {
        cmd_status();
        return;
    }
    if (strcmp(argv[0], "in") == 0) {
        int n = (argc >= 2) ? atoi(argv[1]) : 1;
        if (n < 1) {
            n = 1;
        }
        inject_count(n, 0);
        printf("ok inject in+%d\n", n);
        return;
    }
    if (strcmp(argv[0], "out") == 0) {
        int n = (argc >= 2) ? atoi(argv[1]) : 1;
        if (n < 1) {
            n = 1;
        }
        inject_count(0, n);
        printf("ok inject out+%d\n", n);
        return;
    }
    if (strcmp(argv[0], "clear") == 0 || strcmp(argv[0], "clr") == 0) {
        app_state_t *st = app_state_get();
        app_state_lock();
        proto_handle_command("{\"cmd\":\"clear_daily\"}", st);
        app_state_persist_counts();
        app_state_unlock();
        xEventGroupSetBits(app_events(), EVT_UI_REFRESH | EVT_TELEMETRY_PUSH);
        printf("ok clear_daily IN=0 OUT=0 OCC=0\n");
        return;
    }
    if (strcmp(argv[0], "thresh") == 0 && argc >= 2) {
        char js[64];
        snprintf(js, sizeof(js), "{\"cmd\":\"set_threshold\",\"occ_threshold\":%d}", atoi(argv[1]));
        app_state_t *st = app_state_get();
        app_state_lock();
        proto_handle_command(js, st);
        app_state_persist_params();
        app_state_unlock();
        printf("ok thresh=%d\n", atoi(argv[1]));
        return;
    }
    if (strcmp(argv[0], "idle") == 0 && argc >= 2) {
        char js[64];
        snprintf(js, sizeof(js), "{\"cmd\":\"set_idle_sec\",\"idle_sec\":%d}", atoi(argv[1]));
        app_state_t *st = app_state_get();
        app_state_lock();
        proto_handle_command(js, st);
        app_state_persist_params();
        app_state_unlock();
        printf("ok idle_sec=%d\n", atoi(argv[1]));
        return;
    }
    if (strcmp(argv[0], "net") == 0 && argc >= 2) {
        char js[80];
        snprintf(js, sizeof(js), "{\"cmd\":\"set_net_mode\",\"mode\":\"%s\"}", argv[1]);
        app_state_t *st = app_state_get();
        app_state_lock();
        proto_handle_command(js, st);
        app_state_persist_params();
        app_state_unlock();
        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH);
        printf("ok net=%s\n", argv[1]);
        return;
    }
    if (strcmp(argv[0], "wifi") == 0 && argc >= 2) {
        const char *ssid = argv[1];
        const char *pass = (argc >= 3) ? argv[2] : "";
        if (wifi_creds_save(ssid, pass) != ESP_OK) {
            printf("err wifi save fail\n");
            return;
        }
        app_state_t *st = app_state_get();
        app_state_lock();
        st->net_mode = NET_MODE_WIFI;
        app_state_persist_params();
        app_state_unlock();
        wifi_mqtt_notify_creds_changed();
        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH);
        printf("ok wifi ssid=%s (net=wifi, connecting…)\n", ssid);
        return;
    }
    if (strcmp(argv[0], "height") == 0 && argc >= 2) {
        float h = (float)atof(argv[1]);
        if (h < 1.5f || h > 3.5f) {
            printf("err height range 1.5~3.5\n");
            return;
        }
        app_state_t *st = app_state_get();
        app_state_lock();
        st->install_h_m = h;
        app_state_persist_params();
        app_state_unlock();
        printf("ok height=%.2f\n", h);
        return;
    }
    if (strcmp(argv[0], "gate") == 0 && argc >= 2) {
        float g = (float)atof(argv[1]);
        if (g < 1.0f || g > 7.0f) {
            printf("err gate range 1.0~7.0\n");
            return;
        }
        app_state_t *st = app_state_get();
        app_state_lock();
        st->gate_y = g;
        app_state_persist_params();
        app_state_unlock();
        printf("ok gate=%.2f\n", g);
        return;
    }
    if (strcmp(argv[0], "desk") == 0 && argc >= 2) {
        bool on = (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "1") == 0);
        bool off = (strcmp(argv[1], "off") == 0 || strcmp(argv[1], "0") == 0);
        if (!on && !off) {
            printf("err usage: desk on|off\n");
            return;
        }
        app_state_t *st = app_state_get();
        app_state_lock();
        st->desk_mode = on;
        if (on) {
            /* 桌面测别被 60s 待机打断 */
            st->idle_ms = 3600000;
        }
        app_state_unlock();
        printf("ok desk_mode=%s%s\n", on ? "on" : "off",
               on ? " (idle=3600s; clear; cal empty; hand cross gate)" : "");
        return;
    }
    if (strcmp(argv[0], "cal") == 0) {
        tof_start_bg_calibrate();
        printf("ok bg calibrate started (keep empty)\n");
        return;
    }
    if (strcmp(argv[0], "tof") == 0) {
        cmd_tof();
        return;
    }
    if (strcmp(argv[0], "standby") == 0) {
        standby_request_enter();
        printf("ok standby requested\n");
        return;
    }
    if (strcmp(argv[0], "bat_mv") == 0 && argc >= 2) {
        battery_set_sim_mv((uint16_t)atoi(argv[1]));
        printf("ok bat_mv=%d\n", atoi(argv[1]));
        return;
    }
    if (strcmp(argv[0], "key") == 0) {
        printf("key adc 8s — press KEY1 then KEY2 (K1=200..1000 K2=1000..2000)\n");
        for (int i = 0; i < 40; i++) {
            int r = board_key_adc_raw();
            const char *h = "idle";
            if (r > 200 && r < 1000) {
                h = "KEY1";
            } else if (r >= 1000 && r < 2000) {
                h = "KEY2";
            }
            printf("  raw=%d  %s\n", r, h);
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        printf("ok key sample done\n");
        return;
    }
    if (strcmp(argv[0], "cam") == 0) {
        cmd_cam();
        return;
    }
    if (strcmp(argv[0], "save") == 0) {
        app_state_persist_params();
        app_state_persist_counts();
        printf("ok saved\n");
        return;
    }

    printf("unknown cmd '%s', type help\n", argv[0]);
}

void console_task(void *arg)
{
    (void)arg;
    char line[128];
    size_t n = 0;
    ESP_LOGI(TAG, "start (type help)");
    print_help();
    /* 按字节拼行：同时认 \\r / \\n，避免 USB-JTAG 行尾与 fgets 不一致 */
    while (1) {
        int c = fgetc(stdin);
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (n == 0) {
                continue; /* 忽略空行 / CRLF 第二字节 */
            }
            line[n] = '\0';
            n = 0;
            handle_line(line);
            continue;
        }
        if (c == 0x08 || c == 0x7f) { /* backspace */
            if (n > 0) {
                n--;
            }
            continue;
        }
        if (c < 32 || c > 126) {
            continue;
        }
        if (n + 1 < sizeof(line)) {
            line[n++] = (char)c;
        }
    }
}
