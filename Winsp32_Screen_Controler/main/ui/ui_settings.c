/*
 * ui_settings.c — 设置页分发
 */
#include "ui_internal.h"

void ui_draw_back_button(void)
{
    /* 直接按 30x20 单元格绘制，保证符号本体尺寸与右侧 10px 间距精确一致 */
    ui_draw_text_cn(BACK_BTN_X, BACK_BTN_Y, "⫷", C_DIM, 1);
}

bool ui_hit_back_button(uint16_t x, uint16_t y)
{
    return ui_hit_box_margin(x, y, BACK_BTN_X, BACK_BTN_Y,
                             BACK_BTN_W, BACK_BTN_H, 6);
}

void ui_draw_settings(void)
{
    switch (ui_s_view) {
        case SETTINGS_NETWORK: ui_settings_network_draw(); break;
        case SETTINGS_UPDATE:  ui_settings_update_draw();  break;
        case SETTINGS_DISPLAY: ui_settings_display_draw(); break;
        case SETTINGS_SYSTEM:  ui_settings_system_draw();  break;
        case SETTINGS_MENU:
        default:               ui_settings_menu_draw();    break;
    }
}

bool ui_settings_on_tap(uint16_t x, uint16_t y)
{
    switch (ui_s_view) {
        case SETTINGS_MENU:    return ui_settings_menu_on_tap(x, y);
        case SETTINGS_NETWORK: return ui_settings_network_on_tap(x, y);
        case SETTINGS_UPDATE:  return ui_settings_update_on_tap(x, y);
        case SETTINGS_DISPLAY: return ui_settings_display_on_tap(x, y);
        case SETTINGS_SYSTEM:  return ui_settings_system_on_tap(x, y);
        default:               return false;
    }
}
