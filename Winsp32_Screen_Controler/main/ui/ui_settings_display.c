/*
 * ui_settings_display.c — 设置页：屏幕显示
 */
#include "ui_internal.h"
#include "screen_timeout.h"

static const int BLANK_OPTIONS[] = { 30, 60, 120, 300, 600, 0 };
static const char *const BLANK_LABELS[] = {
    "30 秒", "60 秒", "120 秒", "300 秒", "600 秒", "常亮",
};
#define BLANK_OPT_COUNT  (sizeof(BLANK_OPTIONS) / sizeof(BLANK_OPTIONS[0]))
#define DISP_ROW_H       22
#define DISP_ROW_Y0      58

void ui_settings_display_draw(void)
{
    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "屏幕显示", C_DIM, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);
    ui_draw_back_button();

    ui_draw_text_cn(UI_EDGE_MARGIN, 36, "息屏超时", C_DIM, 1);
    int cur = screen_timeout_get_s();

    for (size_t i = 0; i < BLANK_OPT_COUNT; i++) {
        int y = DISP_ROW_Y0 + (int)i * DISP_ROW_H;
        bool selected = (BLANK_OPTIONS[i] == cur);
        ui_draw_text_cn(UI_EDGE_MARGIN, y, selected ? ">" : " ",
                        C_OK, 1);
        ui_draw_text_cn(UI_EDGE_MARGIN + 24, y, BLANK_LABELS[i],
                        selected ? C_OK : C_WHITE, 1);
    }
}

bool ui_settings_display_on_tap(uint16_t x, uint16_t y)
{
    for (size_t i = 0; i < BLANK_OPT_COUNT; i++) {
        int ry = DISP_ROW_Y0 + (int)i * DISP_ROW_H;
        if (ui_hit_box(x, y, 0, ry, LCD_W, DISP_ROW_H - 2)) {
            screen_timeout_set_s(BLANK_OPTIONS[i]);
            return true;
        }
    }
    if (ui_hit_back_button(x, y)) {
        ui_s_view = SETTINGS_MENU;
        return true;
    }
    return false;
}
