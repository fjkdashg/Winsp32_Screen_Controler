/*
 * touch_cst816.c — CST816D 触摸（裸 I2C，不依赖 Arduino_DriveBus）
 *
 * 寄存器：
 *   0x01 gesture id
 *   0x02 finger num（>0 表示有触摸）
 *   0x03/0x04 X 低/高
 *   0x05/0x06 Y 低/高
 *
 * 注意：INT 引脚（GPIO13）这里只配置为输入并启用上拉，实际判定用轮询，
 * 因为息屏唤醒也需要可靠地捕获"按下"这一瞬间。轮询周期 10ms 足够。
 */
#include "touch_cst816.h"
#include "board.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "cst816";

/* 定义在 main.c */
extern i2c_master_bus_handle_t g_i2c_bus;

static i2c_master_dev_handle_t s_dev;

bool touch_init(void)
{
    /* 硬复位：RST 低 10ms -> 高，之后等 50ms 让芯片完成自校准 */
    gpio_config_t rst = {
        .pin_bit_mask = 1ULL << PIN_TP_RST,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rst);
    gpio_set_level(PIN_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    gpio_config_t tp_int = {
        .pin_bit_mask = 1ULL << PIN_TP_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&tp_int);

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_CST816D,
        .scl_speed_hz    = 400000,
    };
    if (i2c_master_bus_add_device(g_i2c_bus, &cfg, &s_dev) != ESP_OK) {
        ESP_LOGE(TAG, "add device failed");
        return false;
    }

    uint8_t chip_id = 0;
    if (i2c_master_transmit_receive(s_dev, (uint8_t[]){0xA7}, 1, &chip_id, 1, 100) != ESP_OK) {
        ESP_LOGW(TAG, "no ACK at 0x%02X (check TP_RST / wiring)", ADDR_CST816D);
        return false;
    }
    ESP_LOGI(TAG, "CST816 online, chip id 0x%02X", chip_id);
    return true;
}

bool touch_poll(touch_point_t *out)
{
    uint8_t buf[5] = { 0 };
    uint8_t reg = 0x02;
    if (i2c_master_transmit_receive(s_dev, &reg, 1, buf, 5, 100) != ESP_OK) {
        out->pressed = false;
        return false;
    }

    uint8_t fingers = buf[0] & 0x0F;
    out->pressed = (fingers > 0);
    out->x = (uint16_t)(((buf[1] & 0x0F) << 8) | buf[2]);
    out->y = (uint16_t)(((buf[3] & 0x0F) << 8) | buf[4]);
    return out->pressed;
}
