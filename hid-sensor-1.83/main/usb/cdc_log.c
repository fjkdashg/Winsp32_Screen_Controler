/*
 * cdc_log.c — ESP-IDF 日志 → TinyUSB CDC-ACM 调试串口（第十版新增）
 *
 * 目的：TinyUSB 接管 USB 后原生 USB-Serial-JTAG（与 OTG 共用 PHY）不可用，
 * 用复合设备里的 CDC-ACM 承担调试串口。Windows 枚举出一个新 COM 口，
 * 打开它即可看到全部 ESP-IDF 日志——包括 Windows 传感器类驱动初始化时
 * 下发的 GET_REPORT / SET_REPORT 控制请求（hid_sensor.c 里已埋好日志点）。
 *
 * 机制：
 *   - esp_log_set_vprintf(cdc_vprintf)：所有日志先进 8KB RAM 环形缓冲，
 *     DTR 拉起时同时直接写 CDC；
 *   - 主机打开串口（DTR 0→1）时自动把整个环形缓冲倾倒一遍，
 *     保证「枚举→驱动失败」阶段发生在开串口之前的日志不丢失；
 *   - 环形缓冲用 portMUX 临界区保护（多任务并发写日志安全）。
 */
#include "cdc_log.h"
#include "wifi_manager.h"
#include "ota_update.h"
#include "ota_cdc.h"
#include "pc_stats.h"
#include "imu_qmi8658.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static const char *TAG = "cdclog";

#define LOG_RING_SIZE  8192
#define LOG_LINE_MAX   192

static char s_ring[LOG_RING_SIZE];
static volatile size_t s_head = 0;      /* 环形缓冲写指针（当前总量） */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_dtr = false;

/* ---------------- 环形缓冲 ---------------- */
static void ring_append(const char *s, size_t n)
{
    if (n > LOG_RING_SIZE) {
        s += n - LOG_RING_SIZE;
        n = LOG_RING_SIZE;
    }
    portENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        s_ring[s_head % LOG_RING_SIZE] = s[i];
        s_head++;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void cdc_out(const char *s, size_t n)
{
    if (!s_dtr || n == 0) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    size_t w = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0,
                                          (const uint8_t *)s, n);
    (void)w;
    tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
    portEXIT_CRITICAL(&s_mux);
}

/* ---------------- vprintf 钩子 ---------------- */
static int cdc_vprintf(const char *fmt, va_list ap)
{
    char buf[LOG_LINE_MAX];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n < 0) {
        return 0;
    }
    if ((size_t)n >= sizeof(buf)) {
        n = sizeof(buf) - 1;
    }
    ring_append(buf, (size_t)n);
    cdc_out(buf, (size_t)n);
    return n;
}

/* 原始写出：OTA-CDC 刷写协议应答用（完整一行单次写出） */
void cdc_log_write_raw(const char *data, size_t len)
{
    cdc_out(data, len);
}

/* ---------------- 历史倾倒 ---------------- */
static void dump_ring(void)
{
    static const char banner[] = "\r\n===== LOG HISTORY DUMP =====\r\n";
    cdc_out(banner, sizeof(banner) - 1);

    portENTER_CRITICAL(&s_mux);
    size_t total = s_head;
    size_t start = (total > LOG_RING_SIZE) ? (total - LOG_RING_SIZE) : 0;
    size_t len   = total - start;
    size_t tail  = start % LOG_RING_SIZE;
    portEXIT_CRITICAL(&s_mux);

    if (len == 0) {
        return;
    }
    if (tail + len <= LOG_RING_SIZE) {
        cdc_out(&s_ring[tail], len);
    } else {
        size_t first = LOG_RING_SIZE - tail;
        cdc_out(&s_ring[tail], first);
        cdc_out(&s_ring[0], len - first);
    }
}

/* ---------------- CDC 事件回调 ---------------- */
static void line_state_cb(int itf, cdcacm_event_t *event)
{
    (void)itf;
    bool dtr = event->line_state_changed_data.dtr;
    if (dtr && !s_dtr) {
        /* 主机刚刚打开串口：先倒历史，再进入实时流 */
        s_dtr = true;
        dump_ring();
    } else if (!dtr) {
        s_dtr = false;
    }
}

