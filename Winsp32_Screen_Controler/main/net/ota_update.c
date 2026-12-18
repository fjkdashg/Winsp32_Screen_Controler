/*
 * ota_update.c — 从 GitHub Releases 检查并应用 ESP32 固件更新
 *
 * 流程：
 *   1. 等待 Wi-Fi 连接；
 *   2. GET https://api.github.com/repos/<owner>/<repo>/releases/latest；
 *   3. 解析 tag_name，与 esp_app_get_description()->version 比较；
 *   4. 若有新版本，找到名为 OTA_ASSET_NAME 的 release asset；
 *   5. esp_https_ota() 下载并写入另一个 app 分区，成功后重启。
 *
 * 证书校验使用 mbedTLS certificate bundle，不放宽 TLS 校验。
 */
#include "ota_update.h"
#include "wifi_manager.h"
#include "ota_cdc.h"

#include "esp_app_desc.h"
#include "esp_https_ota.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define OTA_API_URL  "https://api.github.com/repos/" OTA_GITHUB_OWNER "/" OTA_GITHUB_REPO "/releases/latest"
#define OTA_UA       "display-auto-rotate-esp32/1.0"
#define OTA_BUF_SIZE 32768

static const char *TAG = "ota";

static volatile bool s_busy = false;
static volatile bool s_auto_reboot = false;
static volatile ota_state_t s_state = OTA_STATE_IDLE;
static volatile int s_progress = -1;
static volatile int s_download_bytes = 0;
static volatile int s_total_bytes = 0;
static volatile int64_t s_download_start_us = 0;   /* 下载起始时间戳 */
static char s_status[128] = "待机";
static char s_latest_tag[32] = "";
static char s_http_buf[OTA_BUF_SIZE];

typedef struct {
    int major;
    int minor;
    int patch;
} ota_version_t;

typedef struct {
    char tag[32];
    char url[512];
} release_info_t;

/* ---------------- 小工具 ---------------- */
static void set_status(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_status, sizeof(s_status), fmt, ap);
    va_end(ap);
}

static int parse_number(const char **p)
{
    int n = 0;
    while (**p >= '0' && **p <= '9') {
        n = n * 10 + (**p - '0');
        (*p)++;
    }
    return n;
}

static ota_version_t parse_version(const char *s)
{
    ota_version_t v = { 0, 0, 0 };
    if (!s) {
        return v;
    }

    while (*s && !(*s >= '0' && *s <= '9')) {
        s++;
    }
    v.major = parse_number(&s);
    if (*s == '.') {
        s++;
        v.minor = parse_number(&s);
    }
    if (*s == '.') {
        s++;
        v.patch = parse_number(&s);
    }
    return v;
}

static int version_compare(ota_version_t a, ota_version_t b)
{
    if (a.major != b.major) {
        return a.major > b.major ? 1 : -1;
    }
    if (a.minor != b.minor) {
        return a.minor > b.minor ? 1 : -1;
    }
    if (a.patch != b.patch) {
        return a.patch > b.patch ? 1 : -1;
    }
    return 0;
}

static const char *current_version(void)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    return (desc && desc->version[0]) ? desc->version : "0.0.0";
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    (void)evt;
    return ESP_OK;
}

/* 固件下载事件：累计字节数，供设置页显示进度条 */
static esp_err_t ota_http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "Content-Length") == 0) {
            s_total_bytes = atoi(evt->header_value);
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        s_download_bytes += evt->data_len;
        if (s_total_bytes > 0) {
            int pct = (s_download_bytes * 100) / s_total_bytes;
            if (pct > 100) pct = 100;
            s_progress = pct;
        }
    }
    return ESP_OK;
}

/* ---------------- 轻量 JSON 字符串提取（避免额外组件依赖） ---------------- */
static const char *skip_json_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    return p;
}

static const char *find_json_key(const char *json, const char *key)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    return strstr(json, needle);
}

static bool json_get_string(const char *json, const char *key,
                            char *out, size_t out_len)
{
    if (out_len == 0) {
        return false;
    }
    const char *p = find_json_key(json, key);
    if (!p) {
        return false;
    }
    p = strchr(p, ':');
    if (!p) {
        return false;
    }
    p = skip_json_ws(p + 1);
    if (*p != '"') {
        return false;
    }
    p++;

    size_t n = 0;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            switch (*p) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                default:  c = *p; break;
            }
        }
        if (n + 1 < out_len) {
            out[n++] = c;
        }
        p++;
    }
    out[n] = '\0';
    return true;
}

