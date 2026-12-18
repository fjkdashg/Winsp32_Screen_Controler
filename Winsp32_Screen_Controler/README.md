# Winsp32_Screen_Controler 固件 · 硬件端详册

> 项目总览、Windows 端手册与许可说明见仓库根目录 [`README.md`](../README.md)。本册只讲固件与硬件。

把微雪 **ESP32-S3-Touch-LCD-1.83-EN**（SKU 32791）做成 **USB HID + CDC 复合设备**：

- **HID 传感器**：让 Windows 传感器栈把板子当成设备方向/加速度/陀螺/测斜传感器；
- **CDC 调试与联动口**：日志、Wi-Fi 配网、屏幕方向上报（`ROT`）、PC 状态（`SYS`）、固件直传（`FLASH`）；
- **板载 UI**：时钟页 / 传感器页 / PC 状态页 / 设置页，电容触摸滑动与点按，可配置息屏。

---

## 一、工程边界与关键结论（先读）

| 项 | 结论 |
|---|---|
| 用什么口 | Type-C 是 ESP32-S3 **原生 USB**（非 UART 转 USB），可枚举 HID + CDC |
| HID 设备类型 | 4 个独立顶层 Application 集合，ReportId 1–4：`0x0073` 加速度 / `0x0076` 陀螺 / `0x0086` 测斜 / `0x008A` 设备方向（PID 0x1014，V4 变体，765 B 描述符） |
| 为什么不用 Arduino | Arduino-ESP32 的 `USBHID` 只提供 Keyboard/Mouse/Gamepad，**没有自定义 HID 报告描述符入口**；故用 ESP-IDF + `espressif/esp_tinyusb 3.0.0` |
| 屏幕方向判定 | **固件唯一判定**：`imu_current_quad()` → `ROT 0/1/2/3`（0/90/180/270°）经 CDC 发给 Win 端，Win 端只执行；quad→DMDO 同索引，**无需 offset** |
| Windows 自动转屏 | 取决于机器形态（Slate/Tablet）与内屏；本机笔记本形态下系统策略禁用自动旋转，故由 Win 端程序执行旋转 |
| 已攻克的历史问题 | Windows HID Code 10（描述符合规，见第四节）；`0xC0110007` 数据流死亡（Feature selector 槽位，见第五节）；**绝不提供 `0x008F` Simple Orientation**（唯一 Code 10 源，Windows 会自行派生 SDO） |

> 详细排障证据链见仓库根 `01-项目经验总结.md` 与 `.workbuddy/reference/hidtools/VALIDATION-REPORT.md`。

---

## 二、目录结构

```
Winsp32_Screen_Controler/
├── CMakeLists.txt              project(Winsp32_Screen_Controler VERSION 20.0.x)
├── version_build.txt           构建序号（每次成功构建 +1）
├── sdkconfig.defaults          S3 / 240MHz / Octal PSRAM / 16MB Flash / TWO_OTA_LARGE
├── managed_components/         esp_tinyusb 3.0.0（离线副本）
├── tools/                      bump_build.py / bump_version.py / gen_variants.py / 描述符审计
└── main/
    ├── idf_component.yml       espressif/esp_tinyusb: "3.0.0"
    ├── app/                    main.c（应用入口）、board.h（板级常量）
    ├── drivers/                imu_qmi8658 / lcd_st7789 / touch_cst816 / power_axp2101 / screen_timeout
    ├── ui/                     ui.c（PAGE_ORDER）、ui_font.c、ui_page_*.c、ui_settings_*.c、pc_stats.c
    ├── usb/                    TinyUSB 复合设备、CDC 日志与命令、HID 报告/变体、固件直传
    └── net/                    Wi-Fi（含 SCAN）、OTA（GitHub Release 资产直连）
```

### 引脚与地址（官方 `pin_config.h` + BSP，已逐项复核）

| 器件 | 引脚 / 地址 |
|---|---|
| LCD ST7789P 240×284 | DC=4 CS=5 SCLK=6 MOSI=7 RST=38 BL=40，SPI 24 MHz，`gap=0`、`invert_color(true)` |
| 触摸 CST816D | I²C `0x15`，RST=39，INT=13 |
| IMU QMI8658 | I²C `0x6B`，SDA=15 SCL=14，INT1=11 INT2=21；CTRL1=0x40 / CTRL2=0x23 (±8g→4096LSB/g) / CTRL3=0x53 / CTRL7=0x03 |
| PMIC AXP2101 | I²C `0x34`（与 IMU 共用 15/14） |
| RTC PCF85063 | I²C `0x51` |
| 按键 | BOOT=0，PWR=41 |

