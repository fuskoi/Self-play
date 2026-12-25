#include "drivers.h"
#include "board_pins.h"
#include "i2c_bus.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "vl53l5cx_api.h"
#include "vl53l5cx_plugin_detection_thresholds.h"
#include <string.h>

static const char *TAG = "tof";

/* 8 位 I2C 地址（ST ULD 约定）；A 改址后 B 保持默认，避免总线冲突 */
#define TOF_ADDR_DEFAULT_8BIT  VL53L5CX_DEFAULT_I2C_ADDRESS /* 默认 0x52 */
#define TOF_ADDR_A_8BIT        ((uint16_t)0x54)
#define TOF_ADDR_B_8BIT        TOF_ADDR_DEFAULT_8BIT

#define TOF_ADDR7_DEFAULT      ((uint8_t)(TOF_ADDR_DEFAULT_8BIT >> 1)) /* 0x29 */
#define TOF_ADDR7_A            ((uint8_t)(TOF_ADDR_A_8BIT >> 1))       /* 0x2A */

#define TOF_HZ_ACTIVE          15
#define TOF_HZ_STANDBY         2
#define TOF_INVALID_MM         4000
#define TOF_STATUS_OK_A        5
#define TOF_STATUS_OK_B        9

static bool s_irq;
static bool s_hw_ok;        /* A 或 B 至少一颗可用 */
static bool s_hw_a;
static bool s_hw_b;
static bool s_ranging;

static VL53L5CX_Configuration s_dev_a;
static VL53L5CX_Configuration s_dev_b;
static VL53L5CX_ResultsData s_res_a;
static VL53L5CX_ResultsData s_res_b;

static void fill_const(uint16_t d[APP_TOF_ZONE_N], uint16_t mm)
{
    for (int i = 0; i < APP_TOF_ZONE_N; i++) {
        d[i] = mm;
    }
}

static void xshut_set(gpio_num_t pin, int level)
{
    gpio_set_level(pin, level);
}

static esp_err_t i2c_bus_init(void)
{
    return i2c_bus_ensure_init();
}

static bool status_valid(uint8_t st)
{
    /* 5/9 为手册推荐；近距桌面联调常见 6/7/8，一并放行 */
    return (st == 5) || (st == 6) || (st == 7) || (st == 8) || (st == 9) ||
           (st == TOF_STATUS_OK_A) || (st == TOF_STATUS_OK_B);
}

static void results_to_zones(const VL53L5CX_ResultsData *res, uint16_t out[APP_TOF_ZONE_N])
{
    for (int i = 0; i < APP_TOF_ZONE_N; i++) {
        uint8_t n = 0;
#ifndef VL53L5CX_DISABLE_NB_TARGET_DETECTED
        n = res->nb_target_detected[i];
#else
        n = 1;
#endif
        uint8_t st = 0;
#ifndef VL53L5CX_DISABLE_TARGET_STATUS
        st = res->target_status[i];
#endif
        int16_t dist = TOF_INVALID_MM;
#ifndef VL53L5CX_DISABLE_DISTANCE_MM
        dist = res->distance_mm[i];
#endif
        /* 20mm～3.5m：桌面挥手也能进算法；状态异常但距离合理时也保留 */
        if (n > 0 && dist >= 20 && dist < TOF_INVALID_MM &&
            (status_valid(st) || (dist >= 50 && dist < 3000))) {
            out[i] = (uint16_t)dist;
        } else {
            out[i] = TOF_INVALID_MM;
        }
    }
}