/* ---------------- CDC 行命令 ----------------
 *   WIFI <ssid> <password>   保存 Wi-Fi 凭据到 NVS 并连接（密码不回显）
 *   OTA                      手动检查 GitHub Releases 更新
 *   FLASH <size>             开始 CDC 串口固件写入
 *   FLASHABORT               中止 CDC 固件写入
 *   STATUS                   打印 Wi-Fi / OTA 状态
 *   VER                      打印固件版本
 *   HELP                     打印帮助
 *
 * 另外每秒接收一行 PC 硬件占用帧（静默处理，不打印）：
 *   SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw
 *   cpu/mem/gpu/vram 为百分数；rx/tx/dr/dw 为整数 MB/s；见 pc_stats.h。
 */
static char s_line[128];
static size_t s_line_len = 0;

/* ---------------- WiFi 扫描（SCAN 命令） ----------------
 * 扫描阻塞 1~3s，必须在独立任务执行，避免卡住 CDC 行接收任务。
 * 回传行协议（纯文本，便于主机按行解析）：
 *   AP <rssi> <channel> <ssid>\n   （信号强→弱排序）
 *   APEND\n                        （结束标记，ssid=NULL 时发出）
 */
static void scan_ap_emit(const char *ssid, int rssi, int channel, void *ctx)
{
    (void)ctx;
    char line[96];
    int n;
    if (ssid == NULL) {
        n = snprintf(line, sizeof(line), "APEND\n");
    } else {
        n = snprintf(line, sizeof(line), "AP %d %d %s\n", rssi, channel, ssid);
    }
    if (n > 0) {
        cdc_log_write_raw(line, (size_t)n);
    }
}

static void wifi_scan_task(void *arg)
{
    (void)arg;
    cdc_log_write_raw("SCANBEGIN\n", 10);
    wifi_manager_scan(scan_ap_emit, NULL);
    vTaskDelete(NULL);
}

static void print_help(void)
{
    ESP_LOGI(TAG, "  WIFI <ssid> <password>  save Wi-Fi credentials to NVS");
    ESP_LOGI(TAG, "  SCAN                    scan nearby 2.4G APs (AP/APEND lines)");
    ESP_LOGI(TAG, "  OTA                     check GitHub Releases manually");
    ESP_LOGI(TAG, "  FLASH <size>            start CDC firmware transfer");
    ESP_LOGI(TAG, "  FLASHABORT              abort CDC firmware transfer");
    ESP_LOGI(TAG, "  STATUS                  print Wi-Fi/OTA status");
    ESP_LOGI(TAG, "  VER                     print firmware version");
    ESP_LOGI(TAG, "  HELP                    print this list");
}

