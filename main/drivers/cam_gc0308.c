#include "drivers.h"
#include "board_pins.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_camera.h"
#include "driver/ledc.h"
#include <stdlib.h>
#include <string.h>

/*
 * GC0308（GalaxyCore VGA）触发式采集
 * 手册摘要：
 *   - 供电：CAM_CTRL 切 2V8/1V5 LDO；IOVDD=2.8 V
 *   - SCCB 写 0x42 / 读 0x43；Chip_ID=0x9b
 *   - 8bit DVP 用 Y2..Y9；人数辅助灰度 QQVGA
 *   - 常开：启动探针成功后保持 CAM_CTRL / 驱动在线；采帧不再反复上下电
 *   - 软待机仍可断电，唤醒后再拉起
 *
 * esp_camera 报 ESP_ERR_NOT_SUPPORTED 多半是 SCCB 读不到 0x9b
 *（上电太短 / PWDN·RESET / CAM_CTRL 极性），不是「库不支持 GC0308」。
 */

static const char *TAG = "cam";

#define CAM_W_QQVGA  160
#define CAM_H_QQVGA  120

static bool s_driver_up;
static bool s_hw_ok;
static bool s_hw_give_up;
static bool s_last_was_stub;
static int s_cam_pwr_on_level = 1; /* CAM_CTRL 有效电平；失败时可翻转为 0 */

static void gpio_out_level(int pin, int level)
{
    if (pin < 0) {
        return;
    }
    gpio_config_t conf = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&conf);
    gpio_set_level((gpio_num_t)pin, level);
}

static void cam_rail_on(void)
{
    if (PIN_CAM_PWR_EN >= 0) {
        gpio_set_level((gpio_num_t)PIN_CAM_PWR_EN, s_cam_pwr_on_level ? 1 : 0);
    }
}

static void cam_rail_off(void)
{
    if (PIN_CAM_PWR_EN >= 0) {
        gpio_set_level((gpio_num_t)PIN_CAM_PWR_EN, s_cam_pwr_on_level ? 0 : 1);
    }
}

