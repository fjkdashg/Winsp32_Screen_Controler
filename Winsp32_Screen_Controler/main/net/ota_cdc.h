/*
 * ota_cdc.h — CDC 串口固件刷写协议（PC 端"更新固件"使用）
 *
 * 在保留 Wi-Fi OTA 的基础上新增第三条更新通道：PC 通过 CDC 口把固件
 * 直接写入设备待用 OTA 分区，写完校验 SHA256 后重启生效。
 *
 * 协议（与 host/SensorAutoRotate 的"更新固件"一一对应）：
 *   命令阶段（行命令，与既有 CDC 命令共存）：
 *     FLASH <total_size>   进入刷写模式 -> 设备回 "READY"
 *   二进制阶段（进入刷写模式后所有字节走本协议，不再解析行命令）：
 *     帧格式: 0x01 | len_lo | len_hi | payload(len) | crc16_lo | crc16_hi
 *             len <= OTA_CDC_FRAME_MAX，crc16 为 CCITT(poly 0x1021, init 0xFFFF)
 *             对 payload 计算
 *     设备回: "OK <已写入总字节数>\n" 或 "ERR CRC\n"
 *   收满 total_size 后设备调用 esp_ota_end 校验镜像，回:
 *     "SHA <64位十六进制>\n"（对全部写入数据计算的 SHA256）
 *   PC 比对 SHA：
 *     相符发 "FLASHOK"   -> 设备置启动分区，回 "REBOOTING" 并重启
 *     不符发 "FLASHFAIL" -> 设备回 "CANCELLED" 并放弃本次刷写
 *   任意时刻 PC 可发 "FLASHABORT"（行命令仅在退出二进制模式后有效；
 *   二进制模式下用超时或异常兜底），设备回 "CANCELLED"
 *   二进制阶段 60s 无数据自动放弃，回 "TIMEOUT\n"
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTA_CDC_FRAME_MAX  2048u

/* 是否处于 CDC 刷写模式（此时 CDC 字节流归本模块，不再解析行命令） */
bool ota_cdc_active(void);

/* CDC 收到的原始字节流入口（rx 回调里调用，可批量）。
 * 仅在 ota_cdc_active() 为 true 时调用有效。 */
void ota_cdc_rx(const uint8_t *data, size_t len);

/* 行命令 "FLASH <size>"：尝试进入刷写模式（esp_ota_begin 在专用任务里做）。
 * 返回 true 表示命令已受理（结果通过 CDC 回 "READY" 或错误）；false = 参数非法。 */
bool ota_cdc_request(uint32_t total_size);

/* 行命令 "FLASHABORT"：请求放弃刷写（结果通过 CDC 回 "CANCELLED"） */
void ota_cdc_request_abort(void);

#ifdef __cplusplus
}
#endif