static uint8_t configure_sensor(VL53L5CX_Configuration *dev, const char *name)
{
    uint8_t st;
    uint8_t is_alive = 0;

    st = vl53l5cx_is_alive(dev, &is_alive);
    if (st != VL53L5CX_STATUS_OK || !is_alive) {
        ESP_LOGE(TAG, "%s not alive (st=%u alive=%u)", name, st, is_alive);
        return VL53L5CX_STATUS_ERROR;
    }

    st = vl53l5cx_init(dev);
    if (st != VL53L5CX_STATUS_OK) {
        ESP_LOGE(TAG, "%s init failed (%u)", name, st);
        return st;
    }

    st |= vl53l5cx_set_resolution(dev, VL53L5CX_RESOLUTION_8X8);
    st |= vl53l5cx_set_ranging_frequency_hz(dev, TOF_HZ_ACTIVE);
    st |= vl53l5cx_set_target_order(dev, VL53L5CX_TARGET_ORDER_CLOSEST);
    st |= vl53l5cx_set_ranging_mode(dev, VL53L5CX_RANGING_MODE_CONTINUOUS);
    if (st != VL53L5CX_STATUS_OK) {
        ESP_LOGE(TAG, "%s config failed (%u)", name, st);
        return st;
    }

    ESP_LOGI(TAG, "%s ready @0x%02X", name, (unsigned)dev->platform.address);
    return VL53L5CX_STATUS_OK;
}

/** A：允许 0x29 或已在 0x2A。B：只能是 0x29，绝不能误用 A 的 0x2A。 */
static uint16_t pick_addr8_for_a(const char *tag)
{
    bool at29 = i2c_bus_probe(TOF_ADDR7_DEFAULT);
    bool at2a = i2c_bus_probe(TOF_ADDR7_A);
    ESP_LOGI(TAG, "%s probe 7bit: 0x29=%d 0x2A=%d", tag, (int)at29, (int)at2a);
    if (at29) {
        return TOF_ADDR_DEFAULT_8BIT;
    }
    if (at2a) {
        return TOF_ADDR_A_8BIT;
    }
    return 0; /* 无设备 */
}

