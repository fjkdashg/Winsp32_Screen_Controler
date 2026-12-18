/*
 * ota_update.h — 通过 GitHub Releases 检查并下载 ESP32 固件
 */
#ifndef OTA_UPDATE_H
#define OTA_UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define OTA_GITHUB_OWNER "fjkdashg"
#define OTA_GITHUB_REPO  "Winsp32_Screen_Controler"
#define OTA_ASSET_NAME   "Winsp32_Screen_Controler.bin"

typedef enum {
    OTA_STATE_IDLE = 0,
    OTA_STATE_QUERYING,
    OTA_STATE_UP_TO_DATE,
    OTA_STATE_UPDATE_AVAILABLE,
    OTA_STATE_DOWNLOADING,
    OTA_STATE_DOWNLOADED,
    OTA_STATE_FAILED,
} ota_state_t;

esp_err_t ota_update_init(void);

/* CDC 手动命令场景（OTA / 'u'，由用户或 PC 显式发送）：检查并下载，
 * 成功后自动重启。系统不会以任何形式自动发起 OTA。 */
void ota_update_trigger_check(void);

/* UI 场景：仅查询版本，不下载 */
void ota_update_query_latest(void);

/* UI 场景：下载新固件但不自动重启，完成后等待 REBOOT 按钮 */
void ota_update_start_manual(void);

/* 下载完成后由 UI 主动调用，重启进入新固件 */
void ota_update_reboot(void);

bool ota_update_is_busy(void);
ota_state_t ota_update_get_state(void);
int ota_update_get_progress(void);
/* 下载已持续秒数（仅 OTA_STATE_DOWNLOADING 时有效，整秒递增；非下载态返回 0） */
int ota_update_get_elapsed_s(void);
void ota_update_get_status(char *buf, size_t len);
void ota_update_get_local_version(char *buf, size_t len);
bool ota_update_get_latest_version(char *buf, size_t len);

#endif /* OTA_UPDATE_H */
