#pragma once

#include <stdbool.h>
#include <stdint.h>

/* RGB565 配色 */
#define C_BG      0x0000
#define C_WHITE   0xFFFF
#define C_DIM     0x8410
#define C_ACCENT  0x07FF
#define C_OK      0x07E0
#define C_WARN    0xFD20
#define C_DL      0xFFE0
#define C_GRID    0x2124
#define C_CLOCK_BG  0x0000  /* #000000：时钟页背景 */
#define C_CLOCK_FG  0xF79E
#define C_CLOCK_MIN 0xD77E  /* #d6ecf0：分钟值 */

/* 字形高度：正文 20px，标题/按钮 2 倍 = 40px */
#define UI_BODY_H       20
#define UI_TITLE_H      40

/* 屏幕四角圆弧安全边距 */
#define UI_EDGE_MARGIN  12

void ui_fill_rect(int x, int y, int w, int h, uint16_t color);
void ui_clear_screen(uint16_t color);

int  ui_text_width_cn(const char *s, int scale);
int  ui_draw_text_cn(int x, int y, const char *s, uint16_t color, int scale);
void ui_draw_wrapped_cn(int x, int y, const char *s, int max_w,
                        int line_h, uint16_t color);
void ui_draw_button(int x, int y, int w, int h, const char *label, uint16_t color);
void ui_draw_progress(int x, int y, int w, int h, int percent);

bool ui_hit_box(uint16_t x, uint16_t y, int bx, int by, int w, int h);
bool ui_hit_box_margin(uint16_t x, uint16_t y, int bx, int by, int w, int h, int m);
