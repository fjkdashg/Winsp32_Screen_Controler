/*
 * board.h — ESP32-S3-Touch-LCD-1.83（微雪，SKU 32791，-EN 不带电池版）板级常量
 *
 * 硬件参数的唯一权威来源（2026-11-14 逐项核对）：
 *   官方文档     https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/
 *   官方原理图   https://www.waveshare.net/w/upload/6/6a/ESP32-S3-Touch-LCD-1.83-schematic.pdf
 *   官方示例仓库 https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.83
 *     · examples/arduino/libraries/Mylibrary/pin_config.h      → 全部 GPIO 宏
 *     · examples/arduino/libraries/SensorLib/src/...            → QMI8658 寄存器与量程
 *     · examples/esp-idf/01_AXP2101/main/axp2101_registers.h   → AXP2101 寄存器
 *   官方 BSP 组件 waveshare/esp32_s3_touch_lcd_1_83 v2.0.0
 *     · include/bsp/esp32_s3_touch_lcd_1_83.h    → GPIO、SPI 时钟 24MHz
 *     · include/bsp/display.h                   → 240x284 / RGB / 16bpp
 *     · esp32_s3_touch_lcd_1_83.c               → 不设 gap、invert_color(true)
 *
 *   - LCD  ST7789P  240x284  SPI: DC=4 CS=5 SCL=6 SDA=7 RST=38 BL=40
 *   - TP   CST816D  I2C 0x15  : RST=39 INT=13
 *   - IMU  QMI8658  I2C 0x6B  : SDA=15 SCL=14
 *   - PMIC AXP2101  I2C 0x34  : 与 IMU/TP/RTC 共用 15/14
 *   - RTC  PCF85063 I2C 0x51
 *
 * 核对结论：GPIO、I2C 地址、分辨率、颜色顺序、SPI mode 0、invert_color(true)
 * 与官方完全一致；LCD_GAP_Y 与 SPI 时钟已按官方 BSP 修正（见下方注释）。
 */
#pragma once

#define PIN_I2C_SDA        15
#define PIN_I2C_SCL        14

#define PIN_LCD_DC         4
#define PIN_LCD_CS         5
#define PIN_LCD_SCLK       6
#define PIN_LCD_MOSI       7
#define PIN_LCD_RST        38
#define PIN_LCD_BL         40   /* 背光，经驱动管，高电平点亮；官方示例直接 digitalWrite HIGH */

#define PIN_TP_RST         39
#define PIN_TP_INT         13

/* 面板可视区 240x284。
 * 官方 BSP bsp_display_new() 完全不调用 esp_lcd_panel_set_gap()，
 * 官方 Arduino 01_HelloWorld / 02_Drawing_board / 08_LVGL_QMI8658_ui 的
 * Arduino_ST7789 构造参数也都是 (0,0,0,0)，即 gap = 0。
 * 因此这里取 0（旧值 18 是经验猜测，会把画面整体下移 18 行）。
 * 仅当实机出现上下错位时才试 20（05_GFX_Clock 示例用了 row_offset1=20）。 */
#define LCD_W              240
#define LCD_H              284
#define LCD_GAP_X          0
#define LCD_GAP_Y          0

/* 官方 BSP: BSP_LCD_SPI_CLK_HZ = 24 MHz（旧值 40MHz 高于官方，可能花屏） */
#define LCD_SPI_CLK_HZ     (24 * 1000 * 1000)

/* I2C 7bit 地址（官方 SensorLib: QMI8658_L_SLAVE_ADDRESS=0x6B / H=0x6A；
 * imu_qmi8658.c 会依次探测两个地址） */
#define ADDR_QMI8658       0x6B
#define ADDR_CST816D       0x15   /* 官方驱动命名 CST816S/CST816T，同系列同地址 */
#define ADDR_AXP2101       0x34
#define ADDR_PCF85063      0x51

/* ---- 行为参数（可调） ---- */
#define DOUBLE_TAP_MS      400    /* 亮屏时双击窗口：两次 tap 间隔 < 400ms 即息屏 */
#define UI_REFRESH_MS      100    /* 亮屏时 10Hz 重绘 */
#define HID_REPORT_MS      100    /* HID input report 10Hz */
#define ANGLE_HYST_DEG     8.0f   /* 象限边界迟滞：越过 45°+8° 才切换 */
#define QUAD_OFFSET_DEG    0.0f   /* 安装方向校准：显示器摆正时若屏上不是 Q0，填 90/180/270 */
#define STABLE_FRAMES      6      /* 连续 N 帧同象限才切换 */
#define EMA_ALPHA          0.12f  /* 加速度一阶低通 */
