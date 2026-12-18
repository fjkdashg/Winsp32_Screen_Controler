/*
 * wifi_manager.c — Wi-Fi STA 连接与凭据持久化
 *
 * 设计要点：
 *   1. 凭据只通过 CDC 口一次性下发（WIFI <ssid> <password>），保存在 NVS；
 *   2. 源码/公开 Release 固件均不包含 Wi-Fi 密码；
 *   3. 开机自动连接，断开后由后台任务重试；
 *   4. OTA 模块通过 wifi_manager_wait_connected() 等待网络就绪。
 */
#include "wifi_manager.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_system.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_RETRY_BIT     BIT1

#define NVS_NAMESPACE "sensorota"
#define NVS_KEY_SSID  "ssid"
#define NVS_KEY_PASS  "pass"

static const char *TAG = "wifi";

static EventGroupHandle_t s_wifi_events;
static esp_netif_t *s_sta_netif;
static bool s_has_credentials = false;
static bool s_started = false;
static char s_ssid[33];
static char s_password[65];

/* ---------------- NVS ---------------- */
static esp_err_t nvs_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erase, erasing...");
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    return err;
}

static void load_credentials(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no saved Wi-Fi credentials (send 'WIFI <ssid> <password>' over CDC)");
        return;
    }

    size_t ssid_len = sizeof(s_ssid);
    size_t pass_len = sizeof(s_password);
    esp_err_t e1 = nvs_get_str(h, NVS_KEY_SSID, s_ssid, &ssid_len);
    esp_err_t e2 = nvs_get_str(h, NVS_KEY_PASS, s_password, &pass_len);
    nvs_close(h);

    if (e1 == ESP_OK && e2 == ESP_OK && s_ssid[0] != '\0') {
        s_has_credentials = true;
        ESP_LOGI(TAG, "loaded Wi-Fi credentials for SSID '%s'", s_ssid);
    } else {
        ESP_LOGW(TAG, "saved Wi-Fi credentials incomplete");
    }
}

/* ---------------- Wi-Fi 事件 ---------------- */
static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *event_data)
{
    (void)arg;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_has_credentials) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *dis = (wifi_event_sta_disconnected_t *)event_data;
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        xEventGroupSetBits(s_wifi_events, WIFI_RETRY_BIT);
        ESP_LOGW(TAG, "disconnected (reason=%d), will retry", dis ? dis->reason : -1);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        xEventGroupClearBits(s_wifi_events, WIFI_RETRY_BIT);
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        /* 每次拿到 IP 都确保 SNTP 在运行（时钟页依赖 NTP 对时） */
        esp_netif_sntp_start();
    }
}

static void wifi_retry_task(void *arg)
{
    (void)arg;

    while (1) {
        EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_RETRY_BIT,
                                               pdFALSE, pdTRUE,
                                               pdMS_TO_TICKS(5000));
        if ((bits & WIFI_RETRY_BIT) && s_has_credentials &&
            !(bits & WIFI_CONNECTED_BIT)) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            xEventGroupClearBits(s_wifi_events, WIFI_RETRY_BIT);
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
                ESP_LOGW(TAG, "reconnect failed: %s", esp_err_to_name(err));
            }
        }
    }
}

/* ---------------- 公共接口 ---------------- */
esp_err_t wifi_manager_init(void)
{
    esp_err_t err = nvs_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs init failed: %s", esp_err_to_name(err));
        return err;
    }

    load_credentials();

    s_wifi_events = xEventGroupCreate();
    if (!s_wifi_events) {
        return ESP_ERR_NO_MEM;
    }

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        return err;
    }

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                        &wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                        &wifi_event_handler, NULL, NULL);

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }

    if (s_has_credentials) {
        wifi_config_t wc;
        memset(&wc, 0, sizeof(wc));
        strncpy((char *)wc.sta.ssid, s_ssid, sizeof(wc.sta.ssid) - 1);
        strncpy((char *)wc.sta.password, s_password, sizeof(wc.sta.password) - 1);
        /* 阈值取 WPA/WPA2 混合(4)：接受 ≥4 的所有模式（WPA2、WPA3、
         * WPA2/WPA3 混合）；原 WPA2_WPA3(7) 会拒绝只广播
         * WPA/WPA2 的路由器（authmode threshold failure）。 */
        wc.sta.threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK;
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "set wifi config failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        return err;
    }
    s_started = true;

    if (s_has_credentials) {
        esp_wifi_connect();
    }

    xTaskCreate(wifi_retry_task, "wifi_retry", 3072, NULL, 3, NULL);

    /* SNTP 对时（时钟页依赖）：时区 UTC+8，拿到 IP 后自动同步 */
    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        2, ESP_SNTP_SERVER_LIST("ntp.aliyun.com", "pool.ntp.org"));
    err = esp_netif_sntp_init(&sntp_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "sntp init failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "Wi-Fi manager ready (credentials=%s)", s_has_credentials ? "yes" : "no");
    return ESP_OK;
}

