# display-auto-rotate 长期笔记（精简整合 2026-12-19）

## 项目概览
ESP32-S3-Touch-LCD-1.83 + Windows 托盘端，实现「按姿态自动旋转 PC 屏幕」。
硬件权威资料：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/ （离线副本 `.workbuddy/reference/`）。
LCD ST7789P 240×284；QMI8658 0x6B；CST816D 触摸 0x15；AXP2101 0x34；PCF85063 0x51；8MB PSRAM + 16MB Flash。
新机交接先读 `00-交接说明.md` → `01-项目经验总结.md`。

## ★ Windows 端：C#/.NET 8（2026-12-18 起在用）
- 项目 `host/SensorAutoRotateCSharp/`，WinForms + CsWinRT，TFM `net8.0-windows10.0.19041.0`
  自动投影 `Windows.Devices.Sensors.Accelerometer`，**勿手动引 Microsoft.Windows.SDK.NET.Ref（NU1213）**。
- SDK 在 `E:\dotNet_SDK_8`（不在 PATH，构建用绝对路径）。发布：
  `dotnet publish -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true -o bin/publish`
  → `SensorAutoRotateNet.exe`（71MB + 几个 WPF 原生伴随 dll 必须同目录）。图标 EmbeddedResource。
- 旧 Python 版 `host/SensorAutoRotate/` 保留作对照/回退，互斥量与自启动键不同、可并存；C# 版不自动注册自启动。
- **当前旋转判定（Win 端自身判定）**：WinRT 加速度计读 g → `config.json` 双标定 g0/g90 →
  θ=atan2(g·g90,g·g0)；近水平(hypot<0.45)保持、扇区 ±25° 迟滞 + 3 次稳定才转；
  转屏 = ChangeDisplaySettingsExW（DMDO 索引 0-3，勿传度数）。
  `angle_offset` 已由 0 改为 -90 修正横屏误转。**方向不对先跑 `--diag` 看重力落哪个轴，再 ±90 调 offset，勿动 g0/g90。**
