/*
 * power_axp2101.c — 尽量不依赖 PMIC，但先尝试把各路 LDO 拉到 3.3V。
 *
 * 原理图电源树（1.83）：
 *   DCDC1 -> VCC3V3  (ESP32-S3、QMI8658 VDD、上拉)
 *   ALDO1 -> VL1_3.3V
 *   ALDO2 -> VL2_3.3V
 *   ALDO3 -> VL3_3V
 *   ALDO4 -> VL3_1.8V
 *   BLDO1/BLDO2 -> VL_2.8V
 *   CPUSLDO -> 1.2V
 *
 * 从微雪 Arduino 示例看（01_HelloWorld 不初始化 PMIC 即亮屏），出厂默认状态已可用；
 * 这里做的是兜底：如果 0x34 有应答，就显式打开三路 ALDO 与 BLDO，避免换了电池/掉电后不亮。
 *
 * 寄存器地址与电压公式已核对官方 ESP-IDF 示例 01_AXP2101/main/axp2101_registers.h
 * （来源 https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/ ）：
 *   LDO_ONOFF_CTRL0=0x90、LDO_VOL0..5=0x92..0x97、
 *   AXP2101_LDO_MIN_MV=500、AXP2101_LDO_STEP_MV=100 → 均与本文件一致。
 */
#include "power_axp2101.h"
#include "board.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "axp2101";

/* AXP2101 寄存器（见 AXP2101 datasheet） */
#define REG_LDO_ONOFF_CTRL0  0x90  /* bit0 ALDO1 .. bit3 ALDO4, bit4 BLDO1, bit5 BLDO2 */
#define REG_ALDO1_VOL        0x92
#define REG_ALDO2_VOL        0x93
#define REG_ALDO3_VOL        0x94
#define REG_ALDO4_VOL        0x95
#define REG_BLDO1_VOL        0x96
#define REG_BLDO2_VOL        0x97

/* 电压码：0.5V + 0.1V*n，n=0..31 */
static inline uint8_t vol_to_code(float v)
{
    int n = (int)((v - 0.5f) / 0.1f + 0.5f);
    if (n < 0) n = 0;
    if (n > 31) n = 31;
    return (uint8_t)n;
}

static bool axp_write(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(dev, buf, 2, 100) == ESP_OK;
}

static bool axp_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(dev, &reg, 1, val, 1, 100) == ESP_OK;
}

bool board_power_init(void)
{
    extern i2c_master_bus_handle_t g_i2c_bus;

    if (g_i2c_bus == NULL) {
        ESP_LOGW(TAG, "i2c bus not ready");
        return false;
    }

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_AXP2101,
        .scl_speed_hz    = 100000,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(g_i2c_bus, &cfg, &dev) != ESP_OK) {
        ESP_LOGW(TAG, "add device failed");
        return false;
    }

    uint8_t id = 0;
    if (!axp_read(dev, 0x00, &id)) {
        ESP_LOGW(TAG, "AXP2101 not present (no ACK at 0x%02X) -> keep default power state", ADDR_AXP2101);
        i2c_master_bus_rm_device(dev);
        return false;
    }

    ESP_LOGI(TAG, "AXP2101 online, status1=0x%02X", id);

    /* 电压：ALDO1/2 = 3.3V, ALDO3 = 3.0V, ALDO4 = 1.8V, BLDO1/2 = 2.8V（按原理图标注） */
    axp_write(dev, REG_ALDO1_VOL, vol_to_code(3.3f));
    axp_write(dev, REG_ALDO2_VOL, vol_to_code(3.3f));
    axp_write(dev, REG_ALDO3_VOL, vol_to_code(3.0f));
    axp_write(dev, REG_ALDO4_VOL, vol_to_code(1.8f));
    axp_write(dev, REG_BLDO1_VOL, vol_to_code(2.8f));
    axp_write(dev, REG_BLDO2_VOL, vol_to_code(2.8f));

    /* 使能 ALDO1..3 + BLDO1..2（ALDO4 是 1.8V 逻辑电平，按需保留使能） */
    uint8_t on = 0;
    axp_read(dev, REG_LDO_ONOFF_CTRL0, &on);
    on |= 0x3F;                     /* bit0..bit5 */
    axp_write(dev, REG_LDO_ONOFF_CTRL0, on);

    i2c_master_bus_rm_device(dev);
    ESP_LOGI(TAG, "LDO configured (onoff=0x%02X)", on);
    return true;
}
