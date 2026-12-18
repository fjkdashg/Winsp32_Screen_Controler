/*
 * ui_settings_menu.c — 设置主菜单（可滚动）
 */
#include "ui_internal.h"
#include "ota_update.h"

static const char *const MENU_LABELS[] = {
    "网络信息", "固件更新", "屏幕显示", "系统",
};
#define MENU_ITEM_COUNT  (sizeof(MENU_LABELS) / sizeof(MENU_LABELS[0]))

static int menu_max_scroll(void)
{
    int content = (int)MENU_ITEM_COUNT * MENU_ITEM_STEP;
    int view = MENU_VIEW_BOTTOM - MENU_VIEW_TOP;
    int m = content - view;
    return m > 0 ? m : 0;
}

static int menu_item_y(int i)
{
    return MENU_VIEW_TOP + i * MENU_ITEM_STEP - ui_s_menu_scroll;
}

void ui_settings_menu_clamp_scroll(void)
{
    int max = menu_max_scroll();
    if (ui_s_menu_scroll > max) ui_s_menu_scroll = max;
    if (ui_s_menu_scroll < 0) ui_s_menu_scroll = 0;
}

bool ui_settings_menu_scroll_by(int dy)
{
    int max = menu_max_scroll();
    int ns = ui_s_menu_scroll + dy;
    if (ns < 0) ns = 0;
    if (ns > max) ns = max;
    if (ns == ui_s_menu_scroll) {
        return false;
    }
    ui_s_menu_scroll = ns;
    return true;
}

void ui_settings_menu_draw(void)
{
    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "设置", C_DIM, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);
    ui_draw_back_button();

    for (size_t i = 0; i < MENU_ITEM_COUNT; i++) {
        int y = menu_item_y((int)i);
        if (y < MENU_VIEW_TOP || y + BTN_H > MENU_VIEW_BOTTOM) {
            continue;
        }
        ui_draw_button(BTN_X, y, BTN_W, BTN_H, MENU_LABELS[i], C_ACCENT);
    }
}

bool ui_settings_menu_on_tap(uint16_t x, uint16_t y)
{
    for (size_t i = 0; i < MENU_ITEM_COUNT; i++) {
        int by = menu_item_y((int)i);
        if (by < MENU_VIEW_TOP || by + BTN_H > MENU_VIEW_BOTTOM) {
            continue;
        }
        if (ui_hit_box(x, y, BTN_X, by, BTN_W, BTN_H)) {
            switch (i) {
                case 0:
                    ui_s_view = SETTINGS_NETWORK;
                    ui_s_network_scroll = 0;
                    break;
                case 1:
                    ui_s_view = SETTINGS_UPDATE;
                    ota_update_query_latest();
                    break;
                case 2: ui_s_view = SETTINGS_DISPLAY; break;
                case 3: ui_s_view = SETTINGS_SYSTEM; break;
            }
            return true;
        }
    }
    if (ui_hit_back_button(x, y)) {
        ui_s_page = 0;
        return true;
    }
    return false;
}