static const char *matching_json_brace(const char *p)
{
    int depth = 0;
    bool in_string = false;
    bool escaped = false;

    for (; *p; p++) {
        char c = *p;
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) {
                return p;
            }
        }
    }
    return NULL;
}

static bool find_asset_url(const char *json, char *url, size_t url_len)
{
    const char *p = find_json_key(json, "assets");
    if (!p) {
        return false;
    }
    p = strchr(p, '[');
    if (!p) {
        return false;
    }

    char obj[2048];
    while ((p = strchr(p, '{')) != NULL) {
        const char *end = matching_json_brace(p);
        if (!end) {
            return false;
        }
        size_t obj_len = (size_t)(end - p + 1);
        if (obj_len >= sizeof(obj)) {
            obj_len = sizeof(obj) - 1;
        }
        memcpy(obj, p, obj_len);
        obj[obj_len] = '\0';

        char name[128];
        if (json_get_string(obj, "name", name, sizeof(name)) &&
            strcmp(name, OTA_ASSET_NAME) == 0) {
            return json_get_string(obj, "browser_download_url", url, url_len);
        }
        p = end + 1;
        if (*p == ']') {
            break;
        }
    }
    return false;
}

/* ---------------- GitHub Releases 查询 ---------------- */
static bool fetch_latest_release(release_info_t *out)
{
    esp_http_client_config_t config = {
        .url = OTA_API_URL,
        .event_handler = http_event_handler,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = OTA_UA,
        .timeout_ms = 10000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return false;
    }

    esp_http_client_set_header(client, "Accept", "application/vnd.github+json");
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GitHub API open failed: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return false;
    }

    int content_len = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGE(TAG, "GitHub API HTTP %d (len=%d)", status, content_len);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return false;
    }

    int read_len = esp_http_client_read_response(client, s_http_buf, sizeof(s_http_buf) - 1);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (read_len <= 0) {
        ESP_LOGE(TAG, "GitHub API empty response (%d)", read_len);
        return false;
    }
    s_http_buf[read_len] = '\0';

    if (!json_get_string(s_http_buf, "tag_name", out->tag, sizeof(out->tag))) {
        ESP_LOGE(TAG, "release has no tag_name");
        return false;
    }

    if (!find_asset_url(s_http_buf, out->url, sizeof(out->url))) {
        ESP_LOGE(TAG, "release %s has no asset named '%s'", out->tag, OTA_ASSET_NAME);
        return false;
    }

    ESP_LOGI(TAG, "latest release: %s", out->tag);
    return true;
}

/* GET 一个 URL 的文本响应（复用 8KB 全局缓冲，调用处串行使用） */
static bool http_get_text(const char *url)
{
    esp_http_client_config_t config = {
        .url = url,
        .event_handler = http_event_handler,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = OTA_UA,
        .timeout_ms = 10000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return false;
    }
    esp_http_client_set_header(client, "Accept", "application/vnd.github+json");
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GitHub API open failed: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return false;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGE(TAG, "GitHub API HTTP %d (%s)", status, url);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return false;
    }
    int read_len = esp_http_client_read_response(client, s_http_buf, sizeof(s_http_buf) - 1);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (read_len <= 0) {
        ESP_LOGE(TAG, "GitHub API empty response (%d)", read_len);
        return false;
    }
    s_http_buf[read_len] = '\0';
    return true;
}

/* 解析 tag -> commit SHA。轻量 tag 一步可得；附注 tag 需再解一层。
 * 得到不可变的 commit SHA 后，CDN 回退 URL 用 @<sha>，永不踩 tag 缓存。 */
static bool fetch_tag_commit_sha(const char *tag, char *sha, size_t sha_len)
{
    char url[192];
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/%s/git/ref/tags/%s",
             OTA_GITHUB_OWNER, OTA_GITHUB_REPO, tag);
    if (!http_get_text(url)) {
        return false;
    }
    const char *obj = strstr(s_http_buf, "\"object\"");
    if (!obj) {
        return false;
    }
    char type[16];
    if (!json_get_string(obj, "type", type, sizeof(type)) ||
        !json_get_string(obj, "sha", sha, sha_len)) {
        return false;
    }
    if (strcmp(type, "tag") == 0) {
        /* 附注 tag：object.sha 是 tag 对象，再解一层拿 commit SHA */
        snprintf(url, sizeof(url), "https://api.github.com/repos/%s/%s/git/tags/%s",
                 OTA_GITHUB_OWNER, OTA_GITHUB_REPO, sha);
        if (!http_get_text(url)) {
            return false;
        }
        const char *obj2 = strstr(s_http_buf, "\"object\"");
        if (!obj2 || !json_get_string(obj2, "sha", sha, sha_len)) {
            return false;
        }
    }
    ESP_LOGI(TAG, "tag %s -> commit %.12s", tag, sha);
    return true;
}

