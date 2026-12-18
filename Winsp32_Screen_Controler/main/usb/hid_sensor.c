/*
 * hid_sensor.c — 【v14b】多变体 HID 传感器上报
 *
 * 描述符与布局由 tools/gen_variants.py 生成（8 个变体，见
 * main/hid_report_variants.h）。运行时由 hid_variant_current() 决定
 * 传感器数量、类型、每个 ReportId 的 Feature/Input payload 长度；
 * 切换变体只需 CDC 口发一个数字并重启，无需重烧。
 *
 * 白皮书《HID Sensors Usages》：
 *   - §3.2.5「Sensor Collections」：Application(0x0001) 下每个 Physical
 *     集合 = 一个传感器，Report ID 从 1 递增（V2 架构）
 *   - §3.1「HID Logical Devices」：不嵌套的多个传感器 = 多个独立
 *     Device Object（TLC 架构）
 *   - 每个传感器只用一个 Report ID，Feature 与 Input 共用该 ID
 *   - Connection Type = PC Integrated(1) 才能参与融合 / 自动旋转
 *
 * TinyUSB 的 Report ID 处理（已核对 tinyusb/src/class/hid/hid_device.c）：
 *   - tud_hid_report(id, payload, len) 自动在端点帧首加 1 字节 ID
 *   - GET_REPORT / SET_REPORT 回调拿到的是剥掉 ID 后的 payload
 * HID 报告是 LSB-first 连续位流，State 3b + Event 3b 之后数据从 bit 6 起，
 * 不按字节对齐，必须用 put_bits 逐位打包。
 *
 * GET_REPORT 永不返回 0（TinyUSB TU_ASSERT(xferlen>0)，返回 0 会 STALL）。
 * CDC 调试日志口保留。
 */
#include "hid_sensor.h"
#include "hid_report_variants.h"
#include "board.h"
#include "cdc_log.h"
#include "tusb.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

static const char *TAG = "hid";

extern tusb_desc_device_t desc_device;
extern uint8_t desc_configuration[];
extern const char *desc_strings[];
#define DESC_STRING_COUNT  5   /* 0 LANGID/1 厂商/2 产品/3 序列号/4 CDC 接口名 */

#define MAX_REPORTS        HID_MAX_REPORTS
#define FEATURE_BUF_LEN    11
#define INPUT_BUF_LEN      9

/* 当前变体（hid_sensor_init 里赋值；之后所有布局都从它取） */
static const hid_variant_t *g_v;

/* ---------------- NAry SEL 序号 ----------------
 * 【2026-11-14 第五次修正·官方布局对齐】描述符恢复 Waratah 原始输出
 * （feature 的 rep/pow/state 与 input 的 event 数组 LMin=0，conn 和
 * input state 数组 LMin=1 —— 与官方样例 official_sensor_out.h 一致）。
 * HidP 数组映射：usage = UsageMin + (value − LogicalMin)。据此：
 *   Feature（LMin=0 的 rep/pow/state）：值 1 → 0x0841 AllEvents / 0x0851 D0 / 0x0801 Ready
 *   Feature conn（LMin=1）：值 1 → 0x0830 PC Integrated
 *   Input state（LMin=1）：值 2 → 0x0801 Ready
 *   Input event（LMin=0）：值 3 → 0x0813 DataUpdated；值 4 → 0x0814 PollResponse
 * 2026-11-14 值矩阵实验（LMin=1 描述符 8 组合全扫）证明：LMin=1 布局
 * 无论值怎么摆都失败（rep/pow 语义 usage 按下 → 000F；其余 → 0007）。
 * 官方样例是微软官方在 ISH 产品上使用的布局，是唯一权威参照。
 * 上一轮 add_selector_lmin 补 LMin=1 的"修复"已回滚。 */
#define SEL_CONN_PC_INTEGRATED     1   /* conn 数组 LMin=1 → 0x0830 */
#define SEL_CONN_PC_ATTACHED       2   /* → 0x0831 */
#define SEL_REPORT_NO_EVENTS       0   /* rep 数组 LMin=0 → 0x0840 */
#define SEL_REPORT_ALL_EVENTS      1   /* → 0x0841 */
#define SEL_POWER_D0               1   /* pow 数组 LMin=0 → 0x0851 */
#define SEL_STATE_READY_FEATURE    1   /* feature state LMin=0 → 0x0801 */
#define SEL_STATE_READY_INPUT      2   /* input state LMin=1 → 0x0801 */
#define SEL_EVENT_DATA_UPDATED     3   /* input event LMin=0 → 0x0813 */
#define SEL_EVENT_POLL_RESPONSE    4   /* → 0x0814，GET_INPUT 应答 */

#define DEFAULT_INTERVAL_MS  HID_REPORT_MS
static uint32_t s_interval_ms = DEFAULT_INTERVAL_MS;