static void cam_pwdn_reset_prep(void)
{
    /* PWDN 低=工作；RESET 低脉冲再拉高。多给稳定时间，避免 SCCB 空读 */
    if (PIN_CAM_PWDN >= 0) {
        gpio_out_level(PIN_CAM_PWDN, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_out_level(PIN_CAM_PWDN, 0);
    }
    if (PIN_CAM_RESET >= 0) {
        gpio_out_level(PIN_CAM_RESET, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_out_level(PIN_CAM_RESET, 1);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
}

/* 独立软 SCCB 诊断：不依赖 esp_camera，确认 0x21 是否 ACK、PID 是否 0x9b */
#define CAM_SCCB_ADDR7  0x21

static void sccb_delay(void)
{
    esp_rom_delay_us(5);
}

static void sccb_sda_rel(void)
{
    gpio_set_direction((gpio_num_t)PIN_CAM_SCCB_SDA, GPIO_MODE_INPUT);
}

static void sccb_sda_lo(void)
{
    gpio_set_direction((gpio_num_t)PIN_CAM_SCCB_SDA, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_CAM_SCCB_SDA, 0);
}

static void sccb_scl_lo(void)
{
    gpio_set_direction((gpio_num_t)PIN_CAM_SCCB_SCL, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_CAM_SCCB_SCL, 0);
}

static void sccb_scl_rel(void)
{
    gpio_set_direction((gpio_num_t)PIN_CAM_SCCB_SCL, GPIO_MODE_INPUT);
}

static void sccb_start(void)
{
    sccb_sda_rel();
    sccb_scl_rel();
    sccb_delay();
    sccb_sda_lo();
    sccb_delay();
    sccb_scl_lo();
}

static void sccb_stop(void)
{
    sccb_sda_lo();
    sccb_delay();
    sccb_scl_rel();
    sccb_delay();
    sccb_sda_rel();
    sccb_delay();
}

static int sccb_write_byte(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        if ((b >> i) & 1) {
            sccb_sda_rel();
        } else {
            sccb_sda_lo();
        }
        sccb_delay();
        sccb_scl_rel();
        sccb_delay();
        sccb_scl_lo();
    }
    sccb_sda_rel();
    sccb_delay();
    sccb_scl_rel();
    sccb_delay();
    int ack = !gpio_get_level((gpio_num_t)PIN_CAM_SCCB_SDA);
    sccb_scl_lo();
    return ack;
}

static uint8_t sccb_read_byte(int nack)
{
    uint8_t b = 0;
    sccb_sda_rel();
    for (int i = 7; i >= 0; i--) {
        sccb_scl_rel();
        sccb_delay();
        if (gpio_get_level((gpio_num_t)PIN_CAM_SCCB_SDA)) {
            b |= (uint8_t)(1u << i);
        }
        sccb_scl_lo();
        sccb_delay();
    }
    if (nack) {
        sccb_sda_rel();
    } else {
        sccb_sda_lo();
    }
    sccb_delay();
    sccb_scl_rel();
    sccb_delay();
    sccb_scl_lo();
    sccb_sda_rel();
    return b;
}

static void cam_xclk_ledc_start(void)
{
    if (PIN_CAM_XCLK < 0) {
        return;
    }
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = LEDC_TIMER_1, /* 避开可能占用的 TIMER0 */
        .freq_hz = 20000000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_channel_config_t ch = {
        .gpio_num = PIN_CAM_XCLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_1,
        .duty = 1,
        .hpoint = 0,
    };
    if (ledc_timer_config(&t) == ESP_OK && ledc_channel_config(&ch) == ESP_OK) {
        ESP_LOGI(TAG, "diag XCLK LEDC 20MHz on GPIO%d", PIN_CAM_XCLK);
    } else {
        ESP_LOGW(TAG, "diag XCLK LEDC start fail (esp_camera 仍会用 LCD_CAM)");
    }
}

static void cam_xclk_ledc_stop(void)
{
    if (PIN_CAM_XCLK < 0) {
        return;
    }
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
}

static void cam_soft_sccb_diag(void)
{
    if (PIN_CAM_SCCB_SDA < 0 || PIN_CAM_SCCB_SCL < 0) {
        return;
    }
    cam_xclk_ledc_start();
    vTaskDelay(pdMS_TO_TICKS(30));

    sccb_start();
    int ack_addr = sccb_write_byte((uint8_t)(CAM_SCCB_ADDR7 << 1));
    sccb_stop();
    if (!ack_addr) {
        ESP_LOGW(TAG, "diag soft-SCCB: 0x21 NACK (供电/CAM_CTRL/XCLK/接线？)");
        cam_xclk_ledc_stop();
        return;
    }

    /* 写页 0，读 PID@0x00 */
    sccb_start();
    sccb_write_byte((uint8_t)(CAM_SCCB_ADDR7 << 1));
    sccb_write_byte(0xfe);
    sccb_write_byte(0x00);
    sccb_stop();

    sccb_start();
    sccb_write_byte((uint8_t)(CAM_SCCB_ADDR7 << 1));
    sccb_write_byte(0x00);
    sccb_stop();
    sccb_start();
    sccb_write_byte((uint8_t)((CAM_SCCB_ADDR7 << 1) | 1));
    uint8_t pid = sccb_read_byte(1);
    sccb_stop();

    ESP_LOGI(TAG, "diag soft-SCCB: 0x21 ACK, PID=0x%02x (expect 0x9b)", pid);
    cam_xclk_ledc_stop();
}

static camera_config_t make_cfg(bool skip_pwdn_reset)
{
    camera_config_t c = {
        .pin_pwdn = skip_pwdn_reset ? -1 : PIN_CAM_PWDN,
        .pin_reset = skip_pwdn_reset ? -1 : PIN_CAM_RESET,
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
        .xclk_freq_hz = 20000000, /* GC0308 常用 20 MHz；S3 由 LCD_CAM 出 XCLK */
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_GRAYSCALE,
        .frame_size = FRAMESIZE_QQVGA,
        .jpeg_quality = 12,
        .fb_count = 1,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
        .sccb_i2c_port = 1,
    };
    return c;
}

static esp_err_t try_camera_init(bool skip_pwdn_reset)
{
    cam_rail_on();
    vTaskDelay(pdMS_TO_TICKS(250));
    cam_pwdn_reset_prep();
    /* 先软探针，区分「硬件不通」vs「仅 esp_camera 驱动问题」 */
    cam_soft_sccb_diag();

    camera_config_t cfg = make_cfg(skip_pwdn_reset);
    ESP_LOGI(TAG, "esp_camera_init try (CAM_CTRL on=%d skip_pwdn_rst=%d XCLK=%d)",
             s_cam_pwr_on_level, (int)skip_pwdn_reset, PIN_CAM_XCLK);
    esp_err_t err = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_camera_init: %s", esp_err_to_name(err));
        cam_rail_off();
        return err;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        ESP_LOGI(TAG, "sensor PID=0x%02x (expect GC0308 0x9b)", s->id.PID);
        s->set_vflip(s, 1);
        s->set_hmirror(s, 0);
        if (s->set_framesize) {
            s->set_framesize(s, FRAMESIZE_QQVGA);
        }
        if (s->set_pixformat) {
            s->set_pixformat(s, PIXFORMAT_GRAYSCALE);
        }
    }
    s_driver_up = true;
    s_hw_ok = true;
    return ESP_OK;
}

static esp_err_t cam_hw_start(void)
{
    if (s_driver_up) {
        return ESP_OK;
    }
    if (s_hw_give_up || PIN_CAM_XCLK < 0 || PIN_CAM_PCLK < 0) {
        s_hw_ok = false;
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* 1) 正常脚 + CAM_CTRL=1  2) 跳过库内 PWDN/RST  3) 翻转 CAM_CTRL 极性再试 */
    const struct {
        bool skip_pr;
        int pwr_on;
    } attempts[] = {
        { false, 1 },
        { true, 1 },
        { false, 0 },
        { true, 0 },
    };

    for (size_t i = 0; i < sizeof(attempts) / sizeof(attempts[0]); i++) {
        s_cam_pwr_on_level = attempts[i].pwr_on;
        if (try_camera_init(attempts[i].skip_pr) == ESP_OK) {
            ESP_LOGI(TAG, "cam HW ok (pwr_on_level=%d)", s_cam_pwr_on_level);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGW(TAG, "cam probe failed — stub only until reboot or 'cam' retry");
    s_hw_ok = false;
    s_hw_give_up = true;
    cam_rail_off();
    return ESP_ERR_NOT_SUPPORTED;
}

static void cam_hw_stop(void)
{
    if (s_driver_up) {
        esp_camera_deinit();
        s_driver_up = false;
    }
    cam_rail_off();
}

static esp_err_t stub_gray(uint8_t **out_buf, int *w, int *h)
{
    const int W = CAM_W_QQVGA, H = CAM_H_QQVGA;
    uint8_t *buf = (uint8_t *)malloc((size_t)W * H);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    memset(buf, 180, (size_t)W * H);
    for (int y = 40; y < 70; y++) {
        for (int x = 40; x < 70; x++) {
            buf[y * W + x] = 40;
        }
        for (int x = 95; x < 125; x++) {
            buf[y * W + x] = 40;
        }
    }
    *out_buf = buf;
    *w = W;
    *h = H;
    s_last_was_stub = true;
    ESP_LOGW(TAG, "stub gray %dx%d (no sensor)", W, H);
    return ESP_OK;
}

esp_err_t app_cam_init(void)
{
    s_driver_up = false;
    s_hw_ok = false;
    s_hw_give_up = false;
    s_last_was_stub = false;
    s_cam_pwr_on_level = 1;
    if (PIN_CAM_XCLK < 0) {
        ESP_LOGI(TAG, "cam disabled (no pins) — stub frames");
        s_hw_give_up = true;
        cam_rail_off();
        return ESP_OK;
    }
    ESP_LOGI(TAG, "cam always-on bring-up (XCLK=%d PCLK=%d SCCB %d/%d)",
             PIN_CAM_XCLK, PIN_CAM_PCLK, PIN_CAM_SCCB_SDA, PIN_CAM_SCCB_SCL);
    if (cam_hw_start() != ESP_OK) {
        ESP_LOGW(TAG, "cam stay powered failed — stub until 'cam' retry");
        return ESP_OK; /* 不阻断整机；可串口 cam 再试 */
    }
    ESP_LOGI(TAG, "cam always-on (rail+driver kept up)");
    return ESP_OK;
}

void app_cam_suspend(void)
{
    cam_hw_stop();
}

esp_err_t app_cam_resume(void)
{
    if (PIN_CAM_XCLK < 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    s_hw_give_up = false;
    return cam_hw_start();
}

bool app_cam_sensor_ok(void)
{
    return s_hw_ok;
}

bool app_cam_last_was_stub(void)
{
    return s_last_was_stub || !s_hw_ok;
}

void app_cam_allow_retry(void)
{
    s_hw_give_up = false;
    s_hw_ok = false;
    if (s_driver_up) {
        cam_hw_stop();
    }
}

esp_err_t app_cam_capture_gray(uint8_t **out_buf, int *w, int *h)
{
    if (!out_buf || !w || !h) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_buf = NULL;
    *w = *h = 0;
    s_last_was_stub = false;

    if (cam_hw_start() != ESP_OK) {
        return stub_gray(out_buf, w, h);
    }

    for (int i = 0; i < 2; i++) {
        camera_fb_t *drop = esp_camera_fb_get();
        if (drop) {
            esp_camera_fb_return(drop);
        }
    }

    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb || !fb->buf || fb->len == 0) {
        ESP_LOGE(TAG, "fb_get failed");
        return stub_gray(out_buf, w, h);
    }

    int width = fb->width > 0 ? (int)fb->width : CAM_W_QQVGA;
    int height = fb->height > 0 ? (int)fb->height : CAM_H_QQVGA;
    size_t need = (size_t)width * (size_t)height;

    uint8_t *copy = (uint8_t *)malloc(need);
    if (!copy) {
        esp_camera_fb_return(fb);
        return ESP_ERR_NO_MEM;
    }

    if (fb->format == PIXFORMAT_GRAYSCALE && fb->len >= need) {
        memcpy(copy, fb->buf, need);
    } else if (fb->len >= need * 2) {
        for (size_t i = 0; i < need; i++) {
            copy[i] = fb->buf[i * 2];
        }
    } else {
        size_t n = fb->len < need ? fb->len : need;
        memcpy(copy, fb->buf, n);
        if (n < need) {
            memset(copy + n, 128, need - n);
        }
    }

    esp_camera_fb_return(fb);
    /* 常开：不 deinit / 不断电，下次直接再取帧 */

    *out_buf = copy;
    *w = width;
    *h = height;
    s_last_was_stub = false;
    ESP_LOGI(TAG, "capture gray %dx%d ok", width, height);
    return ESP_OK;
}

void app_cam_release(uint8_t *buf)
{
    free(buf);
}
