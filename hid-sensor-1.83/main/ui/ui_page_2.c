/*
 * ui_page_2.c — 页面 2：Windows 本机硬件占用（PC 每秒经 CDC 上报）
 */
#include "ui_internal.h"
#include "pc_stats.h"
#include <stdio.h>
#include <string.h>

#define PC_LABEL_X  12
#define PC_BAR_X    96
#define PC_BAR_W    78
#define PC_VAL_X    180
#define PC_WIDE_X   60      /* 网速/磁盘长文本起点：紧跟 2 字标签，避免出屏 */
#define PC_ROW_H    34
#define PC_ROW_Y0   40

static void draw_pct_row(int y, const char *label, int pct, bool valid)
{
    ui_draw_text_cn(PC_LABEL_X, y, label, C_DIM, 1);
    ui_fill_rect(PC_BAR_X, y + 3, PC_BAR_W, 16, C_GRID);
    if (valid && pct > 0) {
        int w = (PC_BAR_W * pct) / 100;
        ui_fill_rect(PC_BAR_X, y + 3, w, 16, pct >= 80 ? C_WARN : C_ACCENT);
    }
    char buf[12];
    if (valid) {
        snprintf(buf, sizeof(buf), "%d%%", pct);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    ui_draw_text_cn(PC_VAL_X, y, buf, valid ? C_WHITE : C_DIM, 1);
}

void ui_draw_page_2(void)
{
    pc_stats_t s;
    bool has_data = pc_stats_get(&s);
    bool fresh = pc_stats_fresh();
    if (!has_data) {
        memset(&s, 0, sizeof(s));
    }

    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "PC 状态", C_DIM, 1);
    ui_draw_text_cn(PC_VAL_X, 6, fresh ? "LIVE" : "WAIT", fresh ? C_OK : C_WARN, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);

    draw_pct_row(PC_ROW_Y0 + 0 * PC_ROW_H, "CPU",  s.cpu,  has_data);
    draw_pct_row(PC_ROW_Y0 + 1 * PC_ROW_H, "内存", s.mem,  has_data);
    draw_pct_row(PC_ROW_Y0 + 2 * PC_ROW_H, "GPU",  s.gpu,  has_data);
    draw_pct_row(PC_ROW_Y0 + 3 * PC_ROW_H, "显存", s.vram, has_data);

    char buf[40];
    /* 网速：R=接收 W=发送，整数 MB/s；最坏 "R9999 W9999" 11 字符约 121px，x=60 起不越界 */
    ui_draw_text_cn(PC_LABEL_X, PC_ROW_Y0 + 4 * PC_ROW_H, "网速", C_DIM, 1);
    if (has_data) {
        snprintf(buf, sizeof(buf), "R%u W%u", s.net_rx, s.net_tx);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    ui_draw_text_cn(PC_WIDE_X, PC_ROW_Y0 + 4 * PC_ROW_H, buf, C_WHITE, 1);

    /* 磁盘：盘符截 2 字符（如 "F" / "C:"），R=读速 W=写速，整数 MB/s；
     * 最坏 "C: R9999 W9999" 14 字符约 154px，x=60 起不越界 */
    ui_draw_text_cn(PC_LABEL_X, PC_ROW_Y0 + 5 * PC_ROW_H, "磁盘", C_DIM, 1);
    if (has_data) {
        snprintf(buf, sizeof(buf), "%.2s R%u W%u", s.disk, s.disk_r, s.disk_w);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    ui_draw_text_cn(PC_WIDE_X, PC_ROW_Y0 + 5 * PC_ROW_H, buf, C_WHITE, 1);
}
