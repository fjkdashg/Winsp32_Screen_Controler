/*
 * imu_qmi8658.c — QMI8658 裸寄存器驱动（不依赖 SensorLib）
 *
 * 初始化序列已与官方 SensorLib 逐位核对（2026-11-14，来源：
 * https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/  →
 * 官方示例包 examples/arduino/libraries/SensorLib/src/），不再是经验值：
 *   0x60 <- 0xB0    软复位        SensorLib::begin()       QMI8658_REG_RESET
 *   0x02 <- 0x40    CTRL1 bit6    SensorLib::begin()       setRegisterBit(CTRL1, 6)
 *   0x03 <- 0x23    CTRL2 ±8g / 1kHz   ACC_RANGE_8G(2)<<4 | ACC_ODR_1000Hz(3)
 *   0x04 <- 0x53    CTRL3 ±512dps / 896.8Hz
 *                   GYR_RANGE_512DPS(5)<<4 | GYR_ODR_896_8Hz(3)
 *                   （旧注释写「±2048dps / 1kHz」有误，按官方 SensorLib
 *                     GyroRange/GyroODR 枚举与 configGyroscope() 的掩码修正）
 *   0x06 <- 0x11    CTRL5 低通使能
 *   0x08 <- 0x03    CTRL7 bit0=ACC_EN + bit1=GYR_EN
 *                   SensorLib::enableAccelerometer() / enableGyroscope()
 *   读 0x35 起 12 字节 = AX..AZ(6B) + GX..GZ(6B)，寄存器 0x35..0x40 连续
 *                   （官方 REG_QMI8658Constants.h: QMI8658_REG_GX_L = 0x3B）
 *
 * 量程换算（官方 SensorQMI8658.hpp）：
 *   accelScales = 8.0/32768.0 g per LSB → 4096 LSB/g
 *   gyroScales  = 512.0/32768.0 dps per LSB → 64 LSB/dps
 * 地址：官方 QMI8658_L_SLAVE_ADDRESS = 0x6B、H = 0x6A，probe() 两个都试。
 * 若读数恒为 0，先查 I2C 与 CTRL7，不要改 CTRL1（0x40 已由官方确认）。
 */
#include "imu_qmi8658.h"
#include "board.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>

static const char *TAG = "qmi8658";

/* 定义在 main.c，全板共用一条 I2C 总线 */
extern i2c_master_bus_handle_t g_i2c_bus;

#define REG_WHO_AM_I   0x00
#define REG_CTRL1      0x02
#define REG_CTRL2      0x03
#define REG_CTRL3      0x04
#define REG_CTRL5      0x06
#define REG_CTRL7      0x08
#define REG_RESET      0x60
#define REG_AX_L       0x35
#define REG_GX_L       0x3B

#define WHO_AM_I_VAL   0x05

/* 官方量程：CTRL2=0x23 -> 8.0/32768.0 g/LSB；
 *          CTRL3=0x53 -> 512.0/32768.0 dps/LSB */
#define ACC_G_PER_LSB   (8.0f / 32768.0f)
#define GYRO_DPS_PER_LSB (512.0f / 32768.0f)

static i2c_master_dev_handle_t s_dev;
static uint8_t s_addr = ADDR_QMI8658;
static float s_ax, s_ay, s_az;      /* 加速度 EMA */
static float s_gx, s_gy, s_gz;      /* 角速度 EMA */
static int s_quad = 0;

static bool rd(uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len, 100) == ESP_OK;
}

static bool wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return i2c_master_transmit(s_dev, b, 2, 100) == ESP_OK;
}

static bool probe(uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = addr,
        .scl_speed_hz    = 400000,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(g_i2c_bus, &cfg, &dev) != ESP_OK) {
        return false;
    }
    uint8_t who = 0;
    bool ok = (i2c_master_transmit_receive(dev, (uint8_t[]){REG_WHO_AM_I}, 1, &who, 1, 100) == ESP_OK)
              && (who == WHO_AM_I_VAL);
    if (ok) {
        s_dev = dev;
        s_addr = addr;
    } else {
        i2c_master_bus_rm_device(dev);
    }
    return ok;
}