硬件参数唯一权威来源：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/

---

## 三、编译与烧录

本机环境：ESP-IDF **v6.1.0**，激活脚本在 `E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1`（工具链已从 C 盘迁至 E 盘）。必须走官方激活脚本，手设环境变量会缺 `ESP_IDF_VERSION` 报 semver 错误。

```powershell
. "E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
$env:PYTHONUTF8=1
$proj = "f:/WorkBuddy_Project/display-auto-rotate/Winsp32_Screen_Controler"
idf.py -C $proj build
```

`sdkconfig.defaults` 已写 `CONFIG_IDF_TARGET="esp32s3"`，不要再跑 `idf.py set-target`（会触发 fullclean）。

**关键配置**

| 位置 | 内容 |
|---|---|
| `main/idf_component.yml` | `espressif/esp_tinyusb: "3.0.0"`（2.4.0 及更早不兼容 IDF 6.1） |
| `sdkconfig.defaults` | `CONFIG_TINYUSB_HID_COUNT=1`、`CONFIG_TINYUSB_DEBUG_LEVEL=0`、`CONFIG_PARTITION_TABLE_TWO_OTA_LARGE` |
| `main/CMakeLists.txt` | `REQUIRES esp_tinyusb esp_driver_i2c esp_driver_spi esp_driver_ledc esp_driver_gpio esp_lcd esp_timer`（IDF 6.1 拆分了 driver） |
| `main/tusb_config.h` | 已删除；esp_tinyusb 3.0.0 自带同名文件，由 Kconfig 驱动。组件的 `descriptors_control.c` 强定义 `tud_descriptor_*_cb`，工程只能保留它没提供的 `tud_hid_descriptor_report_cb` |

### 重新烧录的坑（重要）

app 运行时 Type-C 枚举为 HID + CDC，**USB-Serial-JTAG（ROM 下载口）会消失**。每次重烧：

1. **按住 BOOT 键，重新插拔 Type-C**（或按住 BOOT 再按 RESET），设备管理器出现 `USB JTAG/serial debug unit`。
2. `idf.py -p COM3 flash`（COM 号按实际替换）。
3. `--after hard-reset` 在 ESP32-S3 上会卡在下载模式（`boot:0x23 (DOWNLOAD)`），必须补一次看门狗复位：
   ```powershell
   python -m esptool --chip esp32s3 -p COM3 --before no-reset --after watchdog-reset flash-id
   ```
   （`--after soft-reset` 只支持 ESP8266，别用。命令末尾串口消失属正常。）

### CDC 日志口

TinyUSB 接管 PHY 后 `idf.py monitor` 走不通 USB；v10 起固件是 CDC-ACM + HID 复合设备，`main/usb/cdc_log.c` 把 `esp_log` 钩到 CDC，8 KB 环形缓冲，主机打开串口（DTR 0→1）自动倾倒历史日志。用任意串口工具打开应用 CDC 口（115200），或：

```powershell
$sp = New-Object System.IO.Ports.SerialPort('COM4', 115200); $sp.DtrEnable = $true; $sp.Open()
```

工具：`tools/cdc_send.py`、`tools/read_cdc_log.py`、`tools/watch_rotation.ps1`。

---

## 四、HID 描述符与 Windows 合规（别再盲改）

Windows 侧能正常初始化这套 HID 传感器，依赖以下组合（前十二版从未同时具备）：

- 顶层 `Application(0x0001) → Physical(0x008A)`，ReportId(1)；Feature/Input 共用 ID；
- `Quaternion` 用 `Input(Data,Var,Abs) + ReportCount(4)`（白皮书 §3.3.21 的旧写法 `Data,Ary,Abs` 缺 UsageMin/Max，HID 解析器无法解析成数组）；
- 逻辑最大值 `0x0FFFFFFF`（不是 `0xFFFFFFFF`）；
- Feature selector 数组槽位策略 = value_mode 1（见第五节）。

由微软 hidtools / Waratah 1.9.0 校验定位，零 findings 的合规基线在 `.workbuddy/reference/hidtools/`，由 `tools/gen_variants.py` 生成描述符头文件（**勿手改**）。

`HID_DEFAULT_VARIANT = 4` 写死在 `main/usb/hid_report_variants.c`：变体号存 RTC 断电失效，冷启动必须重建为 V4。历史上 `'0'..'7'` 调试变体命令与 `sweep_variants.py` 已删除。

