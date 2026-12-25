#include "tasks_api.h"
#include "net_proto.h"
#include "wifi_mqtt.h"
#include "app_config.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "freertos/event_groups.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "wifi_mqtt";

#define WIFI_GOT_IP_BIT      BIT0
#define WIFI_FAIL_BIT        BIT1
#define MQTT_CONNECTED_BIT   BIT2

static EventGroupHandle_t s_wifi_eg;
static esp_mqtt_client_handle_t s_mqtt;
static bool s_wifi_started;
static bool s_mqtt_running; /* stop 之后必须 start，不能只 reconnect */
static bool s_netif_created;
static bool s_wifi_want; /* false 时 DISCONNECTED 勿自动 connect（主动 stop/重配） */
static char s_dev_id[24];
static char s_topic_tele[64];
static char s_topic_cmd[64];

esp_err_t wifi_creds_save(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open("ridership", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, "wifi_ssid", ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "wifi_pass", pass ? pass : "");
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t wifi_creds_load(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    if (!ssid || ssid_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    ssid[0] = 0;
    if (pass && pass_len) {
        pass[0] = 0;
    }
    nvs_handle_t h;
    if (nvs_open("ridership", NVS_READONLY, &h) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t sl = ssid_len, pl = pass_len;
    esp_err_t e1 = nvs_get_str(h, "wifi_ssid", ssid, &sl);
    esp_err_t e2 = ESP_OK;
    if (pass && pass_len) {
        e2 = nvs_get_str(h, "wifi_pass", pass, &pl);
        if (e2 == ESP_ERR_NVS_NOT_FOUND) {
            pass[0] = 0;
            e2 = ESP_OK;
        }
    }
    nvs_close(h);
    return (e1 == ESP_OK && e2 == ESP_OK) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

bool wifi_creds_present(void)
{
    char ssid[33] = {0};
    return wifi_creds_load(ssid, sizeof(ssid), NULL, 0) == ESP_OK && ssid[0] != 0;
}

void wifi_mqtt_notify_creds_changed(void)
{
    xEventGroupSetBits(app_events(), EVT_WIFI_CREDS);
}

bool wifi_mqtt_is_ready(void)
{
    if (!s_wifi_eg || !s_mqtt) {
        return false;
    }
    return (xEventGroupGetBits(s_wifi_eg) & MQTT_CONNECTED_BIT) != 0;
}

esp_err_t wifi_mqtt_publish_telemetry(const char *json)
{
    if (!json || !wifi_mqtt_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    int msg_id = esp_mqtt_client_publish(s_mqtt, s_topic_tele, json, 0, 0, 0);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

static void rebuild_topics(void)
{
    proto_device_id(s_dev_id, sizeof(s_dev_id));
    snprintf(s_topic_tele, sizeof(s_topic_tele), "device/%s/telemetry", s_dev_id);
    snprintf(s_topic_cmd, sizeof(s_topic_cmd), "device/%s/cmd", s_dev_id);
}

static void wifi_connect_quiet(void)
{
    esp_err_t err = esp_wifi_connect();
    /* 已在连接中时库会打 E sta is connecting — 属无害竞态，忽略 */
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "wifi_connect: %s", esp_err_to_name(err));
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_wifi_want) {
            wifi_connect_quiet();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_eg, WIFI_GOT_IP_BIT | MQTT_CONNECTED_BIT);
        mqtt_route_set_wifi_ready(false);
        if (s_wifi_want) {
            ESP_LOGW(TAG, "wifi disconnected, retry");
            wifi_connect_quiet();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&e->ip_info.ip));
        xEventGroupSetBits(s_wifi_eg, WIFI_GOT_IP_BIT);
    }
}

static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "mqtt connected, sub %s", s_topic_cmd);
        esp_mqtt_client_subscribe(s_mqtt, s_topic_cmd, 0);
        xEventGroupSetBits(s_wifi_eg, MQTT_CONNECTED_BIT);
        mqtt_route_set_wifi_ready(true);
        xEventGroupSetBits(app_events(), EVT_TELEMETRY_PUSH);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "mqtt disconnected");
        xEventGroupClearBits(s_wifi_eg, MQTT_CONNECTED_BIT);
        mqtt_route_set_wifi_ready(false);
        break;
    case MQTT_EVENT_DATA:
        if (ev->data_len > 0 && ev->data_len < CMD_JSON_MAX) {
            char cmd[CMD_JSON_MAX];
            int n = ev->data_len < (int)sizeof(cmd) - 1 ? ev->data_len : (int)sizeof(cmd) - 1;
            memcpy(cmd, ev->data, n);
            cmd[n] = 0;
            ESP_LOGI(TAG, "cmd: %s", cmd);
            app_state_t *st = app_state_get();
            app_state_lock();
            proto_handle_command(cmd, st);
            app_state_unlock();
            xEventGroupSetBits(app_events(), EVT_UI_REFRESH | EVT_TELEMETRY_PUSH);
        }
        break;
    default:
        break;
    }
}

