#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "imu_qmi8658.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 整屏重绘一次：根据当前页面分发到首屏或设置页 */
void ui_draw(const imu_sample_t *s, bool hid_mounted, int secs_to_blank);

/* 触摸事件：滑动顺序 -1 → 0 → 1 → 2（首尾循环）；点按交给当前页面处理 */
void ui_on_swipe(bool left);
void ui_on_tap(uint16_t x, uint16_t y);

/* 设置菜单垂直滚动（触摸拖动驱动）：dy 为本次触摸增量像素，
 * 实际滚动后返回 true（需要重绘）。仅 -1 设置页的菜单视图响应。 */
bool ui_scroll_by(int dy);

/* 当前页：-1 = 设置页，0 = 首屏（时钟），1 = 传感器，2 = 占位页 */
int ui_page(void);

#ifdef __cplusplus
}
#endif
