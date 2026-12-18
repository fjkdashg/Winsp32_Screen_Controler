/*
 * ota_cdc.c — CDC 串口固件刷写协议（详见 ota_cdc.h 头部说明）
 *
 * 专用任务消费环形缓冲：CDC rx 回调只负责把字节压入环形缓冲并唤醒任务，
 * 长耗时操作（esp_ota_begin 整片擦除 / esp_ota_write / esp_ota_end）都在
 * 任务里做，不阻塞 TinyUSB。刷写期间关闭 ESP_LOG 输出，保证协议应答
 * 通道干净（应答都是单次写出的完整行，不会与日志交错）。
 *
 * Wi-Fi OTA 完整保留：esp_ota_begin 前检查 ota_update_is_busy()，
 * 反向在 ota_update.c 的任务入口检查 ota_cdc_active()，两者互斥。
 */
#include "ota_cdc.h"
#include "cdc_log.h"
#include "ota_update.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING_SIZE        8192u
#define REPLY_BUF        96
#define IDLE_TIMEOUT_MS  60000
#define VALID_LINE_MAX   32

/* SHA-256 上下文（实现在文件下方） */
typedef struct {
    uint32_t h[8];
    uint8_t  buf[64];
    size_t   buf_len;
    uint64_t total_len;
} sha256_ctx_t;

typedef enum {
    CDC_FLASH_IDLE = 0,     /* 未进入刷写模式 */
    CDC_FLASH_BEGIN,        /* 任务正在 esp_ota_begin */
    CDC_FLASH_RECEIVE,      /* 正在收帧写分区 */
    CDC_FLASH_VALIDATED,    /* esp_ota_end 完成，等待 FLASHOK/FLASHFAIL 行命令 */
} cdc_flash_state_t;

typedef struct {
    portMUX_TYPE        mux;
    uint8_t             ring[RING_SIZE];
    volatile size_t     head;               /* 累计写入量 */
    volatile size_t     tail;               /* 任务已消费量 */
    volatile bool       active;
    volatile cdc_flash_state_t state;
    volatile int64_t    last_rx_us;
    uint32_t            total_size;
    uint32_t            written;
    esp_ota_handle_t    handle;
    const esp_partition_t *part;
    sha256_ctx_t        sha;
    /* 帧解析 */
    uint8_t             fhdr[3];            /* magic + len_lo + len_hi */
    size_t              fhdr_pos;
    uint8_t             fbuf[OTA_CDC_FRAME_MAX + 2];   /* payload + crc16 */
    size_t              fneed;
    size_t              fpos;
    /* VALIDATED 阶段的行解析 */
    char                line[VALID_LINE_MAX];
    size_t              line_len;
    volatile bool       pending_abort;
    TaskHandle_t        task_handle;
    vprintf_like_t      prev_vprintf;
} ota_cdc_t;

static ota_cdc_t s_cdc = {
    .mux = portMUX_INITIALIZER_UNLOCKED,
};

static const char *TAG = "otacdc";

/* ---------------- SHA-256（FIPS 180-4 紧凑实现，逐帧增量） ----------------
 * IDF 6.1 已移除 mbedtls 公共 sha256.h，这里内置一份标准实现：
 * 在 esp_ota_write 成功后对写入数据做增量哈希，收满后与 PC 端
 * 对固件文件计算的 SHA256 比对（整分区哈希会包含擦除区，不可用）。 */
static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx_t *ctx, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + SHA_K[i] + w[i];
        uint32_t S0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void sha256_init(sha256_ctx_t *ctx)
{
    static const uint32_t H0[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    };
    memcpy(ctx->h, H0, sizeof(H0));
    ctx->buf_len = 0;
    ctx->total_len = 0;
}

static void sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t len)
{
    ctx->total_len += len;
    while (len > 0) {
        size_t n = 64 - ctx->buf_len;
        if (n > len) {
            n = len;
        }
        memcpy(ctx->buf + ctx->buf_len, data, n);
        ctx->buf_len += n;
        data += n;
        len -= n;
        if (ctx->buf_len == 64) {
            sha256_block(ctx, ctx->buf);
            ctx->buf_len = 0;
        }
    }
}