/* ---------------- HID 位流读写（LSB first） ---------------- */
static void put_bits(uint8_t *buf, uint32_t bit_off, uint32_t value, int nbits)
{
    for (int i = 0; i < nbits; i++) {
        uint32_t abs_bit = bit_off + (uint32_t)i;
        uint8_t mask = (uint8_t)(1u << (abs_bit & 7u));
        if ((value >> i) & 1u) {
            buf[abs_bit >> 3] |= mask;
        } else {
            buf[abs_bit >> 3] &= (uint8_t)~mask;
        }
    }
}

static uint32_t get_bits(uint8_t const *buf, uint32_t bit_off, int nbits)
{
    uint32_t v = 0;
    for (int i = 0; i < nbits; i++) {
        uint32_t abs_bit = bit_off + (uint32_t)i;
        if ((buf[abs_bit >> 3] >> (abs_bit & 7u)) & 1u) {
            v |= (1u << i);
        }
    }
    return v;
}

static int16_t clamp16(float v)
{
    if (v > 32767.0f)  return (int16_t)32767;
    if (v < -32767.0f) return (int16_t)-32767;
    return (int16_t)v;
}

static int index_of(uint8_t report_id)
{
    if (report_id < 1 || report_id > g_v->count) {
        return -1;
    }
    return (int)report_id - 1;
}

/* ---------------- Feature 默认值 ---------------- */
static uint8_t s_feature[MAX_REPORTS][FEATURE_BUF_LEN];

/* Feature selector 默认值。当前交付值 = 1（仅 conn 按下），
 * 可避免 Windows SetUsages 0xC0110007；其余槽位仅保留给 RTC 中历史值读取兼容。 */
static const uint8_t s_vmodes[8][4] = {
    /* conn, reporting, power, state(feature) */
    { 1, 1, 1, 1 },   /* 0: 官方系（PC Integrated/AllEvents/D0/Ready）——注意：
                         槽位非 0 会让 Windows UnsetUsages 清不掉 → SetUsages 0007，勿作默认 */
    { 1, 0, 0, 0 },   /* 1: 仅 conn 按下 ——【默认·已验证】2026-11-15 trace 全绿+WinRT 有读数 */
    { 1, 1, 0, 0 },   /* 2: conn + reporting */
    { 1, 0, 1, 0 },   /* 3: conn + power */
    { 1, 0, 0, 1 },   /* 4: conn + state */
    { 2, 1, 1, 1 },   /* 5: conn = PC Attached */
    { 0, 1, 1, 1 },   /* 6: conn 无按下 */
    { 1, 2, 2, 2 },   /* 7: 对照组（rep/pow=2 → 0x842/0x852 越界=无效值） */
};

static void feature_init_defaults(void)
{
    int vm = hid_value_mode_get();
    /* 默认 1：槽位清零配置（0xC0110007 修复，2026-11-15 定版） */
    const uint8_t *sel = s_vmodes[(vm >= 1 && vm < 8) ? vm : 1];
    for (int i = 0; i < g_v->count; i++) {
        memset(s_feature[i], 0, FEATURE_BUF_LEN);
        put_bits(s_feature[i], HID_F_CONN_BIT,      sel[0], 2);
        put_bits(s_feature[i], HID_F_REPORTING_BIT, sel[1],  2);
        put_bits(s_feature[i], HID_F_POWER_BIT,     sel[2],  3);
        put_bits(s_feature[i], HID_F_STATE_BIT,     sel[3],  3);
        put_bits(s_feature[i], HID_F_INTERVAL_BIT,  DEFAULT_INTERVAL_MS,   28);
        if (g_v->feature_len[i] == FEATURE_BUF_LEN) {
            put_bits(s_feature[i], HID_F_SENSIT_BIT, 0,       16);
            put_bits(s_feature[i], HID_F_MAX_BIT,    0x7FFF,  16);   /* +32767 */
            put_bits(s_feature[i], HID_F_MIN_BIT,    0x8001,  16);   /* -32767 */
        }
    }
    ESP_LOGI(TAG, "feature defaults: value_mode=%d conn=%u rep=%u pow=%u state=%u",
             vm, sel[0], sel[1], sel[2], sel[3]);
}

/* ---------------- 四元数查表（沿用 v13，显示器竖直绕法线旋转模型） ---------------- */
static const int16_t s_quat[4][4] = {
    {  23170,      0,      0,  23170 },   /* 0°   */
    {  16384, -16384,  16384,  16384 },   /* 90°  */
    {      0, -23170,  23170,      0 },   /* 180° */
    { -16384, -16384,  16384, -16384 },   /* 270° */
};

static uint8_t s_input[MAX_REPORTS][INPUT_BUF_LEN];