/** 烧录/USB 软复位不断 3V3，ToF 地址会残留；用 LPN 长拉低模拟掉电 */
static void lpn_hard_reset_both(void)
{
    xshut_set(PIN_TOF_A_XSHUT, 0);
    xshut_set(PIN_TOF_B_XSHUT, 0);
    vTaskDelay(pdMS_TO_TICKS(80));
    /* 再抬高一下再拉低，清掉软复位后偶发「LPN 低仍 ACK」 */
    xshut_set(PIN_TOF_A_XSHUT, 1);
    xshut_set(PIN_TOF_B_XSHUT, 1);
    vTaskDelay(pdMS_TO_TICKS(30));
    xshut_set(PIN_TOF_A_XSHUT, 0);
    xshut_set(PIN_TOF_B_XSHUT, 0);
    vTaskDelay(pdMS_TO_TICKS(500));
    bool at29 = i2c_bus_probe(TOF_ADDR7_DEFAULT);
    bool at2a = i2c_bus_probe(TOF_ADDR7_A);
    ESP_LOGI(TAG, "both LPN low; bus 0x29=%d 0x2A=%d OLED=%d (want ToF=0)",
             (int)at29, (int)at2a, (int)i2c_bus_probe(0x3C));
    if (at29 || at2a) {
        ESP_LOGW(TAG, "ToF still ACK while LPN low — hold longer");
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}

static bool bringup_a(void)
{
    xshut_set((gpio_num_t)PIN_TOF_A_XSHUT, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    xshut_set((gpio_num_t)PIN_TOF_A_XSHUT, 1);
    vTaskDelay(pdMS_TO_TICKS(150));

    memset(&s_dev_a, 0, sizeof(s_dev_a));
    uint16_t cur = pick_addr8_for_a("ToF-A");
    if (cur == 0) {
        ESP_LOGE(TAG, "ToF-A no ACK on 0x29/0x2A");
        return false;
    }
    vl53l5cx_esp_platform_init(&s_dev_a.platform, cur);
    if (cur != TOF_ADDR_A_8BIT) {
        if (vl53l5cx_set_i2c_address(&s_dev_a, TOF_ADDR_A_8BIT) != VL53L5CX_STATUS_OK) {
            ESP_LOGW(TAG, "ToF-A set_i2c_address →0x54 fail");
            return false;
        }
        /* 改址后确认在 0x2A，默认址应消失 */
        vTaskDelay(pdMS_TO_TICKS(20));
        if (!i2c_bus_probe(TOF_ADDR7_A)) {
            ESP_LOGW(TAG, "ToF-A readdr: 0x2A no ACK");
            return false;
        }
    } else {
        ESP_LOGI(TAG, "ToF-A already @0x54 (post-flash residue), skip readdr");
        s_dev_a.platform.address = TOF_ADDR_A_8BIT;
    }
    return configure_sensor(&s_dev_a, "ToF-A") == VL53L5CX_STATUS_OK;
}

/**
 * B 必须出现在默认 0x29。
 * A 已成功时保持 A LPN 高（已在 0x2A），勿再拉低 A，否则会丢掉已下载固件。
 * 期望：A 在则 0x29=1 且 0x2A=1；A 失败已关则 0x29=1 且 0x2A=0。
 */
static bool bringup_b(void)
{
    for (int try_n = 0; try_n < 6; try_n++) {
        xshut_set((gpio_num_t)PIN_TOF_B_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(120 + try_n * 40));
        xshut_set((gpio_num_t)PIN_TOF_B_XSHUT, 1);
        vTaskDelay(pdMS_TO_TICKS(250 + try_n * 50));

        bool at29 = i2c_bus_probe(TOF_ADDR7_DEFAULT);
        bool at2a = i2c_bus_probe(TOF_ADDR7_A);
        ESP_LOGI(TAG, "ToF-B try%d probe 0x29=%d 0x2A=%d (need 0x29=1%s)",
                 try_n + 1, (int)at29, (int)at2a,
                 s_hw_a ? ", A@0x2A ok" : ", 0x2A=0");
        if (!at29) {
            continue;
        }
        if (!s_hw_a && at2a) {
            /* A 已关却仍有 0x2A：总线脏，不能当 B */
            continue;
        }

        memset(&s_dev_b, 0, sizeof(s_dev_b));
        vl53l5cx_esp_platform_init(&s_dev_b.platform, TOF_ADDR_DEFAULT_8BIT);
        if (configure_sensor(&s_dev_b, "ToF-B") == VL53L5CX_STATUS_OK) {
            return true;
        }
    }
    return false;
}

static esp_err_t hw_init_dual_once(void)
{
    s_hw_a = false;
    s_hw_b = false;
    s_ranging = false;

    lpn_hard_reset_both();

    ESP_LOGI(TAG, "--- bring up ToF-A ---");
    if (bringup_a()) {
        s_hw_a = true;
    } else {
        ESP_LOGW(TAG, "A fail — drop A, still try B");
        xshut_set(PIN_TOF_A_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    vTaskDelay(pdMS_TO_TICKS(200));

    ESP_LOGI(TAG, "--- bring up ToF-B (must ACK 0x29, not 0x2A) ---");
    if (bringup_b()) {
        s_hw_b = true;
    } else {
        ESP_LOGW(TAG, "ToF-B fail — LPN GPIO%d 未出干净 0x29", PIN_TOF_B_XSHUT);
        xshut_set(PIN_TOF_B_XSHUT, 0);
        /* A 若成功，保持 A 高继续单机 */
        if (s_hw_a) {
            xshut_set(PIN_TOF_A_XSHUT, 1);
        }
    }

    if (!s_hw_a && !s_hw_b) {
        return ESP_FAIL;
    }

    uint8_t st = 0;
    if (s_hw_a) {
        st |= vl53l5cx_start_ranging(&s_dev_a);
    }
    if (s_hw_b) {
        st |= vl53l5cx_start_ranging(&s_dev_b);
    }
    if (st != VL53L5CX_STATUS_OK) {
        ESP_LOGE(TAG, "start_ranging failed (%u)", st);
        return ESP_FAIL;
    }
    s_ranging = true;
    ESP_LOGI(TAG, "tof HW ready A=%d B=%d (A@0x54 B@0x52)", (int)s_hw_a, (int)s_hw_b);
    return ESP_OK;
}

static esp_err_t hw_init_dual(void)
{
    esp_err_t err = hw_init_dual_once();
    /* 烧录后首次常见 A=1 B=0：再整组 LPN 复位重试一次，少拔插 USB */
    if (err == ESP_OK && s_hw_a && !s_hw_b) {
        ESP_LOGW(TAG, "B missing after flash-like boot — full LPN reset retry");
        xshut_set(PIN_TOF_A_XSHUT, 0);
        xshut_set(PIN_TOF_B_XSHUT, 0);
        vTaskDelay(pdMS_TO_TICKS(600));
        err = hw_init_dual_once();
    }
    return err;
}

static bool s_bringup_done;

esp_err_t tof_init(void)
{
    /* 只做总线/脚；双机 init（软 I2C 下固件）放到 tof_task，与单测同上下文 */
    esp_err_t err = i2c_bus_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c init fail %s", esp_err_to_name(err));
        s_hw_ok = false;
        return err;
    }

    gpio_config_t io = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_TOF_A_XSHUT) | (1ULL << PIN_TOF_B_XSHUT),
    };
    gpio_config(&io);
    xshut_set(PIN_TOF_A_XSHUT, 0);
    xshut_set(PIN_TOF_B_XSHUT, 0);

    if (PIN_TOF_INT >= 0) {
        gpio_config_t in = {
            .mode = GPIO_MODE_INPUT,
            .pin_bit_mask = (1ULL << PIN_TOF_INT),
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&in);
    }

    s_bringup_done = false;
    s_hw_ok = false;
    ESP_LOGI(TAG, "tof pins ready — HW bringup deferred to tof_task");
    return ESP_OK;
}

esp_err_t tof_ensure_hw(void)
{
    if (s_bringup_done) {
        return s_hw_ok ? ESP_OK : ESP_FAIL;
    }
    s_bringup_done = true;
    esp_err_t err = hw_init_dual();
    s_hw_ok = (err == ESP_OK);
    if (!s_hw_ok) {
        ESP_LOGE(TAG, "HW init failed — LPN→GPIO%d/%d  SDA%d SCL%d",
                 PIN_TOF_A_XSHUT, PIN_TOF_B_XSHUT, PIN_I2C_SDA, PIN_I2C_SCL);
    }
    return err;
}

esp_err_t tof_read_both(uint16_t a[APP_TOF_ZONE_N], uint16_t b[APP_TOF_ZONE_N])
{
    if (!a || !b) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_hw_ok) {
        fill_const(a, TOF_INVALID_MM);
        fill_const(b, TOF_INVALID_MM);
        return ESP_ERR_INVALID_STATE;
    }

    bool got = false;
    uint8_t ready = 0;
    uint8_t st;

    if (s_hw_a) {
        st = vl53l5cx_check_data_ready(&s_dev_a, &ready);
        if (st == VL53L5CX_STATUS_OK && ready) {
            if (vl53l5cx_get_ranging_data(&s_dev_a, &s_res_a) == VL53L5CX_STATUS_OK) {
                results_to_zones(&s_res_a, a);
                got = true;
            } else {
                fill_const(a, TOF_INVALID_MM);
            }
        } else {
            fill_const(a, TOF_INVALID_MM);
        }
    } else {
        fill_const(a, TOF_INVALID_MM);
    }

    if (s_hw_b) {
        ready = 0;
        st = vl53l5cx_check_data_ready(&s_dev_b, &ready);
        if (st == VL53L5CX_STATUS_OK && ready) {
            if (vl53l5cx_get_ranging_data(&s_dev_b, &s_res_b) == VL53L5CX_STATUS_OK) {
                results_to_zones(&s_res_b, b);
                got = true;
            } else {
                fill_const(b, TOF_INVALID_MM);
            }
        } else {
            fill_const(b, TOF_INVALID_MM);
        }
    } else {
        fill_const(b, TOF_INVALID_MM);
    }

    return got ? ESP_OK : ESP_ERR_NOT_FINISHED;
}