static void sha256_final(sha256_ctx_t *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->total_len * 8;
    uint8_t pad = 0x80;
    sha256_update(ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx->buf_len != 56) {
        sha256_update(ctx, &zero, 1);
    }
    for (int i = 7; i >= 0; i--) {
        uint8_t b = (uint8_t)(bits >> (i * 8));
        sha256_update(ctx, &b, 1);
    }
    for (int i = 0; i < 8; i++) {
        out[i * 4]     = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx->h[i]);
    }
}

static int silent_vprintf(const char *fmt, va_list ap)
{
    (void)fmt;
    (void)ap;
    return 0;
}

/* ---------------- CRC16-CCITT (poly 0x1021, init 0xFFFF) ---------------- */
static uint16_t crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* ---------------- 协议应答（单次完整行写出，不与日志交错） ---------------- */
static void reply(const char *fmt, ...)
{
    char buf[REPLY_BUF];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        cdc_log_write_raw(buf, (size_t)n);
    }
}

/* ---------------- 日志静音（刷写期间） ---------------- */
static void logs_mute(bool mute)
{
    static vprintf_like_t prev = NULL;
    if (mute) {
        prev = esp_log_set_vprintf(silent_vprintf);
    } else if (prev) {
        esp_log_set_vprintf(prev);
        prev = NULL;
    }
}

/* ---------------- 放弃刷写（仅在任务上下文调用） ---------------- */
static void flash_abort(bool send_reply, const char *msg)
{
    if (s_cdc.state == CDC_FLASH_IDLE) {
        return;
    }
    if (s_cdc.handle) {
        esp_ota_abort(s_cdc.handle);
        s_cdc.handle = 0;
    }
    s_cdc.state = CDC_FLASH_IDLE;
    s_cdc.active = false;
    s_cdc.written = 0;
    s_cdc.fhdr_pos = 0;
    s_cdc.fpos = 0;
    s_cdc.fneed = 0;
    s_cdc.line_len = 0;
    logs_mute(false);
    ESP_LOGI(TAG, "flash aborted: %s", msg ? msg : "");
    if (send_reply && msg) {
        reply("\n%s\n", msg);
    }
}

/* ---------------- VALIDATED 阶段：行命令 ---------------- */
static void handle_validated_line(const char *line)
{
    if (strcmp(line, "FLASHOK") == 0) {
        esp_err_t err = esp_ota_set_boot_partition(s_cdc.part);
        if (err != ESP_OK) {
            reply("\nERR BOOT\n");
            ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s",
                     esp_err_to_name(err));
            flash_abort(false, "set boot partition failed");
            return;
        }
        reply("\nREBOOTING\n");
        ESP_LOGI(TAG, "boot partition set, restarting into new image");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    }
    if (strcmp(line, "FLASHFAIL") == 0 || strcmp(line, "FLASHABORT") == 0) {
        flash_abort(true, "CANCELLED");
        return;
    }
    ESP_LOGW(TAG, "unknown line in validated state: %s", line);
}

/* ---------------- 帧处理 ---------------- */
static void process_frame(void)
{
    size_t len = ((size_t)s_cdc.fhdr[1]) | ((size_t)s_cdc.fhdr[2] << 8);
    uint16_t crc_in = (uint16_t)(s_cdc.fbuf[len] |
                                 ((uint16_t)s_cdc.fbuf[len + 1] << 8));
    if (crc16_ccitt(s_cdc.fbuf, len) != crc_in) {
        reply("\nERR CRC\n");
        return;   /* 不放弃：PC 按 OK 位移决定重发哪一块 */
    }
    if (s_cdc.written + (uint32_t)len > s_cdc.total_size) {
        reply("\nERR SIZE\n");
        flash_abort(false, "image size overflow");
        return;
    }
    esp_err_t err = esp_ota_write(s_cdc.handle, s_cdc.fbuf, len);
    if (err != ESP_OK) {
        reply("\nERR WRITE\n");
        ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
        flash_abort(false, "esp_ota_write failed");
        return;
    }
    sha256_update(&s_cdc.sha, s_cdc.fbuf, len);
    s_cdc.written += (uint32_t)len;
    reply("\nOK %lu\n", (unsigned long)s_cdc.written);

    if (s_cdc.written == s_cdc.total_size) {
        s_cdc.state = CDC_FLASH_VALIDATED;
        esp_err_t e2 = esp_ota_end(s_cdc.handle);
        if (e2 != ESP_OK) {
            reply("\nERR END\n");
            ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(e2));
            flash_abort(false, "esp_ota_end failed");
            return;
        }
        s_cdc.handle = 0;   /* end 后句柄失效 */
        uint8_t sha[32];
        sha256_final(&s_cdc.sha, sha);
        char hex[65];
        for (int i = 0; i < 32; i++) {
            snprintf(&hex[i * 2], 3, "%02X", sha[i]);
        }
        ESP_LOGI(TAG, "image received: %lu bytes, sha256=%s",
                 (unsigned long)s_cdc.written, hex);
        reply("\nSHA %s\n", hex);
    }
}

