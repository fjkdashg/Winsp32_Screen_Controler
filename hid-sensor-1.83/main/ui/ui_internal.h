#pragma once

#include "ui.h"
#include "ui_font.h"
#include "board.h"

typedef enum {
    SETTINGS_MENU = 0,
    SETTINGS_NETWORK,
    SETTINGS_UPDATE,
    SETTINGS_DISPLAY,
    SETTINGS_SYSTEM,
} settings_view_t;

extern int            ui_s_page;
extern settings_view_t ui_s_view;
extern int            ui_s_menu_scroll;
extern int            ui_s_network_scroll;

/* 按钮最小间距规则：所有按钮组/工具栏统一使用。
 * 单列堆叠：步长 = BTN_H + UI_BTN_GAP；
 * 水平工具栏：右侧按钮 x = 左侧 x + 按钮宽 + UI_BTN_GAP；
 * 一屏放不下时不压缩间距，改为滚动/视口裁剪。 */
#define UI_BTN_GAP       20
#define BTN_X           20
#define BTN_W           200
#define BTN_H           44
/* 统一返回按钮：所有设置页右上角，仅为 30x20 的 ⫷ 符号，无文字标签。
 * 符号右边缘距屏幕右侧固定 BACK_BTN_RIGHT_MARGIN；点击区由命中函数外扩。 */
#define BACK_BTN_RIGHT_MARGIN 10
#define BACK_BTN_W           30
#define BACK_BTN_H           20
#define BACK_BTN_X           (LCD_W - BACK_BTN_RIGHT_MARGIN - BACK_BTN_W)
#define BACK_BTN_Y           6
#define MENU_VIEW_TOP    36
#define MENU_VIEW_BOTTOM 228
#define MENU_ITEM_STEP   (BTN_H + UI_BTN_GAP)

void ui_draw_page_clock(void);
void ui_draw_page_sensor(const imu_sample_t *s, bool hid_mounted, int secs_to_blank);
void ui_draw_page_2(void);

void ui_draw_settings(void);
void ui_draw_back_button(void);
bool ui_hit_back_button(uint16_t x, uint16_t y);
void ui_settings_menu_draw(void);
void ui_settings_network_draw(void);
void ui_settings_update_draw(void);
void ui_settings_display_draw(void);
void ui_settings_system_draw(void);

bool ui_settings_on_tap(uint16_t x, uint16_t y);
bool ui_settings_menu_on_tap(uint16_t x, uint16_t y);
bool ui_settings_network_on_tap(uint16_t x, uint16_t y);
bool ui_settings_update_on_tap(uint16_t x, uint16_t y);
bool ui_settings_display_on_tap(uint16_t x, uint16_t y);
bool ui_settings_system_on_tap(uint16_t x, uint16_t y);

bool ui_settings_menu_scroll_by(int dy);
void ui_settings_menu_clamp_scroll(void);

bool ui_settings_network_scroll_by(int dy);
void ui_settings_network_clamp_scroll(void);
