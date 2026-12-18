/*
 * pc_stats.c — Windows 端每秒上报的本机硬件占用缓存
 *
 * CDC 行命令：SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw
 * cpu/mem/gpu/vram 为 0~100 的百分数；rx/tx/dr/dw 为 0~9999 的整数 MB/s。
 * 只在 CDC rx 回调里写、UI 主循环里读，用临界区保护一致快照。
 */
#include "pc_stats.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>

#define PC_STATS_FRESH_US 3000000LL   /* 3 秒没新数据即视为断流 */
#define PC_STATS_SPEED_MAX 9999u      /* 速度字段上限 MB/s */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pc_stats_t   s_stats;

static bool parse_uint(const char *s, uint32_t max, uint32_t *out)
{
    if (s == NULL || *s == '\0') {
        return false;
    }
    uint32_t v = 0;
    for (const char *p = s; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        v = v * 10u + (uint32_t)(*p - '0');
        if (v > max) {
            return false;
        }
    }
    *out = v;
    return true;
}

static bool valid_disk_name(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n >= PC_STATS_DISK_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') || c == ':' || c == '_' ||
                   c == '-' || c == '.' || c == '\\');
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool pc_stats_parse_line(const char *line)
{
    static const char prefix[] = "SYS ";
    if (line == NULL || strncmp(line, prefix, sizeof(prefix) - 1) != 0) {
        return false;
    }

    char buf[128];
    size_t len = strlen(line);
    if (len >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, line, len + 1);

    char *tok[9];
    int n = 0;
    char *p = buf + sizeof(prefix) - 1;
    tok[n++] = p;
    while (n < 9) {
        char *sep = strchr(p, ',');
        if (sep == NULL) {
            break;
        }
        *sep = '\0';
        p = sep + 1;
        tok[n++] = p;
    }
    if (n != 9) {
        return false;
    }

    /* cpu,mem,gpu,vram = tok[0..3] 百分数；rx,tx = tok[4],tok[5] 速度；
     * disk = tok[6] 名称；dr,dw = tok[7],tok[8] 速度 */
    uint32_t v[4];
    for (int i = 0; i < 4; i++) {
        if (!parse_uint(tok[i], 100u, &v[i])) {
            return false;
        }
    }
    uint32_t rx, tx, dr, dw;
    if (!parse_uint(tok[4], PC_STATS_SPEED_MAX, &rx) ||
        !parse_uint(tok[5], PC_STATS_SPEED_MAX, &tx) ||
        !valid_disk_name(tok[6]) ||
        !parse_uint(tok[7], PC_STATS_SPEED_MAX, &dr) ||
        !parse_uint(tok[8], PC_STATS_SPEED_MAX, &dw)) {
        return false;
    }

    pc_stats_t next;
    memset(&next, 0, sizeof(next));
    next.cpu   = (uint8_t)v[0];
    next.mem   = (uint8_t)v[1];
    next.gpu   = (uint8_t)v[2];
    next.vram  = (uint8_t)v[3];
    next.net_rx = (uint16_t)rx;
    next.net_tx = (uint16_t)tx;
    strncpy(next.disk, tok[6], sizeof(next.disk) - 1);
    next.disk_r = (uint16_t)dr;
    next.disk_w = (uint16_t)dw;
    next.updated_us = esp_timer_get_time();

    portENTER_CRITICAL(&s_mux);
    s_stats = next;
    portEXIT_CRITICAL(&s_mux);
    return true;
}

bool pc_stats_get(pc_stats_t *out)
{
    if (out == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_mux);
    return out->updated_us != 0;
}

bool pc_stats_fresh(void)
{
    int64_t t;
    portENTER_CRITICAL(&s_mux);
    t = s_stats.updated_us;
    portEXIT_CRITICAL(&s_mux);
    return t != 0 && (esp_timer_get_time() - t) < PC_STATS_FRESH_US;
}