static esp_err_t wifi_start_sta(const char *ssid, const char *pass)
{
    if (!s_netif_created) {
        esp_netif_create_default_wifi_sta();
        s_netif_created = true;
    }
    if (!s_wifi_started) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        s_wifi_started = true;
    }

    /* 换 SSID / 重连前先断开；停期间禁止 DISCONNECTED 自动 connect */
    s_wifi_want = false;
    esp_wifi_disconnect();
    esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(150));

    wifi_config_t wcfg = {0};
    strncpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid) - 1);
    if (pass) {
        strncpy((char *)wcfg.sta.password, pass, sizeof(wcfg.sta.password) - 1);
    }
    wcfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_config: %s", esp_err_to_name(err));
        return err;
    }
    s_wifi_want = true;
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "wifi_start: %s", esp_err_to_name(err));
        return err;
    }
    /* 连接只走 STA_START → wifi_connect_quiet，避免与事件双触发 */
    return ESP_OK;
}

static void mqtt_ensure_started(void)
{
    rebuild_topics();
    if (!s_mqtt) {
        esp_mqtt_client_config_t mqtt_cfg = {
            .broker.address.uri = APP_WIFI_MQTT_URI,
            .credentials.client_id = s_dev_id,
            .network.timeout_ms = 15000,
            .network.reconnect_timeout_ms = 5000,
            .session.keepalive = 30,
        };
        s_mqtt = esp_mqtt_client_init(&mqtt_cfg);
        if (!s_mqtt) {
            ESP_LOGE(TAG, "mqtt init fail");
            return;
        }
        esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
        if (esp_mqtt_client_start(s_mqtt) == ESP_OK) {
            s_mqtt_running = true;
        }
        return;
    }
    /* standby/lte 里 stop 过后，必须 start；运行中掉线才 reconnect */
    if (!s_mqtt_running) {
        ESP_LOGI(TAG, "mqtt start (was stopped)");
        if (esp_mqtt_client_start(s_mqtt) == ESP_OK) {
            s_mqtt_running = true;
        }
    } else {
        ESP_LOGI(TAG, "mqtt reconnect");
        esp_mqtt_client_reconnect(s_mqtt);
    }
}

static void mqtt_stop_soft(void)
{
    if (s_mqtt && s_mqtt_running) {
        esp_mqtt_client_stop(s_mqtt);
        s_mqtt_running = false;
    }
    xEventGroupClearBits(s_wifi_eg, MQTT_CONNECTED_BIT);
    mqtt_route_set_wifi_ready(false);
}