bool wifi_manager_save_credentials(const char *ssid, const char *password)
{
    if (!ssid || !password || ssid[0] == '\0' || password[0] == '\0') {
        return false;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return false;
    }
    err = nvs_set_str(h, NVS_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, NVS_KEY_PASS, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save credentials failed: %s", esp_err_to_name(err));
        return false;
    }

    strncpy(s_ssid, ssid, sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = '\0';
    strncpy(s_password, password, sizeof(s_password) - 1);
    s_password[sizeof(s_password) - 1] = '\0';
    s_has_credentials = true;

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    strncpy((char *)wc.sta.ssid, s_ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, s_password, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK;
    esp_wifi_set_config(WIFI_IF_STA, &wc);

    if (!s_started) {
        esp_wifi_start();
        s_started = true;
    }
    xEventGroupClearBits(s_wifi_events, WIFI_RETRY_BIT);
    esp_wifi_connect();

    ESP_LOGI(TAG, "Wi-Fi credentials saved for SSID '%s' (password hidden)", s_ssid);
    return true;
}

bool wifi_manager_is_connected(void)
{
    if (!s_wifi_events) {
        return false;
    }
    return (xEventGroupGetBits(s_wifi_events) & WIFI_CONNECTED_BIT) != 0;
}

bool wifi_manager_wait_connected(uint32_t timeout_ms)
{
    if (!s_wifi_events) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT,
                                           pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_CONNECTED_BIT) != 0;
}

void wifi_manager_get_status(char *buf, size_t len)
{
    esp_netif_ip_info_t ip_info;
    memset(&ip_info, 0, sizeof(ip_info));
    if (s_sta_netif) {
        esp_netif_get_ip_info(s_sta_netif, &ip_info);
    }
    snprintf(buf, len, "wifi=%s ssid='%s' ip=" IPSTR,
             wifi_manager_is_connected() ? "connected" : "disconnected",
             s_has_credentials ? s_ssid : "(none)",
             IP2STR(&ip_info.ip));
}

static void ip4_to_str(char *dst, size_t len, esp_ip4_addr_t addr)
{
    snprintf(dst, len, IPSTR, IP2STR(&addr));
}

void wifi_manager_get_netinfo(wifi_netinfo_t *out)
{
    memset(out, 0, sizeof(*out));
    out->has_credentials = s_has_credentials;
    strncpy(out->ssid, s_has_credentials ? s_ssid : "(none)",
            sizeof(out->ssid) - 1);

    esp_netif_ip_info_t ip_info;
    memset(&ip_info, 0, sizeof(ip_info));
    if (s_sta_netif) {
        esp_netif_get_ip_info(s_sta_netif, &ip_info);
    }
    ip4_to_str(out->ip, sizeof(out->ip), ip_info.ip);
    ip4_to_str(out->netmask, sizeof(out->netmask), ip_info.netmask);
    ip4_to_str(out->gw, sizeof(out->gw), ip_info.gw);

    /* DNS：主 DNS；DHCP 分配后由 netif 填充 */
    esp_netif_dns_info_t dns;
    memset(&dns, 0, sizeof(dns));
    if (s_sta_netif &&
        esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        ip4_to_str(out->dns, sizeof(out->dns), dns.ip.u_addr.ip4);
    } else {
        snprintf(out->dns, sizeof(out->dns), "0.0.0.0");
    }

    if (wifi_manager_is_connected()) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            out->rssi = ap.rssi;
            out->connected = true;
        }
    }
}

/* ---------------- 扫描附近 2.4G AP ---------------- */
#define WIFI_SCAN_MAX_AP 20

static int ap_rssi_cmp(const void *a, const void *b)
{
    const wifi_ap_record_t *pa = (const wifi_ap_record_t *)a;
    const wifi_ap_record_t *pb = (const wifi_ap_record_t *)b;
    return (int)pb->rssi - (int)pa->rssi;   /* 信号强的排前面 */
}

esp_err_t wifi_manager_scan(wifi_ap_cb_t cb, void *ctx)
{
    if (!cb || !s_started) {
        return ESP_ERR_INVALID_STATE;
    }

    wifi_scan_config_t scan_cfg;
    memset(&scan_cfg, 0, sizeof(scan_cfg));
    scan_cfg.ssid = NULL;
    scan_cfg.bssid = NULL;
    scan_cfg.channel = 0;          /* 扫全部信道（ESP32 仅 2.4G） */
    scan_cfg.show_hidden = false;
    scan_cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;

    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);  /* 阻塞直到完成 */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan start failed: %s", esp_err_to_name(err));
        cb(NULL, 0, 0, ctx);       /* 仍回传结束标记，便于主机收尾 */
        return err;
    }

    uint16_t count = 0;
    if (esp_wifi_scan_get_ap_num(&count) != ESP_OK) {
        count = 0;
    }
    if (count > WIFI_SCAN_MAX_AP) {
        count = WIFI_SCAN_MAX_AP;
    }

    wifi_ap_record_t *records = NULL;
    if (count > 0) {
        records = (wifi_ap_record_t *)calloc(count, sizeof(wifi_ap_record_t));
        if (records) {
            uint16_t got = count;
            if (esp_wifi_scan_get_ap_records(&got, records) != ESP_OK) {
                got = 0;
            }
            if (got > 1) {
                qsort(records, got, sizeof(wifi_ap_record_t), ap_rssi_cmp);
            }
            for (uint16_t i = 0; i < got; i++) {
                char ssid[33];
                memset(ssid, 0, sizeof(ssid));
                size_t slen = 0;
                while (slen < 32 && records[i].ssid[slen] != '\0') slen++;
                memcpy(ssid, records[i].ssid, slen);
                if (ssid[0] == '\0') continue;   /* 隐藏 SSID 跳过 */
                cb(ssid, (int)records[i].rssi, (int)records[i].primary, ctx);
            }
        } else {
            ESP_LOGW(TAG, "scan: out of memory for %u APs", (unsigned)count);
        }
    }
    free(records);

    cb(NULL, 0, 0, ctx);           /* 结束标记 */
    ESP_LOGI(TAG, "scan done: %u APs", (unsigned)count);
    return ESP_OK;
}
