/*
 * ui_font.c — UTF-8 中文点阵字体、绘制原语与按钮/进度条
 */
#include "ui_font.h"
#include "lcd_st7789.h"
#include "board.h"
#include "font_cn.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char    c;
    uint8_t col[5];
} glyph_t;

/* 未收录字符的 5x7 回退字形 */
static const glyph_t FONT[] = {
    { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00 } },
    { '.', { 0x00, 0x60, 0x60, 0x00, 0x00 } },
    { '-', { 0x08, 0x08, 0x08, 0x08, 0x08 } },
    { ':', { 0x00, 0x36, 0x36, 0x00, 0x00 } },
    { '/', { 0x20, 0x10, 0x08, 0x04, 0x02 } },
    { '+', { 0x08, 0x08, 0x3E, 0x08, 0x08 } },
    { '%', { 0x63, 0x13, 0x08, 0x64, 0x63 } },
    { '0', { 0x3E, 0x51, 0x49, 0x45, 0x3E } },
    { '1', { 0x00, 0x42, 0x7F, 0x40, 0x00 } },
    { '2', { 0x42, 0x61, 0x51, 0x49, 0x46 } },
    { '3', { 0x21, 0x41, 0x45, 0x4B, 0x31 } },
    { '4', { 0x18, 0x14, 0x12, 0x7F, 0x10 } },
    { '5', { 0x27, 0x45, 0x45, 0x45, 0x39 } },
    { '6', { 0x3C, 0x4A, 0x49, 0x49, 0x30 } },
    { '7', { 0x01, 0x71, 0x09, 0x05, 0x03 } },
    { '8', { 0x36, 0x49, 0x49, 0x49, 0x36 } },
    { '9', { 0x06, 0x49, 0x49, 0x29, 0x1E } },
    { 'A', { 0x7E, 0x11, 0x11, 0x11, 0x7E } },
    { 'B', { 0x7F, 0x49, 0x49, 0x49, 0x36 } },
    { 'C', { 0x3E, 0x41, 0x41, 0x41, 0x22 } },
    { 'D', { 0x7F, 0x41, 0x41, 0x22, 0x1C } },
    { 'E', { 0x7F, 0x49, 0x49, 0x49, 0x41 } },
    { 'F', { 0x7F, 0x09, 0x09, 0x09, 0x01 } },
    { 'G', { 0x3E, 0x41, 0x49, 0x49, 0x7A } },
    { 'H', { 0x7F, 0x08, 0x08, 0x08, 0x7F } },
    { 'I', { 0x00, 0x41, 0x7F, 0x41, 0x00 } },
    { 'J', { 0x20, 0x40, 0x41, 0x3F, 0x01 } },
    { 'K', { 0x7F, 0x08, 0x14, 0x22, 0x41 } },
    { 'L', { 0x7F, 0x40, 0x40, 0x40, 0x40 } },
    { 'M', { 0x7F, 0x02, 0x0C, 0x02, 0x7F } },
    { 'N', { 0x7F, 0x04, 0x08, 0x10, 0x7F } },
    { 'O', { 0x3E, 0x41, 0x41, 0x41, 0x3E } },
    { 'P', { 0x7F, 0x09, 0x09, 0x09, 0x06 } },
    { 'Q', { 0x3E, 0x41, 0x51, 0x21, 0x5E } },
    { 'R', { 0x7F, 0x09, 0x19, 0x29, 0x46 } },
    { 'S', { 0x46, 0x49, 0x49, 0x49, 0x31 } },
    { 'T', { 0x01, 0x01, 0x7F, 0x01, 0x01 } },
    { 'U', { 0x3F, 0x40, 0x40, 0x40, 0x3F } },
    { 'V', { 0x1F, 0x20, 0x40, 0x20, 0x1F } },
    { 'W', { 0x3F, 0x40, 0x38, 0x40, 0x3F } },
    { 'X', { 0x63, 0x14, 0x08, 0x14, 0x63 } },
    { 'Y', { 0x07, 0x08, 0x70, 0x08, 0x07 } },
    { 'Z', { 0x61, 0x51, 0x49, 0x45, 0x43 } },
};

static const uint8_t *find_glyph(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (size_t i = 0; i < sizeof(FONT) / sizeof(FONT[0]); i++) {
        if (FONT[i].c == c) return FONT[i].col;
    }
    return FONT[0].col;
}

void ui_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    uint16_t *fb = lcd_fb();
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        uint16_t *row = fb + (y + j) * LCD_W + x;
        for (int i = 0; i < w; i++) row[i] = color;
    }
}

void ui_clear_screen(uint16_t color)
{
    uint16_t *fb = lcd_fb();
    for (int i = 0; i < LCD_W * LCD_H; i++) fb[i] = color;
}

/* UTF-8 解码一个码点，*p 前进实际消耗的字节数 */
static uint32_t utf8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint8_t c = s[0];
    uint32_t cp = c;
    int len = 1;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; len = 4; }
    int consumed = 1;
    for (int i = 1; i < len && s[i]; i++) {
        cp = (cp << 6) | (uint32_t)(s[i] & 0x3Fu);
        consumed++;
    }
    *p += consumed;
    return cp;
}

