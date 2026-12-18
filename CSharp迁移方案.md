# Windows 端迁移到 C#/.NET 详细方案

> 状态：待评审　日期：2026-12-18
> 适用范围：`host/SensorAutoRotate` 下的 Windows 托盘程序（Python 版）

---

## 1. 结论与范围

把现有 Python 托盘程序用 **C# / .NET 8 + WinForms** 重写，行为、配置、日志、串口协议与 Python 版保持一致。Python 版**保留不删除**，作为对照和回退。

迁移的触发点不是 Python 语言本身，而是这一轮集中爆发的问题全部落在**打包方式与线程模型**上：

| 已踩的坑 | 根因 | C#/.NET 的对应做法 |
|---|---|---|
| Tk 文件框跨线程崩溃 | tkinter 不是线程安全的，菜单回调在 worker 线程弹框 | `OpenFileDialog.ShowDialog()` 在 UI 线程直接调用，WinForms 默认 STA |
| `exit code 5`、托盘被一起带走 | PyInstaller onefile self-spawn 复用 `_PYI*` / `_MEIPASS*` 环境 | `dotnet publish` 单文件不 self-spawn，无环境继承问题 |
| pythonw 助手 + JSON 轮询 + busy 死锁 | 跨进程传结果的补丁链太长 | 原生模态对话框，返回值即结果，不需要进程间协商 |
| ctypes 手写 `DEVMODE` / `SP_DEVICE_INTERFACE_DETAIL` | 结构体字段偏移容易错，编译期无检查 | 强类型 `[StructLayout]` 或直接用 WinForms 组件 |
| 退出原因靠 `atexit` / signal / 心跳文件猜 | Python 解释器退出路径多且不可控 | `Application.Run` 生命周期明确，关闭托盘即真退出 |

**不包含**：固件端（`Winsp32_Screen_Controler/`）任何改动、字体/预览工具、已有发布流程。

---

## 2. 技术选型

| 项 | 选择 | 理由 |
|---|---|---|
| 运行时 | .NET 8（LTS） | 用户已指定安装到 `E:\dotNet_SDK_8` |
| UI 框架 | **WinForms** | `NotifyIcon`、`OpenFileDialog`、`ProgressBar` 都是一等公民；WPF 在此场景无优势且 XAML 增加复杂度 |
| 串口 | `System.IO.Ports.SerialPort` | 替代 pyserial，支持 `DtrEnable`、超时、事件 |
| 加速度计 | WinRT `Windows.Devices.Sensors.Accelerometer` + CsWinRT | 与 Python 版 `winrt` 包读的是同一个设备；需 `TargetFramework` 带 Windows SDK 版本 |
| 性能采集 | P/Invoke `pdh.dll` | 与 Python 版同一组计数器路径，`PdhAddEnglishCounterW` 避免中英文系统差异 |
| HID 保活 | P/Invoke `setupapi.dll` + `hid.dll` | 逻辑逐行照搬 `hid_keepalive.py` |
| 显示旋转 | P/Invoke `user32.dll` 的 `EnumDisplaySettingsW` / `ChangeDisplaySettingsExW` | 与 Python 版同一套 `DEVMODE` 字段 |
| 发布 | `dotnet publish -r win-x64 --self-contained true -p:PublishSingleFile=true` | 产出单个 exe，使用方式与 `bin/SensorAutoRotate.exe` 一致 |

**SDK 路径**（本机非全局安装，所有命令需显式指定）：

```powershell
$env:DOTNET_ROOT = 'E:\dotNet_SDK_8'
$env:PATH = 'E:\dotNet_SDK_8;' + $env:PATH
& 'E:\dotNet_SDK_8\dotnet.exe' --version
```

---

## 3. 项目结构