/* 把一次 IMU 采样打包成 N 份 Input payload（按 ReportId 顺序） */
static void input_pack_all(const imu_sample_t *s)
{
    int16_t accel[3] = {
        clamp16(s->ax * 1000.0f),   /* UnitExponent 0.001 -> milli-g */
        clamp16(s->ay * 1000.0f),
        clamp16(s->az * 1000.0f),
    };
    int16_t gyro[3] = {
        clamp16(s->gx), clamp16(s->gy), clamp16(s->gz),  /* dps */
    };
    float horiz = sqrtf(s->ay * s->ay + s->az * s->az);
    int16_t tilt[3] = {
        clamp16(atan2f(-s->ax, horiz) * 5729.578f),        /* 0.01 deg */
        clamp16(atan2f(s->ay, s->az)  * 5729.578f),
        clamp16((float)((s->quad & 3) * 90) * 100.0f),
    };
    const int16_t *q = s_quat[s->quad & 3];

    for (int i = 0; i < g_v->count; i++) {
        uint8_t *b = s_input[i];
        memset(b, 0, INPUT_BUF_LEN);
        put_bits(b, HID_I_STATE_BIT, SEL_STATE_READY_INPUT,  3);
        put_bits(b, HID_I_EVENT_BIT, SEL_EVENT_DATA_UPDATED, 3);

        switch ((hid_sensor_type_t)g_v->types[i]) {
        case HID_SENSOR_ACCEL:
            for (int k = 0; k < 3; k++) {
                put_bits(b, HID_I_DATA_BIT + (uint32_t)k * 16u,
                         (uint32_t)(uint16_t)accel[k], 16);
            }
            put_bits(b, HID_I_MOTION_BIT,
                     (fabsf(s->gx) + fabsf(s->gy) + fabsf(s->gz) > 20.0f) ? 1u : 0u, 1);
            break;
        case HID_SENSOR_GYRO:
            for (int k = 0; k < 3; k++) {
                put_bits(b, HID_I_DATA_BIT + (uint32_t)k * 16u,
                         (uint32_t)(uint16_t)gyro[k], 16);
            }
            break;
        case HID_SENSOR_INCL:
            for (int k = 0; k < 3; k++) {
                put_bits(b, HID_I_DATA_BIT + (uint32_t)k * 16u,
                         (uint32_t)(uint16_t)tilt[k], 16);
            }
            break;
        case HID_SENSOR_DEVORI:
            for (int k = 0; k < 4; k++) {
                put_bits(b, HID_I_DATA_BIT + (uint32_t)k * 16u,
                         (uint32_t)(uint16_t)q[k], 16);
            }
            break;
        case HID_SENSOR_SIMPLE:
            /* 0x08F0..0x08F3 -> SEL 序号 1..4 */
            put_bits(b, HID_I_DIRECTION_BIT, (uint32_t)((s->quad & 3) + 1), 3);
            break;
        default:
            break;
        }
    }
}

bool hid_sensor_init(void)
{
    g_v = hid_variant_current();
    hid_variant_apply_usb();       /* 必须在 tinyusb_driver_install() 之前 */

    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG();
    cfg.descriptor.device            = &desc_device;
    cfg.descriptor.string            = desc_strings;
    cfg.descriptor.string_count      = DESC_STRING_COUNT;
    cfg.descriptor.full_speed_config = desc_configuration;

    feature_init_defaults();
    imu_sample_t zero = { 0 };
    input_pack_all(&zero);

    esp_err_t err = tinyusb_driver_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install failed: %s", esp_err_to_name(err));
        return false;
    }

    cdc_log_init();
    hid_variant_dump();        /* 日志钩子装好后再打一次 patch 自检结果 */

    ESP_LOGI(TAG, "TinyUSB installed: variant %d [%s] arch=%s, %u sensors, ReportId 1..%u",
             hid_variant_get(), g_v->name, g_v->arch ? "TLC" : "V2",
             (unsigned)g_v->count, (unsigned)g_v->count);
    for (int i = 0; i < g_v->count; i++) {
        ESP_LOGI(TAG, "  R%d type=%u Feature %uB / Input %uB", i + 1,
                 (unsigned)g_v->types[i], (unsigned)g_v->feature_len[i],
                 (unsigned)g_v->input_len[i]);
    }
    ESP_LOGI(TAG, "  Connection Type = PC Integrated(1) for all sensors");
    return true;
}

bool hid_sensor_mounted(void)
{
    return tud_mounted();
}

/* ---------------- 周期发送 ----------------
 * 主循环每 10ms 调一次；每个 interval 生成一批 N 份报告，
 * 每次调用只发一份（HID 中断端点一次只能承载一帧），按 R1..RN 轮转。
 */
static uint8_t  s_pending = 0;
static int64_t  s_last_burst_us = 0;
static uint32_t s_burst_count = 0;
static uint32_t s_last_logged_burst = 0;