/* 返回字形位图及其尺寸/行字节数，避免用宽度反推字体类型。 */
static const uint8_t *font_cn_glyph(uint32_t cp, int *w, int *h, int *bpr)
{
    if (cp >= FONT_CN_ASCII_FIRST && cp <= FONT_CN_ASCII_LAST) {
        *w = FONT_CN_ASCII_W;
        *h = FONT_CN_ASCII_H;
        *bpr = FONT_CN_ASCII_BPR;
        return &FONT_CN_ASCII[(cp - FONT_CN_ASCII_FIRST)
                              * FONT_CN_ASCII_H * FONT_CN_ASCII_BPR];
    }
    if (cp == FONT_CN_WIDE_CP) {
        *w = FONT_CN_WIDE_W;
        *h = FONT_CN_WIDE_H;
        *bpr = FONT_CN_WIDE_BPR;
        return FONT_CN_WIDE;
    }
    int lo = 0, hi = (int)FONT_CN_CJK_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (FONT_CN_CJK_ENTRIES[mid].cp == cp) {
            *w = FONT_CN_CJK_W;
            *h = FONT_CN_CJK_H;
            *bpr = FONT_CN_CJK_BPR;
            return &FONT_CN_CJK_DATA[FONT_CN_CJK_ENTRIES[mid].off];
        }
        if (FONT_CN_CJK_ENTRIES[mid].cp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static int font_cn_char_w(uint32_t cp)
{
    int w = 0, h = 0, bpr = 0;
    return font_cn_glyph(cp, &w, &h, &bpr) ? w : FONT_CN_CJK_W;
}

int ui_text_width_cn(const char *s, int scale)
{
    int w = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        w += (font_cn_char_w(cp) + 1) * scale;
    }
    return w > 0 ? w - scale : 0;
}

int ui_draw_text_cn(int x, int y, const char *s, uint16_t color, int scale)
{
    int cx = x;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        int w = 0, h = 0, bytes = 0;
        const uint8_t *g = font_cn_glyph(cp, &w, &h, &bytes);
        if (g) {
            for (int row = 0; row < h; row++) {
                for (int col = 0; col < w; col++) {
                    uint8_t bit = g[row * bytes + (col >> 3)] & (0x80u >> (col & 7));
                    if (bit) {
                        ui_fill_rect(cx + col * scale, y + row * scale,
                                     scale, scale, color);
                    }
                }
            }
            cx += (w + 1) * scale;
        } else {
            const uint8_t *lg = find_glyph((cp < 128) ? (char)cp : '?');
            for (int col = 0; col < 5; col++) {
                for (int row = 0; row < 7; row++) {
                    if (lg[col] & (1 << row)) {
                        ui_fill_rect(cx + col * 2, y + row * 2, 2, 2, color);
                    }
                }
            }
            cx += 12;
        }
    }
    return cx;
}

void ui_draw_wrapped_cn(int x, int y, const char *s, int max_w,
                        int line_h, uint16_t color)
{
    char line[128];
    while (*s) {
        int w = 0;
        const char *start = s;
        const char *cut = s;
        while (*s && *s != '\n') {
            const char *prev = s;
            uint32_t cp = utf8_next(&s);
            w += font_cn_char_w(cp) + 1;
            if (w > max_w) {
                s = prev;
                break;
            }
            cut = s;
        }
        size_t bytes = (size_t)(cut - start);
        if (bytes >= sizeof(line)) bytes = sizeof(line) - 1;
        memcpy(line, start, bytes);
        line[bytes] = '\0';
        ui_draw_text_cn(x, y, line, color, 1);
        y += line_h;
        if (*s == '\n') s++;
    }
}

static int text_height_cn(const char *s, int scale)
{
    int max_h = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        int w = 0, h = 0, bpr = 0;
        const uint8_t *g = font_cn_glyph(cp, &w, &h, &bpr);
        if (!g) h = FONT_CN_CJK_H;
        if (h > max_h) max_h = h;
    }
    return max_h * scale;
}

void ui_draw_button(int x, int y, int w, int h, const char *label, uint16_t color)
{
    ui_fill_rect(x, y, w, h, C_BG);
    ui_fill_rect(x, y, w, 2, color);
    ui_fill_rect(x, y + h - 2, w, 2, color);
    ui_fill_rect(x, y, 2, h, color);
    ui_fill_rect(x + w - 2, y, 2, h, color);

    /* 默认 2 倍字号；按钮过小时自动降为 1 倍，始终完整居中 */
    int scale = 2;
    int tw = ui_text_width_cn(label, scale);
    int th = text_height_cn(label, scale);
    if (tw > w - 4 || th > h - 4) {
        scale = 1;
        tw = ui_text_width_cn(label, scale);
        th = text_height_cn(label, scale);
    }

    int tx = x + (w - tw) / 2;
    int ty = y + (h - th) / 2;
    ui_draw_text_cn(tx, ty, label, color, scale);
}

void ui_draw_progress(int x, int y, int w, int h, int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    ui_fill_rect(x, y, w, h, C_GRID);
    int inner = w - 4;
    int filled = (inner * percent) / 100;
    if (filled > 0) {
        ui_fill_rect(x + 2, y + 2, filled, h - 4, C_OK);
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", percent);
    ui_draw_text_cn(x + 2, y - FONT_CN_CJK_H - 2, buf, C_WHITE, 1);
}

bool ui_hit_box(uint16_t x, uint16_t y, int bx, int by, int w, int h)
{
    return x >= bx && x < bx + w && y >= by && y < by + h;
}

bool ui_hit_box_margin(uint16_t x, uint16_t y, int bx, int by, int w, int h, int m)
{
    return ui_hit_box(x, y, bx - m, by - m, w + 2 * m, h + 2 * m);
}
