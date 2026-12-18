#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 探测并配置 AXP2101 各路 LDO。
 * 返回 true 表示芯片应答并已写入配置；false 表示总线上没有 0x34（此时按默认上电状态继续跑）。 */
bool board_power_init(void);

#ifdef __cplusplus
}
#endif
