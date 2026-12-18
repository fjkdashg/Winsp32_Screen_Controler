#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PC_STATS_DISK_NAME_MAX 16

typedef struct {
    uint8_t cpu;        /* CPU 占用率 % */
    uint8_t mem;        /* 物理内存占用率 % */
    uint8_t gpu;        /* GPU 占用率 % */
    uint8_t vram;       /* 显存占用率 % */
    uint16_t net_rx;    /* 网卡接收速度，整数 MB/s */
    uint16_t net_tx;    /* 网卡发送速度，整数 MB/s */
    char    disk[PC_STATS_DISK_NAME_MAX];  /* Top1 磁盘盘符，如 "F" / "C:" */
    uint16_t disk_r;    /* 该磁盘读速，整数 MB/s */
    uint16_t disk_w;    /* 该磁盘写速，整数 MB/s */
    int64_t updated_us; /* 最近一次有效更新的 esp_timer 时间(us) */
} pc_stats_t;

/* 解析 CDC 行：SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw
 * 前 4 项为 0~100 的百分数；rx/tx/dr/dw 为 0~9999 的整数 MB/s。
 * 成功返回 true。 */
bool pc_stats_parse_line(const char *line);

/* 线程安全读取当前缓存；未收到过返回 false */
bool pc_stats_get(pc_stats_t *out);

/* 数据是否在有效窗口内（3 秒） */
bool pc_stats_fresh(void);