/* RECEIVE 状态下被跳过的非帧头字节里识别 "FLASHABORT"，让 PC 失败后
 * 能立即中止重试，不必等 60s 空闲超时 */
static void skip_byte_check_abort(uint8_t b)
{
    static const char word[] = "FLASHABORT";
    static uint8_t pos = 0;
    if (b == (uint8_t)word[pos]) {
        pos++;
        if (pos >= sizeof(word) - 1) {
            pos = 0;
            s_cdc.pending_abort = true;
            xTaskNotifyGive(s_cdc.task_handle);
        }
    } else {
        pos = (b == (uint8_t)word[0]) ? 1 : 0;
    }
}

/* ---------------- 字节流解析（任务上下文） ---------------- */
static void feed_byte(uint8_t b)
{
    if (s_cdc.state == CDC_FLASH_VALIDATED) {
        if (b == '\r') {
            return;
        }
        if (b == '\n') {
            s_cdc.line[s_cdc.line_len] = '\0';
            if (s_cdc.line_len > 0) {
                handle_validated_line(s_cdc.line);
            }
            s_cdc.line_len = 0;
            return;
        }
        if (s_cdc.line_len < VALID_LINE_MAX - 1) {
            s_cdc.line[s_cdc.line_len++] = (char)b;
        }
        return;
    }
    if (s_cdc.state != CDC_FLASH_RECEIVE) {
        return;
    }
    if (s_cdc.fhdr_pos < 3) {
        s_cdc.fhdr[s_cdc.fhdr_pos++] = b;
        if (s_cdc.fhdr_pos == 1 && s_cdc.fhdr[0] != 0x01) {
            s_cdc.fhdr_pos = 0;   /* 跳过非帧头字节（容错） */
            skip_byte_check_abort(b);
            return;
        }
        if (s_cdc.fhdr_pos == 3) {
            size_t len = ((size_t)s_cdc.fhdr[1]) | ((size_t)s_cdc.fhdr[2] << 8);
            if (len == 0 || len > OTA_CDC_FRAME_MAX) {
                reply("\nERR LEN\n");
                flash_abort(false, "bad frame length");
                return;
            }
            s_cdc.fneed = len + 2;   /* payload + crc16 */
            s_cdc.fpos = 0;
        }
        return;
    }
    s_cdc.fbuf[s_cdc.fpos++] = b;
    if (s_cdc.fpos >= s_cdc.fneed) {
        s_cdc.fhdr_pos = 0;
        s_cdc.fpos = 0;
        s_cdc.fneed = 0;
        process_frame();
    }
}

/* ---------------- esp_ota_begin（任务上下文） ---------------- */
static void do_begin(void)
{
    s_cdc.part = esp_ota_get_next_update_partition(NULL);
    if (s_cdc.part == NULL) {
        reply("\nERR PART\n");
        flash_abort(false, "no update partition");
        return;
    }
    if (s_cdc.total_size == 0 || s_cdc.total_size > s_cdc.part->size) {
        reply("\nERR SIZE\n");
        flash_abort(false, "bad total size");
        return;
    }
    esp_err_t err = esp_ota_begin(s_cdc.part, s_cdc.total_size, &s_cdc.handle);
    if (err != ESP_OK) {
        reply("\nERR BEGIN\n");
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        flash_abort(false, "esp_ota_begin failed");
        return;
    }
    s_cdc.written = 0;
    s_cdc.fhdr_pos = 0;
    s_cdc.fpos = 0;
    s_cdc.fneed = 0;
    s_cdc.state = CDC_FLASH_RECEIVE;
    reply("\nREADY\n");
    ESP_LOGI(TAG, "cdc flash ready: %lu bytes -> %s",
             (unsigned long)s_cdc.total_size, s_cdc.part->label);
}