```
host/SensorAutoRotateCSharp/
  SensorAutoRotate.csproj          # net8.0-windows10.0.19041.0, UseWindowsForms=true
  Program.cs                       # 入口、命令行参数、单实例闸门
  AppState.cs                      # 全局状态、配置、日志、串口租约
  TrayApp.cs                       # NotifyIcon + 菜单 + Application.Run
  Hardware/
    AccelerometerService.cs        # WinRT 加速度计，设备 ID 过滤，100ms 报告间隔
    PoseClassifier.cs              # g0/g90 双姿态判定（纯数学，易单测）
    DisplayRotation.cs             # DEVMODE + ChangeDisplaySettingsExW
    HidKeepAlive.cs                # HID Feature 100ms 轮询
    SystemMetrics.cs               # PDH + 网络 + 显存 + 磁盘采集
  Cdc/
    CdcPortFinder.cs                # WMI 按 VID_303A / PID_1014 找 COM 口
    CdcPort.cs                      # 打开/关闭/读行/写，DTR=True
    Protocol.cs                     # 常量、CRC16、帧构造、行过滤
    FirmwareTransfer.cs             # FLASH 直刷状态机
    WifiSync.cs                     # WIFI 下发
  Ui/
    CopyableDialog.cs               # 可复制文本的 MessageBox 替代
    FlashProgressForm.cs            # 进度 + 状态 + 取消
    WifiSyncForm.cs                 # 扫描列表 + 密码输入
  Config/
    AppConfig.cs                    # config.json（与 Python 版同路径同字段）
```

**路径兼容**（沿用 Python 版，不新建目录）：

- 配置：`%LOCALAPPDATA%\SensorAutoRotate\config.json`
- 日志：`%LOCALAPPDATA%\SensorAutoRotate\log-YYYYMMDD.txt`（保留 2 天）
- 保留字段：`g0`、`g90`、`angle_offset` —— C# 版直接读取，用户已完成的标定不丢

---

## 4. 功能映射

| Python 现状 | C# 落点 | 备注 |
|---|---|---|
| `sensor_auto_rotate.py: main()` | `Program.cs` | `--once` / `--calibrate` / `--set` / `--remove-autorun` / 无参常驻 |
| `single_instance_gate()` / `acquire_mutex()` | `Program.cs` Named Mutex + `Process.GetProcessesByName` | 互斥量名保持 `SensorAutoRotateMutex`；接管冲突时弹窗确认 |
| `run_tray()` / `pystray` | `TrayApp.cs` `NotifyIcon` | 菜单项：显示状态 / WiFi同步 / 本地固件更新 / 打开日志 / 退出 |
| `daemon_loop()` | `TrayApp.cs` 后台 `Task` | 0.5s 轮询，`STABLE_POLLS=3` 连续稳定才转屏 |
| `read_g()` / `get_accel()` | `AccelerometerService.cs` | 校验 `DeviceId` 含 `VID_303A&PID_1014`，避免旧 devnode |
| `classify()` | `PoseClassifier.cs` | `FLAT_THRESHOLD=0.45`、`EDGE_MARGIN=25`、`G_MIN/G_MAX=0.6/1.5` 原样保留 |
| `apply_rotation()` | `DisplayRotation.cs` | 横竖切换时交换宽高；动态应用失败回退 `CDS_UPDATEREGISTRY` |
| `set_autorun()` | `Program.cs` HKCU Run | 值名保持 `SensorAutoRotate` |
| `pc_stats_client.py: SystemMetrics` | `SystemMetrics.cs` | 每秒 `SYS` 帧 |
| `pc_stats_client.py: SysInfoSender` | `CdcPort.cs` + `TrayApp.cs` | `pause()` / `resume()` 改为 C# `SemaphoreSlim` 租约 |
| `hid_keepalive.py` | `HidKeepAlive.cs` | 每 100ms `HidD_GetFeature`，Report ID = 1，优先 MI_02 接口 |
| `find_firmware_cdc_port()` | `CdcPortFinder.cs` | WMI 查 PnP 设备 HardwareId 含 `303A` + `1014` |
| `_send_wifi_to_firmware_impl()` | `WifiSync.cs` | `WIFI <ssid> <password>\n` |
| `transfer_firmware()` | `FirmwareTransfer.cs` | FLASH 状态机，见 5.2 |
| `_pick_local_firmware()` + pythonw 助手 | **直接删除**，改 `OpenFileDialog` | 这是本次迁移最大的收益点，不再有 `firmware_picker.py`、JSON 轮询、busy 锁 |
| `_FlashProgressWindow` | `FlashProgressForm.cs` | `IProgress<T>` 回到 UI 线程更新 |
| `copyable_dialog()` / `info_box()` | `CopyableDialog.cs` | 保留"可复制报错文本"能力 |
| `atexit` / signal / `heartbeat.txt` | **不需要** | `Application.Run` 退出点唯一；仍写启动/退出日志便于排障 |