void hid_sensor_pump(const imu_sample_t *s)
{
    int64_t now = esp_timer_get_time();

    if (s_pending == 0) {
        if (s_last_burst_us != 0 &&
            (now - s_last_burst_us) < (int64_t)s_interval_ms * 1000) {
            return;
        }
        input_pack_all(s);
        s_pending = (uint8_t)((1u << g_v->count) - 1u);
        s_last_burst_us = now;
        s_burst_count++;
    }

    if (!tud_hid_ready()) {
        return;
    }
    for (int i = 0; i < g_v->count; i++) {
        if (s_pending & (1u << i)) {
            if (tud_hid_report((uint8_t)(i + 1), s_input[i], g_v->input_len[i])) {
                s_pending &= (uint8_t)~(1u << i);
            }
            break;
        }
    }

    /* 每 50 批（约 5s）打一次，CDC 口可直接看报告确实在发 */
    if (s_pending == 0 && (s_burst_count % 50u) == 0 &&
        s_last_logged_burst != s_burst_count) {
        s_last_logged_burst = s_burst_count;
        ESP_LOGI(TAG, "burst #%lu sent (%u reports)",
                 (unsigned long)s_burst_count, (unsigned)g_v->count);
    }
}

/* ---------------- GET_REPORT ---------------- */
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    if (buffer == NULL || reqlen == 0) {
        ESP_LOGW(TAG, "GET_REPORT type=%u id=%u reqlen=0 (no reply)",
                 (unsigned)report_type, report_id);
        return 0;
    }

    int idx = index_of(report_id);
    if (idx < 0) {
        ESP_LOGW(TAG, "GET_REPORT unexpected id=%u type=%u, replying 1B zero",
                 report_id, (unsigned)report_type);
        buffer[0] = 0x00;
        return 1;
    }

    if (report_type == HID_REPORT_TYPE_FEATURE) {
        uint16_t n = reqlen < g_v->feature_len[idx] ? reqlen : g_v->feature_len[idx];
        memcpy(buffer, s_feature[idx], n);
        ESP_LOGI(TAG, "GET_REPORT FEATURE id=%u reqlen=%u -> %uB [%02X %02X %02X %02X %02X ...]",
                 report_id, reqlen, n,
                 s_feature[idx][0], s_feature[idx][1], s_feature[idx][2],
                 s_feature[idx][3], s_feature[idx][4]);
        return n;
    }
    if (report_type == HID_REPORT_TYPE_INPUT) {
        uint16_t n = reqlen < g_v->input_len[idx] ? reqlen : g_v->input_len[idx];
        memcpy(buffer, s_input[idx], n);
        /* 【实验 2026-11-14】GET_INPUT 的应答按白皮书 Table 9 带
         * Sensor Event = Poll Response(5)；异步报告仍是 Data Updated(4)。 */
        put_bits(buffer, HID_I_EVENT_BIT, SEL_EVENT_POLL_RESPONSE, 3);
        ESP_LOGI(TAG, "GET_REPORT INPUT id=%u reqlen=%u -> %uB (event=poll) [%02X %02X %02X %02X ...]",
                 report_id, reqlen, n,
                 buffer[0], buffer[1], buffer[2], buffer[3]);
        return n;
    }

    ESP_LOGW(TAG, "GET_REPORT unexpected type=%u id=%u reqlen=%u, replying 1B zero",
             (unsigned)report_type, report_id, reqlen);
    buffer[0] = 0x00;
    return 1;
}

/* ---------------- SET_REPORT ---------------- */
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    if (buffer == NULL || bufsize == 0) {
        return;
    }
    char hex[80];
    int off = 0;
    for (uint16_t i = 0; i < bufsize && off < 70; i++) {
        off += snprintf(&hex[off], sizeof(hex) - off, "%02X ", buffer[i]);
    }
    hex[off] = '\0';
    ESP_LOGI(TAG, "SET_REPORT type=%u id=%u len=%u data=[%s]",
             (unsigned)report_type, report_id, (unsigned)bufsize, hex);

    int idx = index_of(report_id);
    if (report_type != HID_REPORT_TYPE_FEATURE || idx < 0) {
        return;
    }

    uint16_t n = bufsize < g_v->feature_len[idx] ? bufsize : g_v->feature_len[idx];
    memcpy(s_feature[idx], buffer, n);

    if (bufsize >= g_v->feature_len[idx]) {
        uint32_t interval = get_bits(s_feature[idx], HID_F_INTERVAL_BIT, 28);
        if (interval >= 16 && interval <= 5000) {
            s_interval_ms = interval;
        }
        ESP_LOGI(TAG, "feature id=%u interval now %lu ms",
                 report_id, (unsigned long)s_interval_ms);
    }
}