### `0x008F` Simple Orientation 的死路

8 变体扫测证明 `0x008F` 是**唯一**让类驱动 Code 10 的传感器；而 Windows 的 `SensorDataService` 启动后会自行派生 `Simple Device Orientation Sensor`。硬件不应再报该 usage。

---

## 五、Feature selector 槽位与数据流（2026-11-15 攻克）

**症状**：设备层全绿（4 devnode OK、WinRT 四对象在、`SensorPresent=1`），但 `GetCurrentReading()` 全 NULL、`ReadingChanged` 零事件。

**根因**：Feature 报告的 selector 槽位默认值全按下 `{1,1,1,1}`（白皮书"官方推荐值"）。Windows hidparse 的 `Unset` 清不掉已按下的槽，`HidP_SetUsages(0x840)` 找不到空槽 → `0xC0110007 (BUFFER_TOO_SMALL)`。真机 Intel ISH 设备上电槽位全为 0。

**修复**：交付默认 value_mode = 1（`{1,0,0,0}`，仅 Connection Type=PC Integrated 按下），固化在 `HID_DEFAULT_VALUE_MODE = 1u`。修复后 WPP trace 中 0007 = 0 次，manifest 1039 订阅成功，四传感器实时读数，SDO 实时跟随板子转动。

**附带坑**：CDC OUT 端点可能停摆（上位机 `WriteFile` 无限阻塞、读正常）。重启单个 HID 接口无效，必须重启整个复合设备：

```powershell
pnputil /restart-device "USB\VID_303A&PID_1014\183-V4"
```

---

## 六、OTA 与 Wi-Fi

### 分区与更新

`CONFIG_PARTITION_TABLE_TWO_OTA_LARGE`。从 v16 或更早的非 OTA 分区方案升级，**必须先 USB 全量烧录一次**（bootloader / partition table / ota_data / app），之后才可 OTA。

**手动触发流程**（v17.5.2 起固件删掉了 `ota_auto_task`，开机不自动检查/下载）：

1. 用户在屏幕「固件更新」页点「更新」，或 CDC 发 `OTA` / `u`；
2. GET `https://api.github.com/repos/fjkdashg/Winsp32_Screen_Controler/releases/latest`，比较 `tag_name`；
3. 找资产 `Winsp32_Screen_Controler.bin`（取其 `browser_download_url`），`esp_https_ota()` 直连下载写入备用 app 分区并显示进度；
4. 下载完成后用户点「重启」才切换。**失败不覆盖当前分区**；TLS 用 mbedTLS bundle 正常校验。
5. 从 v20.0.0 起，firmware/ 目录不再纳入仓库、jsDelivr CDN 回退已移除，OTA 仅走 GitHub Release 资产直连。

> **协作约束（2026-12-19 更新）**：BOOT + 插拔 Type-C 的物理烧录须先确认用户在场；OTA 与 CDC 直传更新可由 AI 自动执行（`VER` / `STATUS` 只读查询亦可）。

### CDC 命令

| 命令 | 作用 |
|---|---|
| `WIFI <ssid> <password>` | 保存 Wi-Fi 凭据到 NVS（命名空间 `sensorota`）并连接，密码不回显 |
| `OTA` / `u` | 手动触发 OTA 检查/下载 |
| `STATUS` | Wi-Fi / OTA 状态 |
| `VER` | 固件版本（由 `ESP_LOGI` 打印，读时需用原始行） |
| `HELP` / `?` | 全部命令 |
| `SCAN` | 扫描 2.4G AP，回传 `SCANBEGIN` / `AP <rssi> <chan> <ssid>` / `APEND` |
| `ROT <0..3>` / `SYS ...` | 屏幕方向上报 / PC 状态帧（内部联动） |
| `FLASH<size>` | CDC 固件直传：2048 B 分帧 + CRC16，逐帧 OK，收完比 SHA256 |

公开 Release 固件不含 Wi-Fi 密码。凭据只存设备 NVS。

---

## 七、屏幕 UI

顶层 4 页，滑动顺序固定 `-1 设置 → 0 时钟 → 1 传感器 → 2 PC 状态`，首尾循环（`main/ui/ui.c` 的 `PAGE_ORDER`，勿改回旧回卷）。

