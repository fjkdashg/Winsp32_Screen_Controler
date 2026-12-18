/*
 * ui.c — UI 页面状态、分发与触摸导航
 */
#include "ui_internal.h"
#include "lcd_st7789.h"

int            ui_s_page          = 0;
settings_view_t ui_s_view          = SETTINGS_MENU;
int            ui_s_menu_scroll   = 0;
int            ui_s_network_scroll = 0;

/* 滑动顺序：-1 设置 → 0 时钟 → 1 传感器 → 2 占位页，首尾循环 */
static const int PAGE_ORDER[] = {-1, 0, 1, 2};
#define PAGE_COUNT ((int)(sizeof(PAGE_ORDER) / sizeof(PAGE_ORDER[0])))

static int page_index(int page)
{
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (PAGE_ORDER[i] == page) {
            return i;
        }
    }
    return 1;   /* 未知页回退到默认 0 页 */
}

static void enter_page(int page)
{
    ui_s_page = page;
    if (page == -1) {
        ui_s_view = SETTINGS_MENU;
        ui_settings_menu_clamp_scroll();
    }
}

void ui_draw(const imu_sample_t *s, bool hid_mounted, int secs_to_blank)
{
    switch (ui_s_page) {
        case 0: ui_draw_page_clock();                          break;
        case 1: ui_draw_page_sensor(s, hid_mounted, secs_to_blank); break;
        case 2: ui_draw_page_2();                              break;
        default: ui_draw_settings();                           break;
    }
    lcd_flush();
}

void ui_on_swipe(bool left)
{
    int idx = page_index(ui_s_page);
    int next = (idx + (left ? 1 : -1) + PAGE_COUNT) % PAGE_COUNT;
    enter_page(PAGE_ORDER[next]);
}

void ui_on_tap(uint16_t x, uint16_t y)
{
    if (ui_s_page != -1) {
        return;
    }
    ui_settings_on_tap(x, y);
}

bool ui_scroll_by(int dy)
{
    if (ui_s_page != -1) {
        return false;
    }
    if (ui_s_view == SETTINGS_MENU) {
        return ui_settings_menu_scroll_by(dy);
    }
    if (ui_s_view == SETTINGS_NETWORK) {
        return ui_settings_network_scroll_by(dy);
    }
    return false;
}

int ui_page(void)
{
    return ui_s_page;
}