esp_err_t tof_enter_autonomous_irq(void)
{
    ESP_LOGI(TAG, "autonomous irq mode");
    if (!s_hw_ok) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_ranging) {
        if (s_hw_a) {
            vl53l5cx_stop_ranging(&s_dev_a);
        }
        if (s_hw_b) {
            vl53l5cx_stop_ranging(&s_dev_b);
        }
        s_ranging = false;
    }

    VL53L5CX_DetectionThresholds thresholds[VL53L5CX_NB_THRESHOLDS];
    memset(thresholds, 0, sizeof(thresholds));
    for (int i = 0; i < (VL53L5CX_NB_THRESHOLDS - 1); i++) {
        thresholds[i].zone_num = (uint8_t)i;
        thresholds[i].measurement = VL53L5CX_DISTANCE_MM;
        thresholds[i].type = VL53L5CX_LESS_THAN_EQUAL_MIN_CHECKER;
        thresholds[i].mathematic_operation = VL53L5CX_OPERATION_OR;
        thresholds[i].param_low_thresh = 1800;
        thresholds[i].param_high_thresh = 0;
    }
    thresholds[VL53L5CX_NB_THRESHOLDS - 1].zone_num = VL53L5CX_LAST_THRESHOLD;

    if (s_hw_a) {
        vl53l5cx_set_detection_thresholds_enable(&s_dev_a, 0);
        vl53l5cx_set_detection_thresholds(&s_dev_a, thresholds);
        vl53l5cx_set_detection_thresholds_enable(&s_dev_a, 1);
        vl53l5cx_set_ranging_mode(&s_dev_a, VL53L5CX_RANGING_MODE_AUTONOMOUS);
        vl53l5cx_set_ranging_frequency_hz(&s_dev_a, TOF_HZ_STANDBY);
        vl53l5cx_start_ranging(&s_dev_a);
    }
    if (s_hw_b) {
        vl53l5cx_set_power_mode(&s_dev_b, VL53L5CX_POWER_MODE_SLEEP);
    }

    s_ranging = true;
    return ESP_OK;
}

