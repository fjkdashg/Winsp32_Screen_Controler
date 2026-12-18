/*
 * usb_descriptors.c — USB 设备/配置/字符串描述符 + HID 报告描述符
 *
 * 【第十四版 b：多变体实验固件】
 *
 * v13（单 Device Orientation，Application(0x0001) + 1 个 Physical）已解决 Code 10；
 * v14（同一 Application 下 4/5 个 Physical）却 Code 10，且 CDC 日志显示
 * 「拉完 919B 描述符 → 零 GET_REPORT」，说明 Windows 传感器类驱动在解析
 * preparsed data 阶段失败。为一次烧录跑完对照实验，本版内置 8 个描述符变体：
 *
 *   V0 V2-D       193B  v13 基线（对照组）
 *   V1 V2-AGID    770B
 *   V2 V2-AGIDS   919B  v14 初版
 *   V3 TLC-AGIDS  914B  5 个独立 Application 顶层集合
 *   V4 TLC-AGID   765B  4 个独立 TLC
 *   V5 TLC-AGD    575B  3 个（用户要求的 加速度计/陀螺仪/设备方向）
 *   V6 TLC-AD     389B  2 个
 *   V7 TLC-D      188B  1 个独立 TLC
 *
 * 依据：
 *   - 白皮书《HID Sensors Usages》§3.2.5「Sensor Collections」：单
 *     Application(0x0001) + N 个 Physical，Report ID 从 1 递增（V0..V2）。
 *   - 白皮书 §3.1「HID Logical Devices」："Multiple sensors without nesting
 *     will appear as a set of Device Objects with each appearing as an
 *     individual sensor." → 每个传感器一个独立 Application TLC（V3..V7）。
 *   - sensorshidclassdriver.inf 同时匹配 HID_DEVICE_UP:0020_U:0001 与各具体
 *     usage（0073/0076/0086/008A/008F），两种架构都有对应 INF 条目。
 *
 * 描述符字节由 tools/gen_variants.py 生成（WaratahCmd 1.9.0 / HUT 1.7.0，
 * 逐变体 0 findings；TLC 变体由同一份合规字节做结构变换而来）。
 * 请勿手工编辑 main/usb/hid_report_variants.* 。
 *
 * 交付配置固定为 V4（HID_DEFAULT_VARIANT=4）；历史调试期的 CDC 数字切换命令
 * 已删除，冷启动直接落 V4，避免旧驱动缓存污染。
 *
 * 【esp_tinyusb 3.0.0 适配】组件的 descriptors_control.c 已强定义
 * tud_descriptor_device_cb / _configuration_cb / _string_cb，本文件不能再定义。
 */
#include "tusb.h"
#include "esp_log.h"
#include "hid_report_variants.h"

#define HID_EP_BUFSIZE        CFG_TUD_HID_EP_BUFSIZE
#define HID_POLL_INTERVAL_MS  10

/* 注意：这三个描述符必须是可写的，hid_variant_apply_usb() 会在
 * tinyusb_driver_install() 之前 patch PID / 序列号 / HID 报告长度。 */
tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0xEF,       /* Misc / IAD 复合设备 */
    .bDeviceSubClass    = 0x02,
    .bDeviceProtocol    = 0x01,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x1010,     /* 运行时按变体覆盖 */
    .bcdDevice          = 0x0116,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

const char *desc_strings[] = {
    "\x09\x04",                        /* 0: 英语(US) */
    "Waveshare",                       /* 1: Manufacturer */
    "ESP32-S3 Rotation Sensors",      /* 2: Product */
    "183-V0",                          /* 3: Serial（运行时按变体覆盖） */
    "ESP32-S3 Debug Log",              /* 4: CDC 接口名 */
};
#define DESC_STRING_COUNT  5

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    const hid_variant_t *v = hid_variant_current();
    ESP_LOGI("usb", "report descriptor requested (itf=%u, variant=%d, %uB, arch=%s, %u sensors)",
             instance, hid_variant_get(), (unsigned)v->desc_len,
             v->arch ? "TLC" : "V2", (unsigned)v->count);
    return v->desc;
}

/* ---------------- 配置描述符（CDC + HID 复合） ---------------- */
#define ITF_NUM_CDC     0       /* CDC 控制(0) + 数据(1) */
#define ITF_NUM_HID     2
#define ITF_NUM_TOTAL   3

#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT   0x01
#define EPNUM_CDC_IN    0x82
#define EPNUM_HID_IN    0x83

#define CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)

/* HID 描述符里的 wReportLength 先填 0，由 hid_variant_apply_usb() 写入真实长度。
 * TinyUSB 的 hidd_open() 从该字段读长度并完整传输给主机（已核对 hid_device.c）。 */
uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 4, EPNUM_CDC_NOTIF, 8,
                       EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 0, HID_ITF_PROTOCOL_NONE,
                       0, EPNUM_HID_IN,
                       HID_EP_BUFSIZE, HID_POLL_INTERVAL_MS),
};
