#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 SPI + ST7789 面板 + LEDC 背光 */
bool lcd_init(void);

/* 整屏帧缓冲（RGB565，行优先，位于 PSRAM） */
uint16_t *lcd_fb(void);

/* 把帧缓冲送到屏上 */
void lcd_flush(void);

/* 背光 0..100（0 = 完全熄灭，用于息屏） */
void lcd_backlight(uint8_t percent);

#ifdef __cplusplus
}
#endif