bool imu_init(void)
{
    if (!probe(ADDR_QMI8658) && !probe(0x6A)) {
        ESP_LOGE(TAG, "QMI8658 not found (tried 0x6B / 0x6A)");
        return false;
    }
    ESP_LOGI(TAG, "QMI8658 found at 0x%02X", s_addr);

    wr(REG_RESET, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(30));

    wr(REG_CTRL1, 0x40);
    wr(REG_CTRL2, 0x23);
    wr(REG_CTRL3, 0x53);
    wr(REG_CTRL5, 0x11);
    wr(REG_CTRL7, 0x03);
    vTaskDelay(pdMS_TO_TICKS(50));
    return true;
}

/* 角度差归一化到 [-180,180] */
static float ang_diff(float a, float b)
{
    float d = a - b;
    while (d > 180.0f)  d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

static int nearest_quad(float ang)
{
    int q = (int)floorf((ang + 45.0f) / 90.0f);
    q &= 3;
    return q;
}

bool imu_read(imu_sample_t *out)
{
    /* 0x35..0x40 连续：加速度 6B + 角速度 6B，一次 I2C 读回 */
    uint8_t b[12];
    if (!rd(REG_AX_L, b, sizeof(b))) {
        return false;
    }

    int16_t raw_x = (int16_t)((b[1] << 8) | b[0]);
    int16_t raw_y = (int16_t)((b[3] << 8) | b[2]);
    int16_t raw_z = (int16_t)((b[5] << 8) | b[4]);
    int16_t raw_gx = (int16_t)((b[7] << 8) | b[6]);
    int16_t raw_gy = (int16_t)((b[9] << 8) | b[8]);
    int16_t raw_gz = (int16_t)((b[11] << 8) | b[10]);

    /* 官方 CTRL2=0x23 → ±8g；CTRL3=0x53 → ±512dps */
    float x = (float)raw_x * ACC_G_PER_LSB;
    float y = (float)raw_y * ACC_G_PER_LSB;
    float z = (float)raw_z * ACC_G_PER_LSB;
    float gx = (float)raw_gx * GYRO_DPS_PER_LSB;
    float gy = (float)raw_gy * GYRO_DPS_PER_LSB;
    float gz = (float)raw_gz * GYRO_DPS_PER_LSB;

    s_ax = s_ax + EMA_ALPHA * (x - s_ax);
    s_ay = s_ay + EMA_ALPHA * (y - s_ay);
    s_az = s_az + EMA_ALPHA * (z - s_az);
    s_gx = s_gx + EMA_ALPHA * (gx - s_gx);
    s_gy = s_gy + EMA_ALPHA * (gy - s_gy);
    s_gz = s_gz + EMA_ALPHA * (gz - s_gz);

    /* 重力在板面内的方向：atan2(ay, ax)。
     * 2026-11-17 实测修正：芯片贴装方向使屏幕正放（顶边朝上）时
     * ax≈+1、ay≈0（并非注释原假设的 ax≈0、ay≈±1），旧公式
     * atan2(ax, ay) 会把正放判成 98° -> Q1(ROT 90)。
     * 新公式实测：正放(0.93,-0.13)->-8°->Q0；顺时针转 90°
     * (-0.08,0.996)->94.6°->Q1，顺时针方向角度递增，与操作直觉一致。 */
    float ang = atan2f(s_ay, s_ax) * 57.29578f + QUAD_OFFSET_DEG;
    while (ang < 0.0f)     ang += 360.0f;
    while (ang >= 360.0f)  ang -= 360.0f;

    /* 象限判定：先看"最近象限"，但要越过当前象限中心 45°+迟滞 才接受，
     * 这样在边界附近来回抖动时不会反复切换。 */
    static int cand_last = -1;
    static int cand_cnt = 0;

    int cand = nearest_quad(ang);
    float d = ang_diff(ang, (float)(s_quad * 90));

    if (cand != s_quad && fabsf(d) > (45.0f + ANGLE_HYST_DEG)) {
        if (cand == cand_last) {
            cand_cnt++;
        } else {
            cand_last = cand;
            cand_cnt = 1;
        }
        if (cand_cnt >= STABLE_FRAMES) {
            s_quad = cand;
            cand_cnt = 0;
            cand_last = -1;
        }
    } else {
        cand_last = -1;
        cand_cnt = 0;
    }

    out->ax = s_ax;
    out->ay = s_ay;
    out->az = s_az;
    out->gx = s_gx;
    out->gy = s_gy;
    out->gz = s_gz;
    out->roll = ang;
    out->quad = s_quad;
    out->stable = (cand_cnt == 0);
    return true;
}

int imu_current_quad(void)
{
    return s_quad & 3;
}
