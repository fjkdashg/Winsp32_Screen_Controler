/*
 * ui_page_sensor.c — 页面 1：姿态传感器（10x20 ASCII / 20x20 CJK）
 */
#include "ui_internal.h"
#include <stdio.h>
/* newlib sys/types.h 的 BSD 兼容宏会污染 imu_sample_t.quad */
#undef quad

#define SENSOR_VAL_X      72
#define SENSOR_ROW_Y0     124
#define SENSOR_ROW_STEP   22
#define SENSOR_STATUS_Y   214
#define SENSOR_BLANK_Y    236
#define SENSOR_FOOTER_Y   258

static void draw_text_right(int x_right, int y, const char *s, uint16_t color)
{
    int w = ui_text_width_cn(s, 1);
    ui_draw_text_cn(x_right - w, y, s, color, 1);
}

static void draw_label_value(int y, const char *label, const char *value, uint16_t color)
{
    ui_draw_text_cn(UI_EDGE_MARGIN, y, label, C_DIM, 1);
    ui_draw_text_cn(SENSOR_VAL_X, y, value, color, 1);
}

static void draw_orientation_badge(int x, int y, int quad, uint16_t color)
{
    const int size = 54;
    ui_fill_rect(x, y, size, size, C_BG);

    int cx = x + size / 2;
    int cy = y + size / 2;
    int hw = size / 2 - 3;

    ui_fill_rect(cx - hw, cy - hw, 2 * hw, 2, color);
    ui_fill_rect(cx - hw, cy + hw - 2, 2 * hw, 2, color);
    ui_fill_rect(cx - hw, cy - hw, 2, 2 * hw, color);
    ui_fill_rect(cx + hw - 2, cy - hw, 2, 2 * hw, color);

    int len = hw - 6;
    switch (quad & 3) {
        case 0: ui_fill_rect(cx - len, cy + hw - 9, 2 * len, 5, C_ACCENT); break;
        case 1: ui_fill_rect(cx + hw - 9, cy - len, 5, 2 * len, C_ACCENT); break;
        case 2: ui_fill_rect(cx - len, cy - hw + 4, 2 * len, 5, C_ACCENT); break;
        case 3: ui_fill_rect(cx - hw + 4, cy - len, 5, 2 * len, C_ACCENT); break;
    }
}

void ui_draw_page_sensor(const imu_sample_t *s, bool hid_mounted, int secs_to_blank)
{
    ui_clear_screen(C_BG);
    const int right = LCD_W - UI_EDGE_MARGIN;
    int quad = s->quad & 3;
    int deg = quad * 90;
    char buf[32];

    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "姿态传感器", C_DIM, 1);
    draw_text_right(right, 6,
                    hid_mounted ? "USB 已连接" : "USB 未连接",
                    hid_mounted ? C_OK : C_WARN);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);

    ui_draw_text_cn(UI_EDGE_MARGIN, 32, "旋转", C_DIM, 1);
    snprintf(buf, sizeof(buf), "%d", deg);
    ui_draw_text_cn(UI_EDGE_MARGIN, 52, buf, C_WHITE, 2);
    draw_orientation_badge(LCD_W - 66, 34, quad, C_DIM);
    ui_draw_text_cn(UI_EDGE_MARGIN, 96,
                    (deg == 0 || deg == 180) ? "横屏" : "竖屏", C_ACCENT, 1);
    ui_fill_rect(0, 118, LCD_W, 1, C_GRID);

    snprintf(buf, sizeof(buf), "%+.1f", (double)s->roll);
    draw_label_value(SENSOR_ROW_Y0, "角度", buf, C_WHITE);
    snprintf(buf, sizeof(buf), "%+.2f", (double)s->ax);
    draw_label_value(SENSOR_ROW_Y0 + SENSOR_ROW_STEP, "X 轴", buf, C_DIM);
    snprintf(buf, sizeof(buf), "%+.2f", (double)s->ay);
    draw_label_value(SENSOR_ROW_Y0 + 2 * SENSOR_ROW_STEP, "Y 轴", buf, C_DIM);
    snprintf(buf, sizeof(buf), "%+.2f", (double)s->az);
    draw_label_value(SENSOR_ROW_Y0 + 3 * SENSOR_ROW_STEP, "Z 轴", buf, C_DIM);

    draw_label_value(SENSOR_STATUS_Y, "状态", s->stable ? "稳定" : "晃动",
                     s->stable ? C_OK : C_WARN);
    if (secs_to_blank < 0) {
        snprintf(buf, sizeof(buf), "常亮");
    } else {
        snprintf(buf, sizeof(buf), "%d 秒", secs_to_blank);
    }
    draw_label_value(SENSOR_BLANK_Y, "息屏", buf, C_WHITE);
    draw_text_right(right, SENSOR_BLANK_Y, "触摸唤醒", C_GRID);

    snprintf(buf, sizeof(buf), "Q%d · %d°", quad, deg);
    ui_draw_text_cn(UI_EDGE_MARGIN, SENSOR_FOOTER_Y, buf, C_GRID, 1);
    draw_text_right(right, SENSOR_FOOTER_Y, "左滑设置", C_GRID);
}
