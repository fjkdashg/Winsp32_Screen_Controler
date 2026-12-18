# Winsp32_Screen_Controler · 多屏互动助手

一块 ESP32-S3 小屏，既是 Windows 的**副屏**，也是 Windows 的**姿态输入设备**。

## 简介

本项目把微雪 **ESP32-S3-Touch-LCD-1.83** 开发板做成一个 USB 复合设备（HID + CDC）：

- **副屏**：1.83 寸屏显示时钟、Windows 资源占用（CPU / 内存 / GPU / 显存 / 网速 / 磁盘）、传感器姿态、网络与固件状态，触摸滑动切换页面。
- **输入**：板载 IMU 解算屏幕方向，由**固件唯一判定**设备方向，经 CDC 把 `ROT 0/1/2/3` 发给 Windows 端程序，程序只负责执行屏幕旋转。
- **联动**：Windows 端经 CDC 每秒上报硬件状态，并在托盘里提供 WiFi 配网与本地固件直传。

这样把「姿态判定」放在离传感器最近的固件里，Windows 端不做二次判断，避免两套逻辑互相打架（历史上曾出现"固件显示横屏、显示器被转成竖屏"的问题）。

> 当前固件与 Windows 端主版本均为 **20**（版本规则 M.m.b，固件 `20.0.0`、Windows 端 `20.0.0`）；最新公开发布为 **v20.0.0**（见 [Releases](https://github.com/fjkdashg/Winsp32_Screen_Controler/releases)）。

---

## 主要功能

### 1. 作为 Windows 副屏

| 页面 | 内容 |
|---|---|
| 时钟（默认首页） | 七段数码管风格时钟，小时 `#f0f0f4` / 分钟 `#d6ecf0` / 背景 `#161823` |
| 传感器 | 姿态象限、重力三轴、稳定状态、方向指示条、距息屏倒计时 |
| PC 状态 | CPU / 内存 / GPU / 显存 百分比，网速 `R收 W发`，磁盘 `盘符 R读 W写`；3 秒无数据显示 WAIT |
| 设置 | 网络信息 / 固件更新 / 屏幕显示 / 系统（共 5 个子视图） |

### 2. 联动控制 Windows 屏幕旋转

- 固件 `imu_current_quad()` 解算四象限，带迟滞与稳定计数，稳定后主动发 `ROT <quad>`；PC 发 `SYS` 帧时也会应答一次（双保险）。
- Windows 端 `SensorAutoRotateNet.exe` 收到 ROT 后直接调用 `ChangeDisplaySettingsExW`，quad 与 DMDO 索引同序（0/1/2/3 → 0°/90°/180°/270°），**不做 offset 修正**。
- 向左滑动进入设置页，向右滑动回到时钟页；首尾循环。

### 3. 配网与固件更新

- **WiFi同步**：由设备执行 `SCAN` 扫描附近 2.4G AP 并回传，Windows 托盘窗口显示 `SSID [信号, 信道]`，选网络、输密码后经 CDC 写入设备 NVS（不依赖 Windows 位置权限，不保存 Windows 网络密码）。
- **本地固件更新**：Windows 托盘选择本地 `.bin`，经 CDC 分帧直传备用 OTA 分区，逐帧 CRC16 + 全包 SHA256 校验，失败不变砖。
- **屏幕 OTA**：设置页「固件更新」由用户手动触发，直接从 GitHub Release 资产下载 `Winsp32_Screen_Controler.bin`（无 CDN 回退）。**开机不自动检查/下载**，下载完成后必须由用户点「重启」才生效。

### 4. 触摸与息屏

- CST816D 电容触摸，支持页面左右滑动、设置页上下滚动、返回按钮点按。
- 息屏超时可在设置页选 30/60/120/300/600 秒或常亮；触碰唤醒；息屏期间 IMU 采样与 HID 上报照常。

---

## 硬件信息

| 项 | 规格 / 引脚 |
|---|---|
| 主控 | ESP32-S3，240 MHz，8 MB PSRAM + 16 MB Flash，Type-C 为原生 USB（可枚举 HID + CDC） |
| LCD | ST7789P 240×284，SPI 24 MHz，`DC=4 CS=5 SCLK=6 MOSI=7 RST=38 BL=40` |
| 触摸 | CST816D，I²C 地址 `0x15`，`RST=39 INT=13` |
| IMU | QMI8658，I²C 地址 `0x6B`，`SDA=15 SCL=14 INT1=11 INT2=21`（CTRL1=0x40 / CTRL2=0x23 / CTRL3=0x53 / CTRL7=0x03） |
| PMIC | AXP2101，I²C 地址 `0x34`（与 IMU 共用 15/14） |
| RTC | PCF85063，I²C 地址 `0x51` |
| 按键 | `BOOT=0`，`PWR=41` |

**硬件资料（参数以此为准）**

- 官方文档：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/
- 官方原理图：https://www.waveshare.net/w/upload/6/6a/ESP32-S3-Touch-LCD-1.83-schematic.pdf
- 官方示例：https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.83
- 官方 BSP：https://components.espressif.com/components/waveshare/esp32_s3_touch_lcd_1_83

---

## 使用手册

### 硬件端功能手册

| 操作 | 结果 |
|---|---|
| 左右滑动 | `-1 设置 → 0 时钟 → 1 传感器 → 2 PC 状态`，首尾循环（2 左滑回 -1，-1 右滑回 2） |
| 设置页上下滑动 | 全屏滚动菜单与网络信息，内容跟随手指方向 |
| 点击 `⫷` | 返回上一级 |
| 网络信息 | 显示 SSID / IP / 掩码 / 网关 / DNS / 信号强度，**不显示密码** |
| 屏幕显示 | 设置息屏超时（30/60/120/300/600 秒 / 常亮），点选即生效并写入 NVS |
| 系统 | 固件版本、重启设备、写入模式 |
| 固件更新 | 用户点「更新」后下载，显示进度；完成后出现「重启」按钮 |
| 触摸唤醒 | 息屏期间任意触摸点亮屏幕并重置计时 |

CDC 调试口命令（115200）：`HELP` / `?`、`STATUS`、`VER`、`WIFI <ssid> <password>`、`OTA` 或 `u`、`SCAN`、`ROT`（内部应答）、`SYS`（PC 状态帧）、`FLASH<size>`（固件直传）。

### Windows 端功能手册

下载 Release 中的 `SensorAutoRotateNet_v20.0.0.zip`，解压后运行 `SensorAutoRotateNet.exe`（单文件 + 几个 WPF 原生伴随 dll 必须同目录）。托盘「显示状态」窗口首行会显示 Win 程序版本号。

**托盘菜单**

| 菜单项 | 作用 |
|---|---|
| 状态 | 显示当前固件报告方向与 PC 上报状态 |
| WiFi同步 | 读取设备扫描的 2.4G 列表，选 SSID、手动输密码后写入设备 NVS |
| 本地固件更新 | 原生文件选择框选 `.bin`，默认目录记忆上次选择（初始 `E:\Cmaker`），经 CDC 直传并等待重启 |

**命令行入口**（便于自动化与排障）

```powershell
SensorAutoRotateNet.exe --selftest <out>       # CRC/姿态/SYS/端口自检
SensorAutoRotateNet.exe --diag <out>           # 连续采样姿态诊断
SensorAutoRotateNet.exe --flash <bin>          # 后台 CDC 直传，进度写 flash_cli_status.txt
SensorAutoRotateNet.exe --wifi-scan <out>      # 触发设备 SCAN 并输出结果
SensorAutoRotateNet.exe --test-picker          # 隔离测试文件选择框
```

**配置与日志**：`%LOCALAPPDATA%\SensorAutoRotate\`（`config.json` / `log.txt`）。

> 注意：固件是方向的唯一判定者，Windows 端**不需要也不应该**再设置 `angle_offset`。

---

## 初始化

### 1. 新设备全量烧录

1. 从 [Releases](https://github.com/fjkdashg/Winsp32_Screen_Controler/releases) 下载 `Winsp32_Screen_Controler_v20.0.0_full_flash.zip`（历史 v17.6.49 及更早 Release 沿用旧名 `hid_sensor_183*`，不做追溯修改）。
2. **按住 BOOT 键再插拔 Type-C**，进入 ROM 下载模式（设备管理器出现 `USB JTAG/serial debug unit`）。
3. 用 ESP-IDF 工具烧录 bootloader / partition-table / ota_data / app：
   ```powershell
   . "E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
   idf.py -C "Winsp32_Screen_Controler" -p COM3 -b 460800 flash
   ```
4. ESP32-S3 上 `--after hard-reset` 会停在下载模式，烧完补一次看门狗复位让 ROM 从 flash 启动：
   ```powershell
   python -m esptool --chip esp32s3 -p COM3 --before no-reset --after watchdog-reset flash-id
   ```
   （COM 号按设备管理器实际值替换；应用启动后 CDC 口为另一个 COM 号。）

> 若从 v16 或更早的单分区方案升级，必须先做这一次全量烧录（分区表改为 `TWO_OTA_LARGE`），之后才能 OTA。

### 2. 首次配网

公开 Release 固件**不含 Wi-Fi 密码**。运行 Windows 端，托盘 →「WiFi同步」→ 选择 SSID → 输入密码 → 写入设备 NVS，之后开机自动连接。

### 3. 后续更新（二选一）

- 已装 Windows 端：托盘「本地固件更新」选本地 `.bin` 直传，成功自动重启。
- 屏幕端：设置 → 固件更新 → 用户点「更新」→ 下载完成后用户点「重启」。

---

## 开发

### 工程目录介绍

| 路径 | 内容 |
|---|---|
| `Winsp32_Screen_Controler/` | 固件主工程（ESP-IDF v6.1，源码按 `app/drivers/ui/usb/net` 分模块） |
| `host/SensorAutoRotateCSharp/` | Windows 端 C#/.NET 8 WinForms 源码（`Cdc/` `Config/` `Hardware/` `Ui/`） |
| `firmware/` | 本地打包暂存目录（**不入库**；固件与 Win 端资产一律作为 GitHub Release 资产分发） |
| `tools/` | 字库生成 `gen_font_cn.py`、界面预览审计 `ui_preview_audit.py`、CDC 发送/读日志与旋转观察脚本 |
| `ui_previews/` | 全部界面预览 PNG 与 `check_report.txt` |
| `01-项目经验总结.md` | Windows Sensor HID 合规要点、排障经验、UI 迭代记录 |
| `CSharp迁移方案.md` | C# 端迁移细节与协议对照 |
| `【废弃】/` | 历史方案、Python 旧版与旧资产（仅存档，不参考） |

固件源码模块：

```
Winsp32_Screen_Controler/main/
├── app/        main.c、board.h（板级常量、SCREEN_TIMEOUT_MS=30000）
├── drivers/    imu_qmi8658、lcd_st7789、touch_cst816、power_axp2101、screen_timeout
├── ui/         ui.c（PAGE_ORDER）、ui_font.c、ui_page_*.c、ui_settings_*.c
├── usb/        TinyUSB 复合设备、HID 报告与变体、CDC 日志与命令解析
└── net/        Wi-Fi 管理（含 SCAN）、OTA（GitHub Release 资产直连）、CDC 固件写入
```

Windows 端模块：`TrayApp.cs`（托盘与状态循环）、`Program.cs`（CLI 与启动）、`Cdc/`（串口、帧协议、SHA、WiFi、固件直传）、`Hardware/`（屏幕旋转、系统指标）、`Ui/`（WinForms 对话框）、`Config/`（配置持久化）、`SelfTest.cs`（自检）。

### 开发环境

| 组件 | 版本 / 位置 |
|---|---|
| ESP-IDF | v6.1.0，框架 `E:\.espressif\v6.1\esp-idf` |
| ESP-IDF 工具链 | `E:\.espressif\tools`（cmake 4.0.3 / ninja 1.12.1 / xtensa-esp-elf 15.2.0 / esp-clang / python venv） |
| .NET SDK | 8，`E:\dotNet_SDK_8`（不在 PATH，构建时用绝对路径） |
| Python | `E:\Python313`（生成字库、界面审计、辅助脚本） |
| 组件 | `espressif/esp_tinyusb 3.0.0`（`managed_components/` 随仓库可离线构建） |

> **必须走官方激活脚本** `. "E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"`；手设环境变量会缺 `ESP_IDF_VERSION` 等导致 semver 报错。若当前会话禁止运行脚本，用 `powershell -ExecutionPolicy Bypass`。

### 构建相关

```powershell
# 固件
. "E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
$env:PYTHONUTF8=1
idf.py -C "Winsp32_Screen_Controler" build

# Windows 端（发布单文件）
& "E:\dotNet_SDK_8\dotnet.exe" publish "host/SensorAutoRotateCSharp/SensorAutoRotate.csproj" `
  -c Release -r win-x64 --self-contained true `
  -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true -o bin/publish

# 字库与界面预览
E:\Python313\python.exe tools/gen_font_cn.py
E:\Python313\python.exe tools/ui_preview_audit.py
```

**改动 UI 中文文案务必**：先把新字加入 `UI_STRINGS` → 重新生成 `main/ui/font_cn.h` → 再编译，否则显示豆腐块。

**版本号规则**（主版本.次版本.构建序号）：固件与 Windows 端采用**完全相同**的 `M.m.b` 规则，可独立递增。

| 字段 | 递增条件 | 固件操作 | Windows 端操作 |
|---|---|---|---|
| 构建序号 b | 每次成功构建自动 +1 | CMake 读 `version_build.txt` 编入固件，`tools/bump_build.py` 链接后 +1 | csproj 读 `version_build.txt` 编入程序集，`Publish` 后 `tools/bump_version.py build` +1 |
| 次版本 m | 新增功能，b 归 0 | `python Winsp32_Screen_Controler/tools/bump_version.py minor` | `python host/SensorAutoRotateCSharp/tools/bump_version.py minor` |
| 主版本 M | 重大方案变更，m/b 归 0 | `python Winsp32_Screen_Controler/tools/bump_version.py major --major-confirm`（须人工确认） | `python host/SensorAutoRotateCSharp/tools/bump_version.py major --major-confirm`（须人工确认） |

- 固件版本真源文件：`Winsp32_Screen_Controler/version_build.txt` + `CMakeLists.txt` 中的 `project(... VERSION M.m.${VERSION_BUILD_STR})`。
- Windows 端版本真源文件：`host/SensorAutoRotateCSharp/version_major.txt` / `version_minor.txt` / `version_build.txt`，由 csproj 注入 `AssemblyVersion` / `FileVersion` / `InformationalVersion`，托盘「显示状态」可见。
- 两端当前均为 **20.0.0**。

**发布流程**：更新版本 → 编译固件与 Win 程序 → 在本地 `firmware/` 打包 → 把 `Winsp32_Screen_Controler.bin`、`Winsp32_Screen_Controler_vX.Y.Z_ota.bin`、`Winsp32_Screen_Controler_vX.Y.Z_full_flash.zip`、`SensorAutoRotateNet_vX.Y.Z.zip` 全部作为 **GitHub Release 资产**上传（`firmware/` 目录本身不入库、不再使用）→ 打 tag `vX.Y.Z`。OTA 按 tag 判断版本、仅走 Release 资产直连；`RELEASE_NOTES_*.md` 仅作 Release 资产，不入库。

**协作约束**：每次构建 Windows 端后必须杀旧实例并重启、确认进程存活；需要用户物理操作（转板、按键、插拔）必须先确认用户在场；AI 助手禁止主动触发 OTA（只允许 `VER` / `STATUS` 只读查询）。

---

## 引用与鸣谢

本项目站在以下项目与资料的肩膀上，谨致谢意：

| 来源 | 用途 |
|---|---|
| [微雪电子 ESP32-S3-Touch-LCD-1.83 官方文档与示例仓库](https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/) | 硬件参数、原理图、引脚定义、QMI8658 / AXP2101 寄存器与初始化参考、显示与触摸参数 |
| [微雪官方 BSP `esp32_s3_touch_lcd_1_83`](https://components.espressif.com/components/waveshare/esp32_s3_touch_lcd_1_83) | SPI 24 MHz、RGB 16bpp、`invert_color(true)`、`gap=0` 等显示配置 |
| [Espressif ESP-IDF](https://github.com/espressif/esp-idf) 与 [esp_tinyusb](https://components.espressif.com/components/espressif/esp_tinyusb) / [TinyUSB](https://github.com/hathach/tinyusb) | 固件框架、USB 复合设备（HID + CDC）实现 |
| Microsoft《Sensor HID Class Driver》《HID Sensors Usages》白皮书、HID Usage Tables 与 [hidtools / Waratah](https://github.com/microsoft/hidtools) | HID 传感器描述符的合规基线、校验方法与问题定位 |
| Linux 内核 `hid-sensor-ids.h` | HID Sensor Page usage 数值定义参考 |
| 阿里妈妈普惠体 3 45 Light | 界面中文点阵字库 |
| Microsoft Segoe UI Symbol | 返回符号 `⫷`（U+2AF7）字形 |

第三方组件与字体仍遵循各自原作者的许可；鸣谢不构成对第三方权利的转让。

---

## 许可

**无限制**：本项目代码可自由使用、复制、修改、合并、发布、分发、再许可和/或出售，无需署名，详见仓库根目录 [LICENSE](LICENSE)（Unlicense / Public Domain Dedication）。软件按"原样"提供，不作任何担保。