/* ---------------- OTA 任务 ---------------- */
static void ota_task(void *arg)
{
    (void)arg;
    bool auto_reboot = s_auto_reboot;

    s_state = OTA_STATE_QUERYING;
    s_progress = 0;
    s_download_bytes = 0;
    s_total_bytes = 0;

    set_status("等待网络连接…");
    if (!wifi_manager_wait_connected(30000)) {
        ESP_LOGW(TAG, "Wi-Fi not connected, skip OTA check");
        s_state = OTA_STATE_FAILED;
        set_status("未连接网络");
        goto done;
    }

    release_info_t info;
    memset(&info, 0, sizeof(info));
    set_status("正在检查更新…");
    if (!fetch_latest_release(&info)) {
        s_state = OTA_STATE_FAILED;
        set_status("检查失败");
        goto done;
    }
    strncpy(s_latest_tag, info.tag, sizeof(s_latest_tag) - 1);
    s_latest_tag[sizeof(s_latest_tag) - 1] = '\0';

    const char *cur = current_version();
    ota_version_t remote = parse_version(info.tag);
    ota_version_t now = parse_version(cur);
    ESP_LOGI(TAG, "current=%s remote=%s", cur, info.tag);

    if (version_compare(remote, now) <= 0) {
        ESP_LOGI(TAG, "firmware is up to date");
        s_state = OTA_STATE_UP_TO_DATE;
        set_status("已是最新(%s)", cur);
        goto done;
    }

    s_state = OTA_STATE_DOWNLOADING;
    s_progress = 0;
    s_download_start_us = esp_timer_get_time();
    set_status("正在下载 %s", info.tag);

    /* 下载源回退：github.com 直连在部分地区不可达（TLS 连接超时），退回
     * jsDelivr CDN 的仓库文件。URL 用 tag 对应的 commit SHA（不可变，
     * 不受 jsDelivr tag 路径 12h 缓存影响）；SHA 解析失败则退回 tag 路径。 */
    char commit_sha[48] = "";
    if (!fetch_tag_commit_sha(info.tag, commit_sha, sizeof(commit_sha))) {
        ESP_LOGW(TAG, "cannot resolve commit sha, cdn url falls back to tag path");
    }
    char jsdelivr_url[512];
    snprintf(jsdelivr_url, sizeof(jsdelivr_url),
             "https://cdn.jsdelivr.net/gh/%s/%s@%s/firmware/Winsp32_Screen_Controler_%s_ota.bin",
             OTA_GITHUB_OWNER, OTA_GITHUB_REPO,
             commit_sha[0] ? commit_sha : info.tag, info.tag);

    const char *urls[2] = { info.url, jsdelivr_url };
    const char *src_names[2] = { "直连", "CDN" };
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 2 && err != ESP_OK; i++) {
        set_status("正在下载 %s[%s]", info.tag, src_names[i]);
        ESP_LOGI(TAG, "downloading (%s) %s", src_names[i], urls[i]);

        esp_http_client_config_t http_config = {
            .url = urls[i],
            .event_handler = ota_http_event_handler,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .user_agent = OTA_UA,
            /* 60s：TLS 握手 + 慢速 CDN 在弱网下需要更长容忍 */
            .timeout_ms = 60000,
        };
        esp_https_ota_config_t ota_config = {
            .http_config = &http_config,
        };
        err = esp_https_ota(&ota_config);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "download via %s failed: %s%s",
                     src_names[i], esp_err_to_name(err),
                     (i == 0) ? ", trying cdn fallback" : "");
        }
    }

    if (err == ESP_OK) {
        s_progress = 100;
        s_state = OTA_STATE_DOWNLOADED;
        set_status("下载完成 %s", info.tag);
        ESP_LOGI(TAG, "OTA download OK: %s", info.tag);
        if (auto_reboot) {
            ESP_LOGI(TAG, "auto rebooting into %s", info.tag);
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }
        goto done;
    }

    ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
    s_state = OTA_STATE_FAILED;
    set_status("升级失败:%s", esp_err_to_name(err));

done:
    s_busy = false;
    vTaskDelete(NULL);
}

