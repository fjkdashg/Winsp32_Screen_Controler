/*
 * main.c — 应用主循环
 *
 * 三条并行的事：
 *   1) 读 QMI8658（加速度 + 角速度）-> 解算象限 -> 通过 USB HID 传感器集合
 *      同时向 Windows 报 5 路数据（加速度计/陀螺仪/倾角计/设备方向/简易方向）
 *   2) 屏幕显示当前读数（10Hz 重绘）
 *   3) 息屏状态机：上电亮屏后按【屏幕显示】设置的超时无触摸息屏
 *      （30/60/120/300/600 秒或长亮），触摸唤醒后沿用同一设置；
 *      亮屏双击（页 0）立即息屏；2 号视图（PC 状态）停留期间常亮
 *
 * 【v14】上报节奏由 hid_sensor_pump() 内部按 Feature 的 Report Interval 管理：
 * 每个 interval 生成 5 份 Input report，主循环每 10ms 转发一份（端点不阻塞）。
 */
#include "board.h"
#include "power_axp2101.h"
#include "imu_qmi8658.h"
#include "touch_cst816.h"
#include "lcd_st7789.h"
#include "hid_sensor.h"
#include "ui.h"
#include "wifi_manager.h"
#include "ota_update.h"
#include "screen_timeout.h"
#include "cdc_log.h"
#include <stdint.h>
#include <stdio.h>

#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "app";

/* 全板共用一条 I2C 总线（IMU / 触摸 / PMIC / RTC 都在上面） */
i2c_master_bus_handle_t g_i2c_bus = NULL;

static void i2c_bus_init(void)
{
    i2c_master_bus_config_t cfg = {
        .clk_source                   = I2C_CLK_SRC_DEFAULT,
        .i2c_port                     = I2C_NUM_0,
        .scl_io_num                   = PIN_I2C_SCL,
        .sda_io_num                   = PIN_I2C_SDA,
        .glitch_ignore_cnt            = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &g_i2c_bus));
}

