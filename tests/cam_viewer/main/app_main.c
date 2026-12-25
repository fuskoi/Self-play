#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "img_converters.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "cam_view";

#define CAM_AP_SSID     "Ridership-CAM"
#define CAM_AP_PASS     "12345678"
#define CAM_AP_CHANNEL  1
#define PART_BOUNDARY   "123456789000000000000987654321"

static const char *STREAM_CONTENT_TYPE =
    "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char *STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char *STREAM_PART =
    "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

static const char INDEX_HTML[] =
    "<!DOCTYPE html><html><head><meta charset=utf-8>"
    "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>GC0308 Preview</title>"
    "<style>body{margin:0;background:#111;color:#eee;font-family:sans-serif;text-align:center}"
    "img{max-width:100%;height:auto;background:#000}</style></head><body>"
    "<h3>GC0308 预览</h3>"
    "<p>热点 <b>Ridership-CAM</b> / 密码 <b>12345678</b></p>"
    "<p style=\"font-size:12px;opacity:.7\">CAM_CTRL=45 XCLK=46 SCCB=42/41</p>"
    "<img src=\"/stream\" alt=stream>"
    "</body></html>";

static void cam_power(bool on)
{
    if (PIN_CAM_PWR_EN >= 0) {
        gpio_set_direction((gpio_num_t)PIN_CAM_PWR_EN, GPIO_MODE_OUTPUT);
        /* 原理图：CAM_CTRL = LDO CE，高有效；下拉默认关 */
        gpio_set_level((gpio_num_t)PIN_CAM_PWR_EN, on ? 1 : 0);
    }
}

static void cam_pwdn_reset_prep(void)
{
    if (PIN_CAM_PWDN >= 0) {
        gpio_set_direction((gpio_num_t)PIN_CAM_PWDN, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)PIN_CAM_PWDN, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level((gpio_num_t)PIN_CAM_PWDN, 0);
    }
    if (PIN_CAM_RESET >= 0) {
        gpio_set_direction((gpio_num_t)PIN_CAM_RESET, GPIO_MODE_OUTPUT);
        gpio_set_level((gpio_num_t)PIN_CAM_RESET, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level((gpio_num_t)PIN_CAM_RESET, 1);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
}

static esp_err_t cam_sensor_start(void)
{
    ESP_LOGI(TAG, "CUSTOM pins: CTRL=%d XCLK=%d SCCB=%d/%d PWDN=%d RST=%d",
             PIN_CAM_PWR_EN, PIN_CAM_XCLK, PIN_CAM_SCCB_SDA, PIN_CAM_SCCB_SCL,
             PIN_CAM_PWDN, PIN_CAM_RESET);

    cam_power(true);
    vTaskDelay(pdMS_TO_TICKS(250)); /* 等 1V5/2V8 LDO */
    cam_pwdn_reset_prep();

    camera_config_t c = {
        .pin_pwdn = PIN_CAM_PWDN,
        .pin_reset = PIN_CAM_RESET,
        .pin_xclk = PIN_CAM_XCLK,
        .pin_sccb_sda = PIN_CAM_SCCB_SDA,
        .pin_sccb_scl = PIN_CAM_SCCB_SCL,
        .pin_d7 = PIN_CAM_D7,
        .pin_d6 = PIN_CAM_D6,
        .pin_d5 = PIN_CAM_D5,
        .pin_d4 = PIN_CAM_D4,
        .pin_d3 = PIN_CAM_D3,
        .pin_d2 = PIN_CAM_D2,
        .pin_d1 = PIN_CAM_D1,
        .pin_d0 = PIN_CAM_D0,
        .pin_vsync = PIN_CAM_VSYNC,
        .pin_href = PIN_CAM_HREF,
        .pin_pclk = PIN_CAM_PCLK,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_RGB565,
        .frame_size = FRAMESIZE_QVGA,
        .jpeg_quality = 12,
        .fb_count = 2,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
        .sccb_i2c_port = 1,
    };

    esp_err_t err = esp_camera_init(&c);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RGB565 init fail (%s), try GRAYSCALE", esp_err_to_name(err));
        c.pixel_format = PIXFORMAT_GRAYSCALE;
        c.frame_size = FRAMESIZE_QQVGA;
        c.fb_count = 1;
        err = esp_camera_init(&c);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera init fail: %s — 查 CAM_CTRL/2V8/1V5 与 SCCB 42/41",
                 esp_err_to_name(err));
        return err;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        ESP_LOGI(TAG, "sensor PID=0x%02x (expect GC0308 0x9b)", s->id.PID);
        if (s->set_vflip) {
            s->set_vflip(s, 1);
        }
    }
    return ESP_OK;
}

static esp_err_t wifi_ap_start(void)
{
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, CAM_AP_SSID, sizeof(ap.ap.ssid));
    strncpy((char *)ap.ap.password, CAM_AP_PASS, sizeof(ap.ap.password));
    ap.ap.ssid_len = strlen(CAM_AP_SSID);
    ap.ap.channel = CAM_AP_CHANNEL;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "AP %s / %s", CAM_AP_SSID, CAM_AP_PASS);
    return ESP_OK;
}

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t stream_handler(httpd_req_t *req)
{
    esp_err_t res = ESP_OK;
    char part_buf[64];
    httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    while (true) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        uint8_t *jpg = NULL;
        size_t jpg_len = 0;
        bool need_free = false;

        if (fb->format == PIXFORMAT_JPEG) {
            jpg = fb->buf;
            jpg_len = fb->len;
        } else if (!frame2jpg(fb, 80, &jpg, &jpg_len)) {
            esp_camera_fb_return(fb);
            continue;
        } else {
            need_free = true;
        }

        res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
        if (res == ESP_OK) {
            int hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART, (unsigned)jpg_len);
            res = httpd_resp_send_chunk(req, part_buf, hlen);
        }
        if (res == ESP_OK) {
            res = httpd_resp_send_chunk(req, (const char *)jpg, jpg_len);
        }
        if (need_free && jpg) {
            free(jpg);
        }
        esp_camera_fb_return(fb);
        if (res != ESP_OK) {
            break;
        }
    }
    return res;
}

static esp_err_t http_server_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;
    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &config));

    const httpd_uri_t index_uri = { .uri = "/", .method = HTTP_GET, .handler = index_handler };
    const httpd_uri_t stream_uri = { .uri = "/stream", .method = HTTP_GET, .handler = stream_handler };
    httpd_register_uri_handler(server, &index_uri);
    httpd_register_uri_handler(server, &stream_uri);
    ESP_LOGI(TAG, "open http://192.168.4.1");
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "==== tests/cam_viewer ====");
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    ret = cam_sensor_start();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "相机失败，不启 WiFi。硬件查 CAM_CTRL=45 / 2V8 / SCCB 42·41");
        return;
    }

    ESP_ERROR_CHECK(wifi_ap_start());
    ESP_ERROR_CHECK(http_server_start());
    ESP_LOGI(TAG, "connect WiFi \"%s\" then browse http://192.168.4.1", CAM_AP_SSID);
}