/* 仅查询最新版本，不下载；设置页“更新”入口调用 */
static void ota_query_task(void *arg)
{
    (void)arg;

    s_state = OTA_STATE_QUERYING;
    set_status("正在检查更新…");
    if (!wifi_manager_wait_connected(10000)) {
        s_state = OTA_STATE_FAILED;
        set_status("未连接网络");
        goto done;
    }

    release_info_t info;
    memset(&info, 0, sizeof(info));
    if (!fetch_latest_release(&info)) {
        s_state = OTA_STATE_FAILED;
        set_status("检查失败");
        goto done;
    }

    strncpy(s_latest_tag, info.tag, sizeof(s_latest_tag) - 1);
    s_latest_tag[sizeof(s_latest_tag) - 1] = '\0';

    ota_version_t remote = parse_version(info.tag);
    ota_version_t now = parse_version(current_version());
    if (version_compare(remote, now) > 0) {
        s_state = OTA_STATE_UPDATE_AVAILABLE;
        set_status("发现新版本 %s", info.tag);
    } else {
        s_state = OTA_STATE_UP_TO_DATE;
        set_status("up-to-date (%s)", current_version());
    }

done:
    s_busy = false;
    vTaskDelete(NULL);
}

/* ---------------- 公共接口 ---------------- */
static void start_query_task(void)
{
    if (ota_cdc_active()) {
        ESP_LOGW(TAG, "CDC flash in progress, Wi-Fi OTA query refused");
        return;
    }
    if (s_busy) {
        ESP_LOGW(TAG, "OTA query already running");
        return;
    }
    s_busy = true;
    BaseType_t ok = xTaskCreate(ota_query_task, "ota_query", 8192, NULL, 5, NULL);
    if (ok != pdPASS) {
        s_busy = false;
        ESP_LOGE(TAG, "create OTA query task failed");
    }
}

static void start_download_task(bool auto_reboot)
{
    if (ota_cdc_active()) {
        ESP_LOGW(TAG, "CDC flash in progress, Wi-Fi OTA refused");
        return;
    }
    if (s_busy) {
        ESP_LOGW(TAG, "OTA already running");
        return;
    }
    s_auto_reboot = auto_reboot;
    s_busy = true;
    BaseType_t ok = xTaskCreate(ota_task, "ota_work", 12288, NULL, 5, NULL);
    if (ok != pdPASS) {
        s_busy = false;
        ESP_LOGE(TAG, "create OTA task failed");
    }
}

esp_err_t ota_update_init(void)
{
    /* 【规则】OTA 仅允许用户主动手动触发：开机不自动查询/下载/安装。
     * 可用的手动入口：
     *   - 屏幕 -1 页 UPDATE 菜单（查询 -> UPDATE 按钮 -> REBOOT 按钮）
     *   - CDC 命令 OTA（用户或 PC 端显式发送）
     *   - PC 端「更新固件」（Releases 查询 -> 用户确认 -> CDC 写入） */
    return ESP_OK;
}

void ota_update_trigger_check(void)
{
    start_download_task(true);
}

void ota_update_query_latest(void)
{
    start_query_task();
}

void ota_update_start_manual(void)
{
    start_download_task(false);
}

void ota_update_reboot(void)
{
    if (s_state == OTA_STATE_DOWNLOADED) {
        ESP_LOGI(TAG, "reboot requested by UI");
        esp_restart();
    } else {
        ESP_LOGW(TAG, "reboot ignored: no downloaded firmware");
    }
}

bool ota_update_is_busy(void)
{
    return s_busy;
}

ota_state_t ota_update_get_state(void)
{
    return s_state;
}

int ota_update_get_progress(void)
{
    return s_progress;
}

int ota_update_get_elapsed_s(void)
{
    if (s_state != OTA_STATE_DOWNLOADING || s_download_start_us == 0) {
        return 0;
    }
    int64_t elapsed_us = esp_timer_get_time() - s_download_start_us;
    if (elapsed_us < 0) {
        return 0;
    }
    return (int)((elapsed_us + 999999LL) / 1000000LL);
}

void ota_update_get_status(char *buf, size_t len)
{
    strncpy(buf, s_status, len - 1);
    buf[len - 1] = '\0';
}

void ota_update_get_local_version(char *buf, size_t len)
{
    strncpy(buf, current_version(), len - 1);
    buf[len - 1] = '\0';
}

bool ota_update_get_latest_version(char *buf, size_t len)
{
    if (s_latest_tag[0] == '\0') {
        return false;
    }
    strncpy(buf, s_latest_tag, len - 1);
    buf[len - 1] = '\0';
    return true;
}
