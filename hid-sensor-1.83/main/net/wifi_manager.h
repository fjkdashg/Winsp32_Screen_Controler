/*
 * wifi_manager.h — Wi-Fi STA 连接与 NVS 凭据管理
 *
 * 凭据不写入源码/固件常量区，首次通过 CDC 口下发：
 *   WIFI <ssid> <password>
 * 之后保存在 NVS 命名空间 sensorota，开机自动连接。
 */
#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t wifi_manager_init(void);
bool wifi_manager_save_credentials(const char *ssid, const char *password);
bool wifi_manager_is_connected(void);
bool wifi_manager_wait_connected(uint32_t timeout_ms);
void wifi_manager_get_status(char *buf, size_t len);

/* NETWORK INFO 页用的逐字段网络信息 */
typedef struct {
    bool connected;
    bool has_credentials;
    char ssid[33];        /* 无凭据时 "(none)"，未连接时保留最后 SSID */
    char ip[16];          /* 无连接时 "0.0.0.0" */
    char netmask[16];
    char gw[16];
    char dns[16];
    int  rssi;            /* dBm，未连接时 0 */
} wifi_netinfo_t;

void wifi_manager_get_netinfo(wifi_netinfo_t *out);

/* 扫描附近 AP（ESP32 只支持 2.4G，天然过滤 5G）。
 * 每个 AP 回调一次 (ssid, rssi, channel)，全部结束后以 ssid=NULL 回调一次。
 * 注意：scan 为阻塞操作（约 1~3 秒），调用方应放在独立任务中执行。 */
typedef void (*wifi_ap_cb_t)(const char *ssid, int rssi, int channel, void *ctx);
esp_err_t wifi_manager_scan(wifi_ap_cb_t cb, void *ctx);

#endif /* WIFI_MANAGER_H */