---

## 5. 必须逐字节兼容的协议

### 5.1 PC 状态上报（固件页面 2）

```
SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw\n
```

| 字段 | 类型 | 范围 | 数据源（与 Python 版一致） |
|---|---|---|---|
| cpu | int | 0–100 | PDH `\Processor(_Total)\% Processor Time` |
| mem | int | 0–100 | `GlobalMemoryStatusEx` 或 `PerformanceCounter` 物理内存占用率 |
| gpu | int | 0–100 | PDH `\GPU Engine(*)\Utilization Percentage`，取各实例最大值 |
| vram | int | 0–100 | PDH `\GPU Adapter Memory(*)\Dedicated Usage` ÷ 注册表 `HardwareInformation.qwMemorySize` |
| rx / tx | int | 0–9999 | 活动网卡 `GetIPv4Statistics().BytesReceived/BytesSent` 差值 ÷ 1MiB，带 0.6 迟滞 |
| disk | string | 短标签 | PDH `\PhysicalDisk(*)` 中读写和最大的实例，提取盘符字母 |
| dr / dw | int | 0–9999 | 同上实例的 `Disk Read/Write Bytes/sec` ÷ 1MiB |

**注意**：`disk` 字段固件端只显示 2 字符，Python 版 `_disk_label()` 的正则逻辑要照搬（优先 `X:` 盘符，其次 `PhysicalDriveN`，最后取前 15 个安全字符）。

### 5.2 本地固件直刷（CDC）

常量：`FLASH_BLOCK=2048`、`FLASH_ACK_TIMEOUT=8.0s`、`FLASH_RETRIES=3`、单分区上限 2MB。

1. 打开串口 115200 / `DtrEnable=true` / 等待 0.3s / 清空输入缓冲
2. 发 `FLASH <size>\n` → 等 `READY`（30s 内，跳过 ESP-IDF `I/W/E (n)` 日志行）
3. 每帧：`0x01` + `len(uint16 LE)` + payload + `crc16_ccitt(payload)(uint16 LE)`
   - CRC 多项式 `0x1021`，初值 `0xFFFF`，**不反射、不异或输出**
4. 每帧后等 `OK <累计字节数>`；收到 `ERR CRC` 重试，最多 3 次；其他 `ERR *` 直接失败
5. 全部发完后等 `SHA <64位大写十六进制>`（15s），与本地 `SHA256` 比对
6. 一致 → 发 `FLASHOK\n` → 等 `REBOOTING`；不一致 → 发 `FLASHFAIL\n` 并报错
7. 等 8s 后轮询设备重新上线，最多 90s，读 `VER` 确认版本

**CRC16 实现必须与 Python 版一致**（逐位计算，非查表优化版待验证）：

```csharp
static ushort Crc16Ccitt(byte[] data) {
    ushort crc = 0xFFFF;
    foreach (byte b in data) {
        crc ^= (ushort)(b << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) != 0 ? (ushort)((crc << 1) ^ 0x1021) : (ushort)(crc << 1);
    }
    return crc;
}
```