void app_main(void)
{
    ESP_LOGI(TAG, "boot: ESP32-S3-Touch-LCD-1.83 / HID orientation sensor");

    i2c_bus_init();

    /* 电源：尽力而为，失败也继续（默认上电状态通常可用） */
    board_power_init();

    if (!imu_init()) {
        ESP_LOGE(TAG, "IMU init failed — 屏仍会亮，但不会有数据");
    }
    if (!touch_init()) {
        ESP_LOGW(TAG, "touch init failed — 息屏后可能无法唤醒，请检查 TP_RST/TP_INT");
    }

    if (!lcd_init()) {
        ESP_LOGE(TAG, "LCD init failed");
    }
    lcd_backlight(100);   /* 上电即亮屏 */

    if (!hid_sensor_init()) {
        ESP_LOGE(TAG, "HID init failed — Windows 不会看到传感器");
    }

    /* Wi-Fi + OTA：凭据来自 NVS（CDC 口一次性配置），源码不含密码 */
    esp_err_t wifi_err = wifi_manager_init();
    if (wifi_err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed: %s", esp_err_to_name(wifi_err));
    }
    esp_err_t ota_err = ota_update_init();
    if (ota_err != ESP_OK) {
        ESP_LOGE(TAG, "OTA init failed: %s", esp_err_to_name(ota_err));
    }

    imu_sample_t s = { 0 };
    touch_point_t tp;

    int64_t last_touch_us = esp_timer_get_time();
    int64_t last_ui_us    = 0;
    int64_t last_imu_us   = 0;

    bool screen_on = true;
    bool force_redraw = true;

    /* 息屏超时由【屏幕显示】设置页控制（NVS 持久化，30s/60s/120s/300s/600s/长亮）；
     * 触摸唤醒后沿用同一设置；亮屏双击（页 0）立即息屏不受影响；
     * 2 号视图（PC 状态）停留期间暂停计时，切走后重新计时 */
    screen_timeout_init();
    int64_t last_tap_us   = 0;   /* 上一次 tap（抬起沿）时间 */
    bool    prev_pressed  = false;
    bool    press_active  = false;
    int64_t press_start_us = 0;
    uint16_t press_start_x = 0;
    uint16_t press_start_y = 0;
    uint16_t prev_poll_y   = 0;  /* 上一轮触摸 Y（设置菜单拖动滚动用） */
    int      drag_scroll   = 0;  /* 本次按下期间累计滚动量，超阈值则不算点按 */

    ESP_LOGI(TAG, "loop start");

    while (1) {
        int64_t now = esp_timer_get_time();

        /* ---- 1. 触摸 / 滑动 / 拖动滚动 / 双击 / 息屏状态机 ---- */
        bool pressed = touch_poll(&tp);
        if (pressed && !prev_pressed) {
            /* 新按下沿：记录起点，用于抬起时区分滑动与点按 */
            press_start_us = now;
            press_start_x = tp.x;
            press_start_y = tp.y;
            prev_poll_y = tp.y;
            drag_scroll = 0;
            press_active = true;

            last_touch_us = now;
            if (!screen_on) {
                /* 手动唤醒：息屏延时沿用【屏幕显示】设置 */
                screen_on = true;
                last_tap_us = 0;
                lcd_backlight(100);
                force_redraw = true;
                ESP_LOGI(TAG, "wake by touch (%u,%u)", tp.x, tp.y);
            }
        } else if (pressed) {
            last_touch_us = now;
            /* 设置页全屏触摸：任意位置按住上下滑动均实时滚动（唯一滚动驱动）。
             * 内容 Y = 基准 Y - scroll，因此 scroll 取手指位移的反号，
             * 让内容跟随手指：上滑看下方内容，下滑回到上方。 */
            int dy_poll = (int)tp.y - (int)prev_poll_y;
            int scroll_delta = -dy_poll;
            if (scroll_delta != 0 && ui_page() == -1) {
                if (ui_scroll_by(scroll_delta)) {
                    force_redraw = true;
                    drag_scroll += scroll_delta;   /* 只统计真实滚动量 */
                }
            }
            prev_poll_y = tp.y;
        }

        if (!pressed && prev_pressed && press_active) {
            /* 抬起沿：判定滑动 / 点按 */
            int dx = (int)tp.x - (int)press_start_x;
            int dy = (int)tp.y - (int)press_start_y;
            int adx = dx >= 0 ? dx : -dx;
            int ady = dy >= 0 ? dy : -dy;
            int64_t duration_ms = (now - press_start_us) / 1000;
            bool is_swipe = (duration_ms < 1200) && (adx >= 50) && (adx > ady * 2);

            if (is_swipe) {
                ui_on_swipe(dx < 0);
                ESP_LOGI(TAG, "swipe %s (%d,%d) -> page %d",
                         dx < 0 ? "left" : "right", dx, dy, ui_page());
                last_tap_us = 0;
                force_redraw = true;
            } else if (ui_page() == 0) {
                /* 首屏保留双击息屏；设置页点按交给 UI 处理 */
                if (now - last_tap_us < (int64_t)DOUBLE_TAP_MS * 1000) {
                    screen_on = false;
                    lcd_backlight(0);
                    last_tap_us = 0;
                    ESP_LOGI(TAG, "blank: double-tap");
                } else {
                    last_tap_us = now;
                }
            } else {
                /* 拖动滚动超过阈值视为滚动操作，不触发点按 */
                int adscroll = drag_scroll >= 0 ? drag_scroll : -drag_scroll;
                if (adscroll > 30) {
                    ESP_LOGI(TAG, "menu scrolled by %d px, tap suppressed", drag_scroll);
                } else {
                    ui_on_tap(press_start_x, press_start_y);
                }
                last_tap_us = 0;
                force_redraw = true;
            }
            press_active = false;
        }
        prev_pressed = pressed;

        /* ---- 2. 息屏判定（超时来自【屏幕显示】设置；长亮时不触发） ----
         * 2 号视图（PC 硬件占用）需要持续观察：停留期间不断刷新 last_touch_us，
         * 相当于暂停息屏计时；滑动切到其它页后，超时从离开时刻重新开始。 */
        if (ui_page() == 2) {
            last_touch_us = now;
        } else if (screen_on && (now - last_touch_us) > screen_timeout_get_us()) {
            screen_on = false;
            lcd_backlight(0);
            ESP_LOGI(TAG, "blank: timeout %d s no touch", screen_timeout_get_s());
        }

        /* ---- 3. 采样（100Hz 读，10Hz 处理） ---- */
        if (now - last_imu_us >= 10000) {
            last_imu_us = now;
            imu_sample_t tmp;
            if (imu_read(&tmp)) {
                if (tmp.quad != s.quad) {
                    ESP_LOGI(TAG, "quad %d -> %d (angle %.1f)", s.quad, tmp.quad, (double)tmp.roll);
                    /* 方向稳定变化 -> 主动向 PC 报告，固件是唯一判定者 */
                    char rotline[16];
                    int rotlen = snprintf(rotline, sizeof(rotline), "ROT %d\n", tmp.quad & 3);
                    if (rotlen > 0) cdc_log_write_raw(rotline, (size_t)rotlen);
                }
                s = tmp;
            }
        }

        /* ---- 4. HID 上报（5 路轮转，节奏由 hid_sensor.c 管理） ---- */
        hid_sensor_pump(&s);

        /* ---- 5. UI ---- */
        if (screen_on) {
            /* secs_to_blank：剩余秒数；长亮传 -1（UI 显示 ALWAYS ON） */
            int secs_left;
            if (screen_timeout_get_s() == 0) {
                secs_left = -1;
            } else {
                int64_t remain_us = screen_timeout_get_us() - (now - last_touch_us);
                secs_left = (int)((remain_us + 999999) / 1000000);
                if (secs_left < 0) secs_left = 0;
            }

            if (force_redraw || (now - last_ui_us) >= (int64_t)UI_REFRESH_MS * 1000) {
                last_ui_us = now;
                force_redraw = false;
                ui_draw(&s, hid_sensor_mounted(), secs_left);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
