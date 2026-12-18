/*
 * screen_timeout.h — 屏幕息屏超时设置（NVS 持久化）
 *
 * 取值：30/60/120/300/600 秒；0 = 长亮（永不自动息屏）。
 * 双击息屏（页 0）不受影响，任何设置下都可用。
 */
#ifndef SCREEN_TIMEOUT_H
#define SCREEN_TIMEOUT_H

#include <stdint.h>

/* 从 NVS 读取设置（无记录时默认 30s）；app 启动时调用一次 */
void screen_timeout_init(void);

/* 当前设置的秒数；0 = 长亮 */
int screen_timeout_get_s(void);

/* 设置并写入 NVS；传入其它值按 30s 处理，0 表示长亮 */
void screen_timeout_set_s(int seconds);

/* 当前超时的微秒数（长亮返回 INT64_MAX），供主循环息屏判定 */
int64_t screen_timeout_get_us(void);

#endif /* SCREEN_TIMEOUT_H */
