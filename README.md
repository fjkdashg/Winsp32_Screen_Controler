# display-controler / 显示器方向自动跟随

ESP32-S3-Touch-LCD-1.83 做成 **USB HID 传感器**，让 Windows 识别设备方向并自动旋转屏幕；
板载 1.83 寸屏实时显示姿态，支持触摸唤醒与息屏。

当前源码/发布版本 **v17.6.49**（本机上次 USB 烧录为 v17.6.49）。支持 **Wi-Fi + GitHub Releases OTA**（下载失败回退
jsDelivr CDN），但 **OTA 更新只由用户手动触发**（屏幕「固件更新」页或 CDC `OTA` 命令），
固件不再开机自动检查/下载。左右滑动进入设置页，可查看网络信息（SSID/IP/掩码/网关/DNS/
信号强度）、屏幕显示、系统、固件更新，并全屏触摸上下滑动滚动菜单与网络信息页。
时钟页采用七段数码管风格，小时 `#f0f0f4` / 分钟 `#d6ecf0` / 背景 `#161823`。

## 硬件与厂商链接

| 项 | 链接 |
|---|---|
| 硬件 | 微雪 **ESP32-S3-Touch-LCD-1.83-EN**（SKU 32791） |
| 厂商产品页 | https://www.waveshare.net/shop/ESP32-S3-Touch-LCD-1.83.htm |
| 官方文档 | https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/ |
| 官方原理图 | https://www.waveshare.net/w/upload/6/6a/ESP32-S3-Touch-LCD-1.83-schematic.pdf |

---

## 目录

| 路径 | 说明 |
|---|---|
| `hid-sensor-1.83/` | 当前主工程（ESP-IDF v6.1.0，TinyUSB HID + CDC，Wi-Fi/OTA），源码按 `app/drivers/ui/usb/net` 分模块 |
| `firmware/` | 固件发布包归档（仓库内最新为 v17.6.49） |
| `host/SensorAutoRotateCSharp/` | Windows 端自动旋转代理源码（C#/.NET 8 WinForms，当前版本）；exe 走 Release 资产分发，不入库 |
| `tools/` | `gen_font_cn.py`（点阵字库生成）、`ui_preview_audit.py`（全界面预览审计）与 CDC 调试工具 |
| `ui_previews/` | 全部界面预览 PNG、拼图与 `check_report.txt` |
| `01-项目经验总结.md` | Windows Sensor HID 合规要点、排障经验与 v17.6.x UI 迭代记录 |
| `【废弃】/` | 历史方案、旧板卡工程、旧版本资产与过时文档（仅存档，勿参考） |
| `.codebuddy/`, `.workbuddy/memory/` | 项目记忆、技术决策与进度 |

---

## 快速开始

### 1. 首次烧录 / 本机开发烧录

从源码全量烧录（本机 ESP32-S3 端口为 `COM3`，按实际替换）：

```powershell
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
idf.py -C "hid-sensor-1.83" -p COM3 -b 460800 flash
```

首次从非 `TWO_OTA_LARGE` 分区方案迁移时，需先全量烧录 Release 的
`hid_sensor_183_v17.6.0_full_flash.zip`（bootloader / partition-table / ota_data_initial / app）。
按住 BOOT 再插拔 Type-C 进入下载模式。

### 2. 配置 Wi-Fi（仅首次）

公开 Release 固件**不包含 Wi-Fi 密码**。请运行 `SensorAutoRotateNet.exe`，右键托盘图标选择
**WiFi同步**，在弹出的窗口中选择 SSID 并手动输入密码，程序会通过 CDC 口把配置写入设备 NVS。
成功后设备开机自动连接该 Wi-Fi。

### 3. OTA 更新（仅用户手动触发）

- **固件不会开机自动检查/下载 OTA**；v17.5.2 起已移除 `ota_auto_task`。
- 用户可在屏幕「固件更新」页点「更新」，或在 CDC 口发送 `OTA` / `u` 手动触发。
- 检查逻辑：读取最新 Release 的 `tag_name`，与当前固件版本比较；发现新版本则下载资产
  `hid_sensor_183.bin`，写入备用 app 分区，下载完成后需用户点「重启」才生效。