- **页 2（PC 状态）**：CPU / 内存 / GPU / 显存百分比 + 网速 `R收 W发` + 磁盘 `盘符 R读 W写`。PC 每秒发 9 字段 `SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw\n`（rx 在 tx 前，速率 0–9999 整数 MB/s）；固件静默缓存，3 s 无数据显示 WAIT。
- **设置页**：进入即重置到菜单视图；5 个子视图 0–4 = 菜单 / 网络 / 固件更新 / 屏幕显示 / 系统。
- 息屏超时可在设置页配置（30/60/120/300/600 秒 / 常亮），`SCREEN_TIMEOUT_MS=30000`；息屏期间 IMU 与 HID 上报照常。
- 字体：阿里妈妈普惠体 3 45 Light（`tools/gen_font_cn.py` 生成 `main/ui/font_cn.h`），返回符号 `⫷` 取 Segoe UI Symbol；**改中文文案必须先加 `UI_STRINGS` 再重新生成字库，否则豆腐块**。
- 界面审计：`tools/ui_preview_audit.py` → `ui_previews/` 与 `check_report.txt$，改 UI 后必跑。

---

## 八、版本与发布

固件版本由顶层 `CMakeLists.txt` 的 `project(... VERSION M.m.${VERSION_BUILD_STR})` 与 `version_build.txt` 定义（当前 **20.0.0**）。Windows 端采用**完全相同**的 `M.m.b` 规则（真源文件 `Winsp32_WindowsHost/version_major.txt` / `version_minor.txt` / `version_build.txt`，当前同为 **20.0.0**）。

| 字段 | 递增条件 | 固件操作 | Windows 端操作 |
|---|---|---|---|
| 构建序号 b | 每次成功构建 | CMake 读计数编入，`tools/bump_build.py` 链接后 +1 | csproj 读计数编入程序集，`Publish` 后 `bump_version.py build` +1 |
| 次版本 m | 新增功能，b 归 0 | `python tools/bump_version.py minor` | `python Winsp32_WindowsHost/tools/bump_version.py minor` |
| 主版本 M | 重大变更，m/b 归 0 | `python tools/bump_version.py major --major-confirm`（须人工确认） | `python Winsp32_WindowsHost/tools/bump_version.py major --major-confirm`（须人工确认） |

发布：编译 → 上传 `build/Winsp32_Screen_Controler.bin` 为 Release 资产 `Winsp32_Screen_Controler.bin` → 生成带版本 OTA 包、全量烧录包与 `SensorAutoRotateNet_vX.Y.Z.zip`，**全部只作为 GitHub Release 资产上传**（firmware/ 目录已从仓库移除、不再使用）→ 打 tag `vX.Y.Z`。`RELEASE_NOTES_*.md` 仅作 Release 资产，不入库。

> 已发布的历史 Release（如 v17.6.49）资产仍沿用旧名 `hid_sensor_183*`，用户已确认不做追溯修改。

---

## 九、排错清单

| 现象 | 原因 / 处理 |
|---|---|
| 屏全黑但串口有日志 | 背光 LEDC 没起来（查 `PIN_LCD_BL=40`）或 `gap` 不对（官方为 0） |
| 白屏 / 花屏 | `invert_color` 设反（官方为 `true`）或 SPI 时钟过高 |
| `QMI8658 not found` | probe 已依次试 0x6B / 0x6A；再看 PMIC 是否给 3.3 V |
| 加速度恒 0 | 查 `CTRL7=0x03`；**不要改 `CTRL1`**（0x40 已与官方 SensorLib 核对） |
| `CST816 no ACK` | 查 `TP_RST=39` 是否被占用 |
| Windows 看不到设备 | 确认用的是板子 Type-C（非 UART 转串口）；看 `Get-PnpDevice` 有无未知设备 |
| Code 10 | 描述符结构问题，见第四节；不要用 `0x008F` |
| 设备 OK 但无数据流 | Feature selector 槽位问题，见第五节 |
| CDC 写入超时 | OUT 端点停摆，整设备重启（`pnputil /restart-device`），见第五节 |
| 屏幕方向不对 | 固件是唯一判定者；检查板子物理贴向与 `imu_current_quad()`，不要去改 Win 端 offset |

---

## 十、参考与鸣谢

见仓库根 [`README.md`](../README.md) 的「引用与鸣谢」章节。硬件参数以 [微雪官方文档](https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/) 为唯一权威来源。

## 十一、许可

**无限制**（Unlicense / Public Domain Dedication），详见仓库根 [`LICENSE`](../LICENSE)。第三方组件与字体遵循各自原许可。