esp_err_t tof_enter_active_mode(void)
{
    ESP_LOGI(TAG, "active ranging mode");
    if (!s_hw_ok) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_ranging) {
        if (s_hw_a) {
            vl53l5cx_stop_ranging(&s_dev_a);
        }
        if (s_hw_b) {
            vl53l5cx_stop_ranging(&s_dev_b);
        }
        s_ranging = false;
    }

    if (s_hw_a) {
        vl53l5cx_set_detection_thresholds_enable(&s_dev_a, 0);
        vl53l5cx_set_ranging_mode(&s_dev_a, VL53L5CX_RANGING_MODE_CONTINUOUS);
        vl53l5cx_set_ranging_frequency_hz(&s_dev_a, TOF_HZ_ACTIVE);
        vl53l5cx_set_resolution(&s_dev_a, VL53L5CX_RESOLUTION_8X8);
        vl53l5cx_start_ranging(&s_dev_a);
    }
    if (s_hw_b) {
        vl53l5cx_set_power_mode(&s_dev_b, VL53L5CX_POWER_MODE_WAKEUP);
        vl53l5cx_set_ranging_mode(&s_dev_b, VL53L5CX_RANGING_MODE_CONTINUOUS);
        vl53l5cx_set_ranging_frequency_hz(&s_dev_b, TOF_HZ_ACTIVE);
        vl53l5cx_set_resolution(&s_dev_b, VL53L5CX_RESOLUTION_8X8);
        vl53l5cx_start_ranging(&s_dev_b);
    }
    s_ranging = true;
    return ESP_OK;
}

bool tof_irq_pending(void)
{
    if (PIN_TOF_INT >= 0 && gpio_get_level(PIN_TOF_INT) == 0) {
        s_irq = true;
    }
    return s_irq;
}

void tof_irq_clear(void)
{
    s_irq = false;
}

bool tof_hw_a_ok(void)
{
    return s_hw_a;
}

bool tof_hw_b_ok(void)
{
    return s_hw_b;
}
