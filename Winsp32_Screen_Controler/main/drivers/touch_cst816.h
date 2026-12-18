#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool    pressed;
    uint16_t x;
    uint16_t y;
} touch_point_t;

bool touch_init(void);

/* 轮询 CST816D（地址 0x15）：0x02 = 手指数，0x03..0x06 = X/Y。
 * 返回 true 表示此刻有手指按下。 */
bool touch_poll(touch_point_t *out);

#ifdef __cplusplus
}
#endif
