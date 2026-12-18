/*
 * hid_report_variants.h — 自动生成，请勿手工编辑
 * 生成：python tools/gen_variants.py
 * 8 个可运行时切换的 HID 传感器描述符变体；CDC 口发送数字 0..7 切换并重启。
 */
#pragma once

#include <stdint.h>

#define HID_VARIANT_COUNT  8u
#define HID_MAX_REPORTS    5u

typedef enum {
    HID_SENSOR_NONE = 0,
    HID_SENSOR_ACCEL,    /* Motion: Accelerometer 3D         0x0073 */
    HID_SENSOR_GYRO,     /* Motion: Gyrometer 3D             0x0076 */
    HID_SENSOR_INCL,     /* Orientation: Inclinometer 3D     0x0086 */
    HID_SENSOR_DEVORI,   /* Orientation: Device Orientation  0x008A */
    HID_SENSOR_SIMPLE,   /* Orientation: Simple Orientation  0x008F */
} hid_sensor_type_t;

typedef struct {
    const char    *name;
    uint16_t       pid;
    uint8_t        arch;                    /* 0 = V2 嵌套集合, 1 = 独立 TLC */
    uint8_t        count;
    uint8_t        types[HID_MAX_REPORTS];
    uint8_t        feature_len[HID_MAX_REPORTS];
    uint8_t        input_len[HID_MAX_REPORTS];
    uint16_t       desc_len;
    const uint8_t *desc;
    const char    *serial;
} hid_variant_t;

extern const hid_variant_t hid_variants[HID_VARIANT_COUNT];

/* 上电默认变体：4 = TLC-AGID（3D 加速度计 + 3D 陀螺仪 + 3D 倾角计 +
 * 设备方向，4 个独立 TLC / ReportId 1..4）。2026-11-14 扫测 8 个变体后
 * 确认它是唯一同时满足「多传感器 + 全部 devnode OK + WinRT 4 对象 +
 * AutoRotation.SensorPresent=1」的配置。0x008F 简易方向会让类驱动 Code 10，
 * 已由 Windows 传感器框架从这 4 路原始传感器自行派生 SDO 设备，无需硬件提供。
 * RTC_NOINIT 断电即失效，因此默认值必须是交付配置，不能是调试用的 V0。 */
#define HID_DEFAULT_VARIANT  4u

/* 当前变体（RTC_NOINIT 保存，esp_restart 后仍有效；断电回到 HID_DEFAULT_VARIANT） */
int                    hid_variant_get(void);
/* selector 值组合模式：0..7 由 hid_sensor.c 的 s_vmodes[] 定义，上电固定为交付值 */
int                    hid_value_mode_get(void);
const hid_variant_t   *hid_variant_current(void);
/* 在 tinyusb_driver_install() 之前调用：把 PID / 序列号 / HID 报告长度
 * 打进设备描述符与配置描述符，使每个变体在 Windows 侧是全新 devnode。 */
void                   hid_variant_apply_usb(void);
/* 在 cdc_log_init() 之后调用：把 patch 结果打印到 CDC 日志
 * （apply_usb 早于日志钩子安装，它的日志会丢失）。 */
void                   hid_variant_dump(void);

/* 共有 Feature 位偏移（每个传感器的 Feature 报告布局一致） */
#define HID_F_CONN_BIT       0
#define HID_F_REPORTING_BIT  2
#define HID_F_POWER_BIT      4
#define HID_F_STATE_BIT      7
#define HID_F_INTERVAL_BIT  10
#define HID_F_SENSIT_BIT    38
#define HID_F_MAX_BIT       54
#define HID_F_MIN_BIT       70

/* 共有 Input 位偏移 */
#define HID_I_STATE_BIT      0
#define HID_I_EVENT_BIT      3
#define HID_I_DATA_BIT       6
#define HID_I_MOTION_BIT    54
#define HID_I_DIRECTION_BIT  6
