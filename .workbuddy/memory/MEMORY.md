# display-auto-rotate 长期笔记（精简整合 2026-12-19）

> 索引：**构建/编译/工具链/烧录/发布**详见同目录 `BUILD-TOOLS.md`（唯一权威，最新有效版）；
> 本文件侧重架构约定、关键坑与 UI 杂项。历史过程见 `YYYY-MM-DD.md`（只读追溯）。

## 环境与路径
- 固件框架 `E:\.espressif\v6.1\esp-idf`；工具链 `E:\.espressif\tools`（2026-12-19 由 `C:\Espressif\tools` 与 `C:\Users\Ander\.espressif\tools` 合并迁移，源目录已永久删除，C 盘释放 13.31GB）。
- 激活：PowerShell 点源 `E:\.espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1`（执行策略受限时 `-ExecutionPolicy Bypass`）；`idf.py --version` = ESP-IDF v6.1，gcc/xtensa 15.2.0，CMake 4.0.3。
- Windows 端 .NET SDK `E:\dotNet_SDK_8`（不在 PATH）；固件源码 `Winsp32_Screen_Controler/`；旧 Python 端归档在 `【废弃】/host/SensorAutoRotate_python/`。

## 架构约定（勿回退）
- 固件是屏幕方向唯一判定者：quad 稳定后经 CDC 发 `ROT <0..3>`（0/90/180/270°），C# 端 `DisplayRotation.Apply` 只执行，同索引映射 DMDO，无需 offset；WinRT 旧判定链已移除。
- 顶层页面顺序 `-1设置→0时钟→1传感器→2PC状态`（`PAGE_ORDER` 在 `main/ui/ui.c`）；设置页 5 子视图 0~4。
- 页面 2 = CPU/内存/GPU/显存/网速/磁盘；CDC 9 字段 `SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw\n`（rx 在 tx 前，3s 无数据显示 WAIT）。
- PC 托盘只有「本地固件更新」（原生无参 `OpenFileDialog`，默认目录 `last_firmware_dir` 初值 `E:\Cmaker`）和「WiFi同步」（设备 SCAN 2.4G）；勿恢复网络下载。
- 每次构建 Windows 端后杀旧实例并重启确认进程存活；BOOT+插拔 Type-C 物理烧录须确认用户在场，OTA/CDC 更新可自动执行（2026-12-19 更新）。

## 关键坑与结论
- HID：勿提供 0x008F Simple Orientation（唯一 Code 10 源）；selector 槽位非 0 致 0007，需 `'v'` 切 value_mode1 + 整设备重启。`SP_DEVICE_INTERFACE_DETAIL_DATA_W` 路径偏移=4。
- 本地更新：先无参 `ShowDialog()` 取 bin 再拿 CDC 租约；防重入用菜单 `Enabled=false`，禁用 `_flashBusy`/Interlocked；隐藏窗口当 owner 会 AppHangB1。
- CDC 直传：写备用 OTA 分区、2048B 分帧 CRC16、SHA256 校验，失败不变砖，2MB 上限；旧固件全 0 初值 SHA 由 C# `Sha256ZeroInit()` 兼容。直传前确认 COM4 无旧进程占用；VER 用 ReadRawLine。
- 重烧：BOOT+插拔进 ROM(COM3) → `idf.py flash` → esptool `--before no-reset --after watchdog-reset flash-id`；应用 CDC=COM4。
- 待办：四元数 Q14 缩放、Inclinometer 值、Tablet 形态机器验证。

## UI / 字体 / 杂项
- 字体：阿里妈妈普惠体 3 45 Light（`F:\ComputerInit\AlibabaPuHuiTi-3-45-Light\AlibabaPuHuiTi-3-45-Light.ttf`），符号 `seguisym.ttf`；改中文文案先加 `UI_STRINGS` 跑 `tools/gen_font_cn.py`（`E:\Python313\python.exe`）再编译；改 UI 后跑 `tools/ui_preview_audit.py`。
- `SCREEN_TIMEOUT_MS=30000`；引脚/寄存器先核对官方文档再改 `board.h`。
- 细节见 `01-项目经验总结.md` 与 `.workbuddy/memory/YYYY-MM-DD.md`。
