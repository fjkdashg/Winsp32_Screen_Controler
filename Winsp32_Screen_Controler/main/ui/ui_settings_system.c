/*
 * ui_settings_system.c — 设置页：系统（重启 / USB 固件写入模式）
 */
#include "ui_internal.h"
#include "ota_update.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"

#define BTN_REBOOT_Y  60
#define BTN_DL_Y      (BTN_REBOOT_Y + BTN_H + UI_BTN_GAP)

static void enter_download_mode(void)
{
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

void ui_settings_system_draw(void)
{
    char ver[32];
    ota_update_get_local_version(ver, sizeof(ver));
    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "系统", C_DIM, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);
    ui_draw_back_button();

    ui_draw_text_cn(UI_EDGE_MARGIN, 36, "固件版本", C_DIM, 1);
    ui_draw_text_cn(100, 36, ver, C_WHITE, 1);

    ui_draw_button(BTN_X, BTN_REBOOT_Y, BTN_W, BTN_H, "重启设备", C_WARN);
    ui_draw_button(BTN_X, BTN_DL_Y, BTN_W, BTN_H, "写入模式", C_DL);
}

bool ui_settings_system_on_tap(uint16_t x, uint16_t y)
{
    if (ui_hit_box(x, y, BTN_X, BTN_REBOOT_Y, BTN_W, BTN_H)) {
        esp_restart();
        return true;
    }
    if (ui_hit_box(x, y, BTN_X, BTN_DL_Y, BTN_W, BTN_H)) {
        enter_download_mode();
        return true;
    }
    if (ui_hit_back_button(x, y)) {
        ui_s_view = SETTINGS_MENU;
        return true;
    }
    return false;
}