### 5.3 WiFi 下发 / 设备发现

- 下发：`WIFI <ssid> <password>\n`，成功标志为回复中含 `credentials saved`（3s 内）
- CDC 口发现：硬件 ID 同时含 `303A` 和 `1014`
- HID 保活：设备路径含 `VID_303A` + `PID_1014`，优先 `MI_02`，Report ID = 1，每 100ms `HidD_GetFeature`

---

## 6. 关键实现要点

### 6.1 文件对话框（本次迁移的核心收益）

```csharp
using var dlg = new OpenFileDialog {
    Filter = "固件镜像 (*.bin)|*.bin|所有文件 (*.*)|*.*",
    InitialDirectory = AppState.ConfigDir,
    CheckFileExists = true
};
if (dlg.ShowDialog() != DialogResult.OK) return;   // 取消即返回，无子进程
string path = dlg.FileName;
```

- 在菜单回调里直接调用（WinForms 菜单回调运行在 UI 线程），**不需要** `Invoke`、`Task.Run`、助手进程或 JSON 文件
- 刷机流程用 `async Task` + `IProgress<string>`，进度窗用 `Show()` 非阻塞，取消用 `CancellationTokenSource`
- `_LOCAL_FLASH_BUSY` 改为 UI 层的 `Enabled = false` + 布尔闸门，防止连点

### 6.2 串口租约

Python 版用 `pause()` 持锁让出 CDC 口的做法保留语义，但用 C# 原语：

```csharp
SemaphoreSlim _cdcLease = new(1, 1);
// 常驻上报：await _cdcLease.WaitAsync(0) 成功才写，失败不止错
// 刷机 / WiFi：await _cdcLease.WaitAsync() 独占，finally Release()
```

### 6.3 WinRT 加速度计

`.csproj` 需要：

```xml
<TargetFramework>net8.0-windows10.0.19041.0</TargetFramework>
<UseWindowsForms>true</UseWindowsForms>
```

`Accelerometer.GetDefault()` 后校验 `DeviceId` 是否含 `VID_303A&PID_1014`，否则跳过（Python 版踩过旧 devnode 的坑）。设 `ReportInterval = max(MinReportInterval, 100)`，读 `GetCurrentReading()` 归一化后交给 `PoseClassifier`。

**备选方案**：若 CsWinRT 在这台机器上引用困难，改为直接 HID 读取加速度计原始报告（设备本身就是 HID，固件侧报告描述符已知），需要先确认固件报告格式，作为 plan B。

### 6.4 PDH 采集

- `PdhOpenQueryW` / `PdhAddEnglishCounterW` / `PdhCollectQueryData` / `PdhGetFormattedCounterValue` / `PdhGetFormattedCounterArrayW`
- 数组接口第一次调用拿 `size`/`count`，第二次带缓冲区取数据；`PDH_MORE_DATA = 0x80000702` 要按有符号 LONG 判断
- 任一计数器添加失败只让对应字段退化为 0，不影响其他字段（与 Python 版相同）
- 显存总量读注册表 `SYSTEM\CurrentControlSet\Control\Class\{4d36e968-...}`，枚举子键的 `HardwareInformation.qwMemorySize`（QWORD），多显卡求和

### 6.5 托盘与生命周期

- `NotifyIcon` + `ContextMenuStrip`，`Application.Run()` 启动消息循环
- 「退出」→ `Application.Exit()`，同时释放串口租约、停 HID 保活、停采集
- 日志只保留启动、退出、关键动作三类，不再需要心跳文件

### 6.6 发布

```powershell
& 'E:\dotNet_SDK_8\dotnet.exe' publish `
  host\SensorAutoRotateCSharp\SensorAutoRotate.csproj `
  -c Release -r win-x64 --self-contained true `
  -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true `
  -o host\SensorAutoRotateCSharp\bin
```

