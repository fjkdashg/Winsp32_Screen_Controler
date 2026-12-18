/*
 * ui_settings_network.c — 设置页：网络信息（可滚动）
 *
 * 布局：
 *   SSID：标题左对齐，值最多折 3 行左对齐；
 *   其他项目：标题左对齐一行，值右对齐另起一行；
 *   内容超出视口时上下滑动查看。
 */
#include "ui_internal.h"
#include "wifi_manager.h"
#include <stdio.h>
#include <string.h>

#define NET_VIEW_TOP        36
#define NET_VIEW_BOTTOM     228
#define NET_SSID_TITLE_Y    36
#define NET_SSID_VALUE_Y    56
#define NET_SSID_LINE_H     22
#define NET_ITEM_STEP       44
#define NET_ITEM_COUNT      6

static int net_value_w(void)
{
    return LCD_W - 2 * UI_EDGE_MARGIN;
}

static int ssid_line_count(const char *ssid, int max_w)
{
    int lines = 1;
    int w = 0;
    while (*ssid) {
        const uint8_t *u = (const uint8_t *)ssid;
        uint8_t c = *u;
        int n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        char tmp[5] = { 0 };
        for (int i = 0; i < n && u[i]; i++) tmp[i] = (char)u[i];
        int cw = ui_text_width_cn(tmp, 1);
        if (w + cw + 1 > max_w && w > 0) {
            lines++;
            w = 0;
        }
        w += cw + 1;
        ssid += n;
    }
    return lines;
}

static int net_item_y0(void)
{
    wifi_netinfo_t net;
    wifi_manager_get_netinfo(&net);
    return NET_SSID_VALUE_Y
         + ssid_line_count(net.ssid, net_value_w()) * NET_SSID_LINE_H + 8;
}

static bool net_line_visible(int y)
{
    return (y + UI_BODY_H > NET_VIEW_TOP) && (y < NET_VIEW_BOTTOM);
}

static int net_max_scroll(void)
{
    int bottom = net_item_y0()
               + (NET_ITEM_COUNT - 1) * NET_ITEM_STEP
               + UI_BODY_H + UI_BODY_H;
    int m = bottom - NET_VIEW_BOTTOM;
    return m > 0 ? m : 0;
}

void ui_settings_network_clamp_scroll(void)
{
    int max = net_max_scroll();
    if (ui_s_network_scroll > max) ui_s_network_scroll = max;
    if (ui_s_network_scroll < 0) ui_s_network_scroll = 0;
}

bool ui_settings_network_scroll_by(int dy)
{
    int max = net_max_scroll();
    int ns = ui_s_network_scroll + dy;
    if (ns < 0) ns = 0;
    if (ns > max) ns = max;
    if (ns == ui_s_network_scroll) {
        return false;
    }
    ui_s_network_scroll = ns;
    return true;
}

static void draw_text_right(int x_right, int y, const char *s, uint16_t color)
{
    int w = ui_text_width_cn(s, 1);
    ui_draw_text_cn(x_right - w, y, s, color, 1);
}

/* 按码点折行，行数不限、字符不丢，不使用省略号 */
static void draw_wrap_lines(int x, int y, const char *s, int max_w,
                            int line_h, uint16_t color)
{
    char line[256];
    size_t o = 0;
    int line_no = 0;
    const char *p = s;

    while (*p) {
        const uint8_t *u = (const uint8_t *)p;
        uint8_t c = *u;
        int n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;

        char tmp[5] = { 0 };
        for (int i = 0; i < n && u[i]; i++) tmp[i] = (char)u[i];

        char probe[256];
        memcpy(probe, line, o);
        memcpy(probe + o, tmp, n);
        probe[o + n] = '\0';

        if (ui_text_width_cn(probe, 1) > max_w && o > 0) {
            if (net_line_visible(y + line_no * line_h)) {
                ui_draw_text_cn(x, y + line_no * line_h, line, color, 1);
            }
            line_no++;
            o = 0;
            line[0] = '\0';
            continue;
        }
        if (o + n >= sizeof(line) - 1) {
            if (net_line_visible(y + line_no * line_h)) {
                ui_draw_text_cn(x, y + line_no * line_h, line, color, 1);
            }
            line_no++;
            o = 0;
            line[0] = '\0';
            continue;
        }
        memcpy(line + o, tmp, n);
        o += n;
        line[o] = '\0';
        p += n;
    }
    if (o > 0 && net_line_visible(y + line_no * line_h)) {
        ui_draw_text_cn(x, y + line_no * line_h, line, color, 1);
    }
}

void ui_settings_network_draw(void)
{
    wifi_netinfo_t net;
    wifi_manager_get_netinfo(&net);
    ui_settings_network_clamp_scroll();
    const int sy = ui_s_network_scroll;
    const int x_label = UI_EDGE_MARGIN;
    const int x_value = UI_EDGE_MARGIN;
    const int x_right = LCD_W - UI_EDGE_MARGIN;
    const int value_w = net_value_w();

    ui_clear_screen(C_BG);
    ui_draw_text_cn(UI_EDGE_MARGIN, 6, "网络信息", C_DIM, 1);
    ui_fill_rect(0, 28, LCD_W, 1, C_GRID);
    ui_draw_back_button();

    int y = NET_SSID_TITLE_Y - sy;
    if (net_line_visible(y)) {
        ui_draw_text_cn(x_label, y, "网络名称", C_DIM, 1);
    }
    draw_wrap_lines(x_value, NET_SSID_VALUE_Y - sy, net.ssid,
                    value_w, NET_SSID_LINE_H, C_WHITE);

    char rssi_buf[16];
    snprintf(rssi_buf, sizeof(rssi_buf), "%d dBm", net.rssi);
    static const char *const labels[NET_ITEM_COUNT] = {
        "状态", "IP 地址", "子网掩码", "网关", "DNS", "信号强度",
    };
    const char *values[NET_ITEM_COUNT] = {
        net.connected ? "已连接" : "未连接",
        net.ip, net.netmask, net.gw, net.dns, rssi_buf,
    };
    uint16_t colors[NET_ITEM_COUNT] = {
        net.connected ? C_OK : C_WARN,
        C_WHITE, C_WHITE, C_WHITE, C_WHITE,
        net.rssi >= -60 ? C_OK : C_WARN,
    };

    const int item_y0 = net_item_y0();
    for (int i = 0; i < NET_ITEM_COUNT; i++) {
        int ty = item_y0 + i * NET_ITEM_STEP - sy;
        int vy = ty + UI_BODY_H;
        if (net_line_visible(ty)) {
            ui_draw_text_cn(x_label, ty, labels[i], C_DIM, 1);
        }
        if (net_line_visible(vy)) {
            draw_text_right(x_right, vy, values[i], colors[i]);
        }
    }
}

bool ui_settings_network_on_tap(uint16_t x, uint16_t y)
{
    if (ui_hit_back_button(x, y)) {
        ui_s_view = SETTINGS_MENU;
        return true;
    }
    return false;
}