static void process_line(const char *line)
{
    /* PC 每秒上报的硬件占用帧：静默接收，不刷屏日志。
     * 同时应答当前方向：固件是屏幕旋转的唯一判定者，PC 只执行。
     * 应答式保证即使主动上报错过（PC 刚开串口），每秒也能校准一次。 */
    if (pc_stats_parse_line(line)) {
        char rotline[16];
        int rotlen = snprintf(rotline, sizeof(rotline), "ROT %d\n", imu_current_quad() & 3);
        if (rotlen > 0) cdc_log_write_raw(rotline, (size_t)rotlen);
        return;
    }

    if (strcmp(line, "SCAN") == 0) {
        xTaskCreate(wifi_scan_task, "wifi_scan", 4096, NULL, 3, NULL);
        return;
    }

    if (strncmp(line, "WIFI ", 5) == 0) {
        const char *ssid_start = line + 5;
        const char *sep = strchr(ssid_start, ' ');
        if (!sep) {
            ESP_LOGE(TAG, "usage: WIFI <ssid> <password>");
            return;
        }
        char ssid[33];
        char password[65];
        size_t ssid_len = (size_t)(sep - ssid_start);
        if (ssid_len >= sizeof(ssid)) {
            ssid_len = sizeof(ssid) - 1;
        }
        memcpy(ssid, ssid_start, ssid_len);
        ssid[ssid_len] = '\0';
        strncpy(password, sep + 1, sizeof(password) - 1);
        password[sizeof(password) - 1] = '\0';

        if (wifi_manager_save_credentials(ssid, password)) {
            ESP_LOGI(TAG, "Wi-Fi credentials saved for SSID '%s'", ssid);
        } else {
            ESP_LOGE(TAG, "failed to save Wi-Fi credentials");
        }
        return;
    }

    if (strncmp(line, "OTA", 3) == 0) {
        ota_update_trigger_check();
    } else if (strncmp(line, "FLASH ", 6) == 0) {
        /* OTA-CDC 刷写：FLASH <total_size>，详见 ota_cdc.h */
        ota_cdc_request((uint32_t)strtoul(line + 6, NULL, 10));
    } else if (strncmp(line, "FLASHABORT", 10) == 0) {
        ota_cdc_request_abort();
    } else if (strncmp(line, "STATUS", 6) == 0) {
        char wifi_status[128];
        char ota_status[128];
        wifi_manager_get_status(wifi_status, sizeof(wifi_status));
        ota_update_get_status(ota_status, sizeof(ota_status));
        ESP_LOGI(TAG, "%s", wifi_status);
        ESP_LOGI(TAG, "ota=%s", ota_status);
    } else if (strncmp(line, "VER", 3) == 0) {
        const esp_app_desc_t *desc = esp_app_get_description();
        ESP_LOGI(TAG, "firmware version: %s", desc ? desc->version : "unknown");
    } else if (strncmp(line, "HELP", 4) == 0) {
        print_help();
    } else if (line[0] != '\0') {
        ESP_LOGW(TAG, "unknown command: %s (send HELP for list)", line);
    }
}

static void rx_append(const uint8_t *buf, size_t n)
{
    /* CDC 刷写模式激活时，原始字节流全部归 ota_cdc（二进制帧不走行解析） */
    if (ota_cdc_active()) {
        ota_cdc_rx(buf, n);
        return;
    }

    for (size_t i = 0; i < n; i++) {
        char c = (char)buf[i];

        if (c == '\n' || c == '\r') {
            if (s_line_len > 0) {
                s_line[s_line_len] = '\0';
                process_line(s_line);
                s_line_len = 0;
            }
            continue;
        }

        if (s_line_len < sizeof(s_line) - 1) {
            s_line[s_line_len++] = c;
        }
    }
}

static void rx_cb(int itf, cdcacm_event_t *event)
{
    (void)event;
    uint8_t buf[128];
    for (;;) {
        size_t n = 0;
        if (tinyusb_cdcacm_read((tinyusb_cdcacm_itf_t)itf, buf, sizeof(buf), &n) != 0 || n == 0) {
            break;
        }
        rx_append(buf, n);
    }
}

/* ---------------- 对外初始化 ---------------- */
void cdc_log_init(void)
{
    const tinyusb_config_cdcacm_t acm_cfg = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = rx_cb,
        .callback_rx_wanted_char = NULL,
        .callback_line_state_changed = line_state_cb,
        .callback_line_coding_changed = NULL,
    };

    esp_err_t err = tinyusb_cdcacm_init(&acm_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_cdcacm_init failed: %s", esp_err_to_name(err));
        return;
    }

    esp_log_set_vprintf(cdc_vprintf);
    ESP_LOGI(TAG, "CDC debug log ready (open the COM port to get history)");
    ESP_LOGI(TAG, "Commands: send HELP for the current command list");
}

/* 注意：tud_mount_cb / tud_umount_cb 由 esp_tinyusb 组件的 tinyusb.c
 * 定义（非弱符号），应用层不可重复定义；枚举状态改由
 * hid_sensor.c 的请求日志 + 本文件的 DTR 事件间接观察。 */