产物为单个 `SensorAutoRotate.exe`。建议**新 exe 用不同文件名**（如 `SensorAutoRotateNet.exe`）与 Python 版并存，避免自启动项冲突；验证通过后再切换。

---

## 7. 分阶段实施计划

| 阶段 | 内容 | 完成标志 |
|---|---|---|
| **0. 骨架** | 创建 csproj、Program、TrayApp 空壳、日志/配置读写、单实例闸门 | 双击托盘图标出现，菜单可点，退出干净 |
| **1. 最痛链路（优先）** | `OpenFileDialog` → 大小/SHA 校验 → 找 COM → `FirmwareTransfer` → 进度窗 → 重启确认；同时接上 `SystemMetrics` 的 `SYS` 帧和 HID 保活 | 选文件不闪退、刷机成功、页面 2 数值正确；连续 10 次开关对话框无异常 |
| **2. 传感器与旋转** | WinRT 加速度计、`PoseClassifier`、`DisplayRotation`、`daemon_loop` | `--once` / `--calibrate` / 自动旋转与 Python 版结果一致 |
| **3. WiFi 与打磨** | WiFi 同步窗口、自启动、可复制对话框、日志清理、图标 | 五个菜单项全部可用 |
| **4. 切换** | 新 exe 替换自启动项，Python 版保留但不运行 | 连续运行 24h 无自动退出 |

**阶段 1 单独可交付**：即使后续阶段没做，也能先把"文件框闪退 / exit 5 / 托盘消失"这组问题彻底解决。

---

## 8. 风险与回退

| 风险 | 应对 |
|---|---|
| CsWinRT 包引用或 WinRT 传感器在这台机器上不可用 | 走 6.3 的 plan B，直接 HID 读原始报告；阶段 1 不受影响 |
| PDH GPU 计数器在无独显/混合显卡机器上缺失 | 与 Python 版一样退化为 0，不崩溃 |
| 单文件 self-contained 体积较大（约 60–80MB） | 可接受；如需减小可改 framework-dependent（本机已有 runtime） |
| 刷机协议 CRC / 帧格式理解偏差 | 用 Python 版作为金标准对比：同一 bin 文件分别用两版刷入，比对日志中每帧的 ACK 和最终 SHA |
| 新 exe 与旧 exe 同时自启动 | 阶段 4 之前使用不同进程名与互斥量名，切换时只保留一个 |

**回退路径**：Python 版目录原样保留，`host/SensorAutoRotate/bin/SensorAutoRotate.exe` 不动。任何阶段发现问题，把自启动项指向旧 exe 即可恢复。

---

## 9. 验收清单

- [ ] 托盘出现，五个菜单项可点，退出后进程真的消失
- [ ] 「本地固件更新」连续打开/取消文件框 10 次，无闪退、无 exit 5、托盘不消失
- [ ] 实际刷入一个 bin，设备重启后 `VER` 版本号正确，页面 2 恢复正常
- [ ] `SYS` 帧九个字段与 Python 版同时段输出对比，偏差在合理范围
- [ ] 刷机 / WiFi 同步期间页面 2 不再写串口，结束后 1s 内恢复
- [ ] `g0`/`g90` 标定数据被 C# 版正确读取，自动旋转行为一致
- [ ] 单实例：二次启动时弹窗询问，确认后旧进程退出、新进程接管
- [ ] 连续运行 24 小时不自动退出

---

## 10. SDK 安装状态

本机原本只有 .NET 运行时（`/c/Program Files/dotnet/shared`），无 `sdk` 目录。已按用户指定位置安装 .NET 8 SDK 到 `E:\dotNet_SDK_8`，安装完成后需验证：

```powershell
& 'E:\dotNet_SDK_8\dotnet.exe' --version
```

该 SDK 不在系统 PATH 中，后续所有构建命令均需显式使用绝对路径或先设置 `$env:DOTNET_ROOT` / `$env:PATH`。
