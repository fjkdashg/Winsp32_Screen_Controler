/*
 * screen_timeout.c — 屏幕息屏超时设置（NVS 持久化）
 *
 * 设置页（-1 页【屏幕显示】）可选项：30/60/120/300/600 秒 / 长亮(0)。
 */
#include "screen_timeout.h"

#include "nvs_flash.h"
#include "esp_log.h"

#include <stdlib.h>

static const char *TAG = "scrnto";

#define ST_NAMESPACE  "ui"
#define ST_KEY        "blank_s"
#define ST_DEFAULT_S  30

static int s_seconds = ST_DEFAULT_S;   /* 0 = 长亮 */

static int clamp_valid(int seconds)
{
    switch (seconds) {
        case 30: case 60: case 120: case 300: case 600: case 0:
            return seconds;
        default:
            return ST_DEFAULT_S;
    }
}

void screen_timeout_init(void)
{
    nvs_handle_t h;
    if (nvs_open(ST_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        int32_t v = ST_DEFAULT_S;
        if (nvs_get_i32(h, ST_KEY, &v) == ESP_OK) {
            s_seconds = clamp_valid((int)v);
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "blank timeout = %d s", s_seconds);
}

int screen_timeout_get_s(void)
{
    return s_seconds;
}

void screen_timeout_set_s(int seconds)
{
    seconds = clamp_valid(seconds);
    if (seconds == s_seconds) {
        return;
    }
    s_seconds = seconds;

    nvs_handle_t h;
    esp_err_t err = nvs_open(ST_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return;
    }
    err = nvs_set_i32(h, ST_KEY, (int32_t)s_seconds);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "blank timeout -> %d s", s_seconds);
}

int64_t screen_timeout_get_us(void)
{
    if (s_seconds == 0) {
        return INT64_MAX;   /* 长亮 */
    }
    return (int64_t)s_seconds * 1000000LL;
}
