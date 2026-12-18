/*
 * ui_page_clock.c — 页面 0：SNTP 时钟（DS-DIGIT 七段数码管）
 */
#include "ui_internal.h"
#include <stdio.h>
#include <time.h>

/* 位序：bit0=a(顶) 1=b(右上) 2=c(右下) 3=d(底) 4=e(左下) 5=f(左上) 6=g(中) */
static void draw_7seg_digit(int x, int y, int h, char c, uint16_t color)
{
    int t = h / 7;
    if (t < 2) t = 2;
    int w = h * 55 / 100;
    int half = h / 2;
    int v_len = half - t;
    int gy = y + half - t / 2;
    int by = y + h - t;

    int bits;
    switch (c) {
        case '0': bits = 63;  break;
        case '1': bits = 6;   break;
        case '2': bits = 91;  break;
        case '3': bits = 79;  break;
        case '4': bits = 102; break;
        case '5': bits = 109; break;
        case '6': bits = 125; break;
        case '7': bits = 7;   break;
        case '8': bits = 127; break;
        case '9': bits = 111; break;
        case '-': bits = 64;  break;
        default:  bits = 0;   break;
    }

    if (bits & 1)  ui_fill_rect(x, y, w, t, color);
    if (bits & 2)  ui_fill_rect(x + w - t, y + t, t, v_len, color);
    if (bits & 4)  ui_fill_rect(x + w - t, y + half, t, v_len, color);
    if (bits & 8)  ui_fill_rect(x, by, w, t, color);
    if (bits & 16) ui_fill_rect(x, y + half, t, v_len, color);
    if (bits & 32) ui_fill_rect(x, y + t, t, v_len, color);
    if (bits & 64) ui_fill_rect(x, gy, w, t, color);
}

static void draw_7seg_pair(const char *s, int x, int y, int h, uint16_t color)
{
    int w = h * 55 / 100;
    int gap = h * 15 / 100;
    draw_7seg_digit(x, y, h, s[0], color);
    draw_7seg_digit(x + w + gap, y, h, s[1], color);
}

void ui_draw_page_clock(void)
{
    ui_clear_screen(C_CLOCK_BG);

    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    bool synced = (tm_now.tm_year + 1900) >= 2024;

    char hh[8];
    char mm[8];
    if (synced) {
        snprintf(hh, sizeof(hh), "%02d", tm_now.tm_hour);
        snprintf(mm, sizeof(mm), "%02d", tm_now.tm_min);
    } else {
        snprintf(hh, sizeof(hh), "--");
        snprintf(mm, sizeof(mm), "--");
    }

    draw_7seg_pair(hh, UI_EDGE_MARGIN, 12, 124, C_CLOCK_FG);
    draw_7seg_pair(mm, LCD_W * 30 / 100, LCD_H - 12 - 124, 124, C_CLOCK_MIN);
}