- 配置/日志：`%LOCALAPPDATA%\SensorAutoRotate\`（config.json / log.txt）。
- 自检 `--selftest <out>`、`--diag <out>`（12 次实时姿态）、`--test-picker`（隔离测文件框）。
- **血坑**：绝不要用 `Opacity=0`/1×1 隐藏窗口当 `OpenFileDialog.ShowDialog(owner)` 的 owner → AppHangB1 强关；
  托盘弹文件框用无参 `ShowDialog()`。防重入用菜单项 `Enabled=false`，**不要用 `_flashBusy`/Interlocked**。
- HID Feature 保活本机拿不到（MI_02 GetPreparsedData GLE=1168，WinRT 独占），不影响 CDC 写/页面2 数据。
  `SP_DEVICE_INTERFACE_DETAIL_DATA_W` 路径偏移 = 4（误用 8 致 CreateFile GLE=123）。

## 固件与构建
- 源码 `hid-sensor-1.83/`；版本由顶层 CMakeLists.txt `project(... VERSION x.y.z)` 定义。
- ESP-IDF v6.1.0 官方激活脚本；`managed_components/` 随包可离线编译；别跑 set-target/fullclean。
- 增量编译设 `IDF_PATH` / `IDF_PYTHON_ENV_PATH` / `ESP_IDF_VERSION=6.1` + PATH（ccache 子目录 PATH 陷阱见 2026-11-17 日志）。
- 重烧：BOOT+插拔进 ROM（COM3）→ `idf.py flash` → `esptool --before no-reset --after watchdog-reset flash-id`；
  应用 CDC=COM4（新机 COM 号以 `Get-PnpDevice -Class Ports` 实测）。
- 分区表 `CONFIG_PARTITION_TABLE_TWO_OTA_LARGE`；v16→v17 升级须先 ROM 全量烧一次。

## 关键结论（勿推翻）
- **Windows Sensor HID Code 10 已解决**：不要提供 0x008F Simple Orientation（8 变体扫测唯一失败源，Windows 会自行派生 SDO）。
- **0xC0110007 BUFFER_TOO_SMALL 根因**：feature 报告 selector 槽位非 0 → hidparse 清不掉 → HidP_SetUsages(0x840) 失败。
  修复 = CDC 发 `'v'` 切 value_mode 1（{1,0,0,0}）+ 整设备重启（`pnputil /restart-device "USB\VID_303A&PID_1014\183-V4"`）。
  修复后 WinRT 四传感器（Accel/Gyro/Inclino/Orientation）全部实时读数。
- **固件加速度轴映射与板子物理姿态差 90°**：平放时重力落 HID X 轴（g≈(0.99,-0.06,-0.07)），SDO 卡 Rot180/Rot270 边界抖动，
  对本板不可靠；Win 端靠 g0/g90 标定绕开。深层轴映射根治仍是待办。
- 待办：① 四元数 Q14 缩放错（-163.84 应 ±1）、Inclinometer 值可疑；② 复测 SET_REPORT；③ 换 Tablet 形态机器验证完整自动旋转。

## UI 页面编号（v17.6.x，2026-12-17 定稿）
- 顶层 4 页，滑动顺序固定 **-1 设置 → 0 时钟（默认）→ 1 传感器 → 2 PC 状态**，首尾循环。
  顺序表在 `main/ui/ui.c` 的 `PAGE_ORDER`，勿改回旧 0→1→-1 回卷。
- 页面 2 = Windows 硬件占用：`main/ui/ui_page_2.c` + `main/ui/pc_stats.c`，4 百分比行（CPU/内存/GPU/显存）
  + 网速 `R收 W发` + 磁盘 `盘符 R读 W写`；无虚拟内存/底部文字。
- PC 每秒经 CDC 发 9 字段 `SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw\n`：前 4 项 0~100，rx 在 tx 前，
  rx/tx/dr/dw 为 0~9999 整数 MB/s（磁盘=PDH Disk Read/Write÷1MiB，读写和选 Top1，盘符单字母大写）。
  固件静默解析缓存，3s 无数据显示 WAIT。C# 端在 `Hardware/SystemMetrics.cs`。
- 进入 -1 页重置到 SETTINGS_MENU。设置页 5 子视图 0~4：菜单/网络/固件更新/屏幕显示/系统。

## 固件更新通道
- ① ROM 全量烧录（BOOT+插拔，COM3，bootloader/分区表/ota_data/app 全写）；
  ② CDC 直传（免按键，COM4，只写 app 到备用 OTA 分区）。
- CDC 直传协议（`main/net/ota_cdc.c`）：`FLASH<size>` → 2048B 分帧带 CRC16 → 逐帧 OK →
  收完比 SHA256 → FLASHOK 重启。写备用分区、校验不过不切启动，失败不变砖；上限 2MB。
- **SHA bug**：旧固件 `ota_cdc_request()` 未调 `sha256_init()`，设备用全 0 初值算 SHA；
  C# `FirmwareTransfer.Sha256ZeroInit()` 双校验兼容；源码已补 `sha256_init(&s_cdc.sha);`（新固件已编译、待烧录）。
- PC 托盘**只有「本地固件更新」一个入口**（用户要求去掉网络检查/下载，勿恢复）。C# 版用原生 OpenFileDialog，
  默认目录读 `config.json` 的 `last_firmware_dir`（初始 `E:\Cmaker`），选完保存上次文件夹。
- **每次构建 Windows 端后必须立即杀旧实例并重启、确认进程存活**（用户指定；构建无需物理配合）。
- **凡需用户物理操作（转板/按键/插拔）必须先提问确认在场、得到「开始」再启动监听**，严禁先启动再等人。
- 抓 CDC 日志先弹本机日志窗口（`E:\Python313\python.exe tools\cdc_viewer.py COM4`；沙箱 python 无 tkinter）；
  串口脚本必须带心跳打印（沙箱杀长时间无输出前台进程）。

## ★ 方向判定权已移交固件（2026-12-19，勿回退）
- **架构**：固件是屏幕方向的唯一判定者（s_quad，带迟滞+稳定计数），经 CDC 发 `ROT <quad>`
  （0/1/2/3=0/90/180/270°）；Win 端 C# **只执行不判定**——收到 ROT 直接 DisplayRotation.Apply。
  Win 端旧的 WinRT 加速度计 + PoseClassifier + angle_offset 判定链已从 TrayApp 移除
  （相关类文件保留作诊断/自检用）。**quad→DMDO 直接同索引映射，实机验证正确，无需 offset。**
- 固件触发点：`main.c` quad 稳定变化时主动发；`cdc_log.c` 收到 SYS 帧时应答发（双保险）。
  新增 `imu_current_quad()`。固件版本 v17.6.46。
- Win 端 `--flash <bin>` 命令行入口（Program.cs DoFlashCli）：后台 CDC 直传、进度写
  `flash_cli_status.txt`、不弹框。**CDC 直传首次实机成功**（570帧/1.17MB 全ACK，SHA 全0初值兼容放行）。
- 坑集：① 直传前须确认无旧 Python 版 SensorAutoRotate.exe 占 COM4（会 Access Denied）；
  ② VER 应答是 ESP_LOGI 打印的，读版本必须用 ReadRawLine 而非 ReadReplyLine，否则误报失败；
  ③ 抓 CDC 日志的 python 脚本独占 COM4 会与 C# 冲突，验证联动时别同时开。
- 实机验证：转板子 4 次方向联动全部正确（Q3/Q0/Q1/Q0 对应显示器 270/0/90/0°）。

## 中文字库 / 字体
- 字体：阿里妈妈普惠体 3 45 Light，主路径（用户指定）`F:\ComputerInit\AlibabaPuHuiTi-3-45-Light\AlibabaPuHuiTi-3-45-Light.ttf`；
  返回符号 `⫷` 用 `C:\Windows\Fonts\seguisym.ttf`。
- `tools/gen_font_cn.py`（FONT_PATH 硬编码）读 `UI_STRINGS` 生成 `main/ui/font_cn.h`，须用 `E:\Python313\python.exe` 跑。
- **【流程约定】改任何 UI 中文文案必须先把新字加进 UI_STRINGS 并重新生成 font_cn.h 再编译，否则豆腐块**。
- 校验 `tools/ui_preview_audit.py`（改 UI 后必跑），产物 `ui_previews/`；屏宽 240px，长文本按最坏宽度核算。

## 其他约定
- 引脚/寄存器/显示参数改动先回官方文档核对再改 `board.h` 并同步注释。
- `SCREEN_TIMEOUT_MS=30000`（用户指定）。
- 项目已打包 `display-auto-rotate-migration-20261114.zip`；大量诊断细节在 `01-项目经验总结.md`
  及各日日志 `.workbuddy/memory/YYYY-MM-DD.md`（尤其 11-14/11-15/11-17）。
