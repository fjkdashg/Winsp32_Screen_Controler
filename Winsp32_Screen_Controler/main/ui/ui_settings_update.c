/*
 * ui_settings_update.c — 设置页：固件更新（仅用户手动触发）
 */
#include "ui_internal.h"
#include "ota_update.h"
#include <stdio.h>

/* 返回按钮统一置于右上角；底部只保留当前状态的操作按钮 */
#define ACTION_BTN_Y  192

void ui_settings_update_draw(void)
{
    char local[32];
    char latest[32];
    char status[128];
    ota_state_t state = ota_update_get_state();

    ota_update_get_local_version(local, sizeof(local));
    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "固件更新", C_DIM, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);
    ui_draw_back_button();

    ui_draw_text_cn(UI_EDGE_MARGIN, 36, "当前版本", C_DIM, 1);
    ui_draw_text_cn(100, 36, local, C_WHITE, 1);

    ui_draw_text_cn(UI_EDGE_MARGIN, 58, "最新版本", C_DIM, 1);
    if (ota_update_get_latest_version(latest, sizeof(latest))) {
        ui_draw_text_cn(100, 58, latest, C_ACCENT, 1);
    } else {
        ui_draw_text_cn(100, 58, "--", C_WARN, 1);
    }

    ota_update_get_status(status, sizeof(status));
    ui_draw_wrapped_cn(UI_EDGE_MARGIN, 80, status,
                       LCD_W - UI_EDGE_MARGIN * 2, UI_BODY_H + 2,
                       state == OTA_STATE_FAILED ? C_WARN : C_WHITE);

    if (state == OTA_STATE_DOWNLOADING) {
        int pct = ota_update_get_progress();
        if (pct < 0) pct = 0;
        ui_draw_progress(BTN_X, 148, BTN_W, 12, pct);
        char time_buf[24];
        snprintf(time_buf, sizeof(time_buf), "用时 %d 秒",
                 ota_update_get_elapsed_s());
        int tw = ui_text_width_cn(time_buf, 1);
        ui_draw_text_cn(BTN_X + BTN_W - tw, 126, time_buf, C_DIM, 1);
    } else if (state == OTA_STATE_UPDATE_AVAILABLE) {
        ui_draw_button(BTN_X, ACTION_BTN_Y, BTN_W, BTN_H, "更新", C_WARN);
    } else if (state == OTA_STATE_DOWNLOADED) {
        ui_draw_button(BTN_X, ACTION_BTN_Y, BTN_W, BTN_H, "重启", C_OK);
    } else if (state == OTA_STATE_FAILED) {
        ui_draw_button(BTN_X, ACTION_BTN_Y, BTN_W, BTN_H, "重试", C_WARN);
    }
}

bool ui_settings_update_on_tap(uint16_t x, uint16_t y)
{
    ota_state_t state = ota_update_get_state();

    if (ui_hit_back_button(x, y)) {
        ui_s_view = SETTINGS_MENU;
        return true;
    }
    if (state != OTA_STATE_DOWNLOADING &&
        ui_hit_box(x, y, BTN_X, ACTION_BTN_Y, BTN_W, BTN_H)) {
        if (state == OTA_STATE_DOWNLOADED) {
            ota_update_reboot();
        } else {
            ota_update_start_manual();
        }
        return true;
    }
    return false;
}