/* ---------------- 任务 ---------------- */
static void ota_cdc_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));

        if (s_cdc.pending_abort && s_cdc.state != CDC_FLASH_IDLE) {
            s_cdc.pending_abort = false;
            flash_abort(true, "CANCELLED");
            continue;
        }
        if (s_cdc.state == CDC_FLASH_BEGIN) {
            do_begin();
            continue;
        }
        if (s_cdc.state == CDC_FLASH_IDLE) {
            continue;
        }

        portENTER_CRITICAL(&s_cdc.mux);
        size_t head = s_cdc.head;
        while (s_cdc.tail < head) {
            uint8_t b = s_cdc.ring[s_cdc.tail % RING_SIZE];
            s_cdc.tail++;
            portEXIT_CRITICAL(&s_cdc.mux);
            feed_byte(b);
            portENTER_CRITICAL(&s_cdc.mux);
            head = s_cdc.head;
        }
        portEXIT_CRITICAL(&s_cdc.mux);

        /* 空闲超时：BEGIN/RECEIVE 阶段 60s 无数据则放弃 */
        int64_t now = esp_timer_get_time();
        if ((s_cdc.state == CDC_FLASH_BEGIN || s_cdc.state == CDC_FLASH_RECEIVE) &&
            now - s_cdc.last_rx_us > (int64_t)IDLE_TIMEOUT_MS * 1000LL) {
            flash_abort(true, "TIMEOUT");
        }
    }
}

/* ---------------- 对外接口 ---------------- */
bool ota_cdc_active(void)
{
    return s_cdc.active;
}

void ota_cdc_rx(const uint8_t *data, size_t len)
{
    if (!s_cdc.active || data == NULL || len == 0) {
        return;
    }
    s_cdc.last_rx_us = esp_timer_get_time();
    bool overflow = false;
    portENTER_CRITICAL(&s_cdc.mux);
    for (size_t i = 0; i < len; i++) {
        size_t used = s_cdc.head - s_cdc.tail;
        if (used >= RING_SIZE) {
            overflow = true;
            break;
        }
        s_cdc.ring[s_cdc.head % RING_SIZE] = data[i];
        s_cdc.head++;
    }
    portEXIT_CRITICAL(&s_cdc.mux);
    (void)overflow;   /* 环满丢字节：PC 靠 OK 位移检测失步 */
    xTaskNotifyGive(s_cdc.task_handle);
}

bool ota_cdc_request(uint32_t total_size)
{
    if (s_cdc.active) {
        reply("\nERR BUSY\n");
        return true;
    }
    if (ota_update_is_busy()) {
        reply("\nERR OTA-WIFI-BUSY\n");
        return true;
    }
    if (total_size == 0 || total_size > 2u * 1024u * 1024u) {
        return false;   /* 参数非法，按未知命令处理 */
    }
    s_cdc.total_size = total_size;
    s_cdc.last_rx_us = esp_timer_get_time();
    s_cdc.active = true;
    s_cdc.state = CDC_FLASH_BEGIN;
    /* ★ 必须重置 SHA256 上下文：s_cdc 是静态零初始化，h[] 全 0 不是标准 H0 初始向量。
     * 不重置会导致设备回传用全 0 初始向量算出的 SHA，与 PC 端标准 SHA256 不符，
     * 刷机永远卡在"SHA256 校验失败"（2026-12-18 实测定位）。 */
    sha256_init(&s_cdc.sha);
    logs_mute(true);    /* 应答通道要干净 */

    if (s_cdc.task_handle == NULL) {
        BaseType_t ok = xTaskCreate(ota_cdc_task, "ota_cdc", 8192, NULL, 4,
                                    &s_cdc.task_handle);
        if (ok != pdPASS) {
            s_cdc.task_handle = NULL;
            s_cdc.active = false;
            s_cdc.state = CDC_FLASH_IDLE;
            logs_mute(false);
            ESP_LOGE(TAG, "create ota_cdc task failed");
            return false;
        }
    }
    xTaskNotifyGive(s_cdc.task_handle);
    return true;
}

void ota_cdc_request_abort(void)
{
    if (s_cdc.active) {
        /* 任务上下文里才能安全 abort 句柄；置标志位由任务清理 */
        s_cdc.last_rx_us = esp_timer_get_time();
        s_cdc.pending_abort = true;
        xTaskNotifyGive(s_cdc.task_handle);
    }
}
