#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "imu_qmi8658.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 安装 TinyUSB 驱动（含 5 传感器 HID 描述符）。返回 true 表示驱动安装成功。 */
bool hid_sensor_init(void);

/* 主机是否已枚举本设备 */
bool hid_sensor_mounted(void);

/* 主循环每 10ms 调用一次：按 Report Interval 生成并轮转发送
 * 5 路 Input report（加速度计 / 陀螺仪 / 倾角计 / 设备方向 / 简易方向）。
 * 内部自行判断端点是否空闲，不阻塞。 */
void hid_sensor_pump(const imu_sample_t *sample);

#ifdef __cplusplus
}
#endif