- 失败不会覆盖当前运行分区，保持旧版本可用。
- **AI 助手禁止主动触发任何 OTA**（仅允许 `VER` / `STATUS` 只读查询）。

CDC 口输入 `HELP` 或 `?` 查看全部命令，`STATUS` 查看 Wi-Fi/OTA 状态。

---

## Windows 端程序

`SensorAutoRotateNet.exe` 是当前已验收的自动旋转代理（通过 Release 资产分发，不入库）。
源码在 `host/SensorAutoRotateCSharp/`（C#/.NET 8 WinForms + CsWinRT）。

**架构要点**：
- 屏幕方向由**固件唯一判定**：固件通过 CDC 发 `ROT 0/1/2/3`，Win 端收到后直接执行
  `ChangeDisplaySettingsExW`，不再自行判定（避免两套判定打架）。
- 每秒经 CDC 上报 PC 硬件占用（CPU/内存/GPU/显存/网速/磁盘），固件页面 2 显示。
- **WiFi同步**：让设备执行 `SCAN` 命令扫描附近 2.4G 网络并回传，选择 SSID 输入密码后
  经 CDC 写入固件 NVS，不读取也不保存 Windows 网络密码（不依赖 Windows 位置权限）。
- **本地固件更新**：选本地 .bin 经 CDC 直传备用 OTA 分区，校验失败不变砖。
- 旧 Python 版已归档到 `【废弃】/host/SensorAutoRotate_python/`（仅历史对照，勿参考）。

Release 中提供该 exe（含伴随 dll 打包 zip）与固件资产
（`hid_sensor_183.bin` / 带版本 OTA bin / 全量烧录 zip）。

---

## 开发构建

```powershell
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
$env:PYTHONUTF8=1
idf.py -C "hid-sensor-1.83" build
```

固件版本由 `hid-sensor-1.83/CMakeLists.txt` 的 `project(... VERSION x.y.z)` 定义，
计数文件为 `hid-sensor-1.83/version_build.txt`。

界面字库与预览审计：

```powershell
python tools/gen_font_cn.py        # 重新生成 hid-sensor-1.83/main/ui/font_cn.h
python tools/ui_preview_audit.py   # 生成 ui_previews/ 全部界面预览与 check_report.txt
```

### 版本号管理规则（主版本号.次版本号.构建序号）

| 字段 | 递增条件 | 方式 |
|------|----------|------|
| 构建序号 | 每次成功构建自动 +1 | 自动：CMake 配置时读 `version_build.txt` 编入固件，链接成功后 `hid-sensor-1.83/tools/bump_build.py` 把计数 +1 |
| 次版本号 | 新增功能时 +1，构建序号归 0 | `python hid-sensor-1.83/tools/bump_version.py minor` |
| 主版本号 | 整体方案重大变动，**须人工确认** | `python hid-sensor-1.83/tools/bump_version.py major --major-confirm`（缺省拒绝执行） |

发新 Release 时用当前版本号打 tag（如 `v17.6.36`），OTA 按 tag 判断是否更新。

发布新版本时：

1. 更新版本号并编译；
2. 把 `hid-sensor-1.83/build/hid_sensor_183.bin` 作为资产 `hid_sensor_183.bin` 上传；
3. 另存带版本号的归档与全量烧录包（放仓库根 `firmware/`，jsDelivr 回退依赖此路径）；
4. Release 标签使用 `vX.Y.Z`，OTA 会按该标签判断是否需要更新；
5. **提交与推送必须包含 `.codebuddy/` 项目记忆目录及全部文件，不得在 `.gitignore` 中排除**；
6. `RELEASE_NOTES_*.md` 仅作为 GitHub Release 资产分发，不纳入 git（已加入 `.gitignore`）。

---

## 安全说明

Wi-Fi 凭据保存在设备 NVS，不进入 Git 仓库，也不写入公开 Release 固件。
如需更换网络，重新运行配网工具即可。