void wifi_mqtt_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "start");
    s_wifi_eg = xEventGroupCreate();
    rebuild_topics();

    char ssid[33] = {0};
    char pass[65] = {0};

    while (1) {
        app_state_t *st = app_state_get();
        app_state_lock();
        sys_mode_t sys = st->sys_mode;
        net_mode_t mode = st->net_mode;
        app_state_unlock();

        if (sys == SYS_MODE_STANDBY || mode == NET_MODE_LTE) {
            mqtt_route_set_wifi_ready(false);
            /* 只停一次：循环里反复 stop 会刷 "Client asked to stop, but was not started" */
            static bool s_standby_torn_down;
            if (!s_standby_torn_down) {
                s_wifi_want = false;
                mqtt_stop_soft();
                if (s_wifi_started) {
                    esp_wifi_stop();
                }
                xEventGroupClearBits(s_wifi_eg, WIFI_GOT_IP_BIT | MQTT_CONNECTED_BIT);
                s_standby_torn_down = true;
                ESP_LOGI(TAG, "link down for standby/lte");
            }
            EventBits_t wake = xEventGroupWaitBits(app_events(),
                                                   EVT_EXIT_STANDBY | EVT_WIFI_CREDS,
                                                   pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
            if (wake & (EVT_EXIT_STANDBY | EVT_WIFI_CREDS)) {
                s_standby_torn_down = false;
            } else {
                app_state_lock();
                sys = st->sys_mode;
                mode = st->net_mode;
                app_state_unlock();
                if (sys != SYS_MODE_STANDBY && mode != NET_MODE_LTE) {
                    s_standby_torn_down = false;
                }
            }
            continue;
        }

        if (!wifi_creds_present()) {
            ESP_LOGW(TAG, "no wifi creds — wait BLE provision");
            mqtt_route_set_wifi_ready(false);
            xEventGroupWaitBits(app_events(), EVT_WIFI_CREDS, pdTRUE, pdFALSE, portMAX_DELAY);
            continue;
        }

        wifi_creds_load(ssid, sizeof(ssid), pass, sizeof(pass));
        if (strstr(ssid, "5G") || strstr(ssid, "5g")) {
            ESP_LOGW(TAG, "SSID='%s' looks 5GHz — ESP32 only does 2.4GHz, use CMCC-dc9p not *-5G",
                     ssid);
        }

        /* Wi‑Fi 已有 IP 时不要整段 stop/start，否则 MQTT 一超时就死循环刷网 */
        if (!(xEventGroupGetBits(s_wifi_eg) & WIFI_GOT_IP_BIT)) {
            ESP_LOGI(TAG, "connecting SSID=%s", ssid);
            xEventGroupClearBits(s_wifi_eg, WIFI_GOT_IP_BIT | MQTT_CONNECTED_BIT | WIFI_FAIL_BIT);
            if (wifi_start_sta(ssid, pass) != ESP_OK) {
                ESP_LOGW(TAG, "wifi_start_sta fail, retry later");
                vTaskDelay(pdMS_TO_TICKS(3000));
                continue;
            }
            EventBits_t bits = xEventGroupWaitBits(s_wifi_eg, WIFI_GOT_IP_BIT, pdFALSE, pdFALSE,
                                                   pdMS_TO_TICKS(30000));
            if (!(bits & WIFI_GOT_IP_BIT)) {
                ESP_LOGW(TAG, "got ip timeout");
                vTaskDelay(pdMS_TO_TICKS(5000));
                if (xEventGroupGetBits(app_events()) & EVT_WIFI_CREDS) {
                    xEventGroupClearBits(app_events(), EVT_WIFI_CREDS);
                }
                continue;
            }
        }

        /* MQTT：失败只重试 MQTT，不拆 Wi‑Fi */
        bool mqtt_ok = false;
        for (int attempt = 0; attempt < 6; attempt++) {
            app_state_lock();
            sys = st->sys_mode;
            mode = st->net_mode;
            app_state_unlock();
            if (sys == SYS_MODE_STANDBY || mode == NET_MODE_LTE) {
                break;
            }
            if (!(xEventGroupGetBits(s_wifi_eg) & WIFI_GOT_IP_BIT)) {
                break;
            }
            mqtt_ensure_started();
            EventBits_t mb = xEventGroupWaitBits(s_wifi_eg, MQTT_CONNECTED_BIT, pdFALSE, pdFALSE,
                                                 pdMS_TO_TICKS(20000));
            if (mb & MQTT_CONNECTED_BIT) {
                mqtt_ok = true;
                break;
            }
            ESP_LOGW(TAG, "mqtt connect timeout (try %d, keep wifi)", attempt + 1);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
        if (!mqtt_ok) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        ESP_LOGI(TAG, "online tele=%s", s_topic_tele);

        /* 在线：MQTT 丢 PING 只重连 MQTT；Wi‑Fi 掉线才整段重配 */
        bool full_wifi_rejoin = false;
        while (1) {
            EventBits_t ev = xEventGroupWaitBits(app_events(),
                                                 EVT_WIFI_CREDS | EVT_ENTER_STANDBY,
                                                 pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
            if (ev & EVT_WIFI_CREDS) {
                ESP_LOGI(TAG, "creds updated, reconnect");
                full_wifi_rejoin = true;
                break;
            }
            if (ev & EVT_ENTER_STANDBY) {
                break;
            }
            app_state_lock();
            sys = st->sys_mode;
            mode = st->net_mode;
            app_state_unlock();
            if (sys == SYS_MODE_STANDBY || mode == NET_MODE_LTE) {
                break;
            }

            EventBits_t wb = xEventGroupGetBits(s_wifi_eg);
            if (!(wb & WIFI_GOT_IP_BIT)) {
                ESP_LOGW(TAG, "wifi lost, full rejoin");
                full_wifi_rejoin = true;
                break;
            }
            if (!(wb & MQTT_CONNECTED_BIT)) {
                ESP_LOGW(TAG, "mqtt down (keep wifi), reconnect");
                mqtt_route_set_wifi_ready(false);
                mqtt_ensure_started();
                EventBits_t mb = xEventGroupWaitBits(s_wifi_eg, MQTT_CONNECTED_BIT,
                                                     pdFALSE, pdFALSE, pdMS_TO_TICKS(20000));
                if (mb & MQTT_CONNECTED_BIT) {
                    ESP_LOGI(TAG, "mqtt reconnected");
                } else {
                    ESP_LOGW(TAG, "mqtt reconnect timeout, will retry");
                }
                continue;
            }
        }

        mqtt_route_set_wifi_ready(false);
        xEventGroupClearBits(s_wifi_eg, MQTT_CONNECTED_BIT);
        if (full_wifi_rejoin) {
            s_wifi_want = false;
            mqtt_stop_soft();
            if (s_wifi_started) {
                esp_wifi_stop();
            }
            xEventGroupClearBits(s_wifi_eg, WIFI_GOT_IP_BIT);
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}
