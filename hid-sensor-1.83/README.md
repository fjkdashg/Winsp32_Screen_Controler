# ESP32-S3-Touch-LCD-1.83 → USB HID 传感器（设备方向）

把微雪 **ESP32-S3-Touch-LCD-1.83-EN**（SKU 32791，¥123.22）做成一个**USB HID 传感器**，
让 Windows 自带的传感器栈（`SensorsHIDClassDriver.dll`）把它当成一块**设备方向传感器**
（`Orientation: Device Orientation` / Usage `0x008A`），Windows 侧**不跑任何程序**。

同时：
- 板载 1.83" 屏有「时钟页 / 传感器页 / 设置页」三类界面，支持触摸滑动与点按；
- 息屏超时由「屏幕显示」设置页配置（30/60/120/300/600 秒或常亮），触摸唤醒；
- 当前源码/发布版本 **v17.6.49**（本机上次 USB 烧录为 v17.6.49），OTA 仅由用户手动触发。

界面使用自定义点阵字库：ASCII 10×20、中文 20×20、返回符号 `⫷` 30×20；
`tools/gen_font_cn.py` 生成字库，`tools/ui_preview_audit.py` 输出全部界面预览与审计报告。

---

## 一、先明确这个工程的边界

| 项 | 结论 |
|---|---|
| 用什么硬件 | ESP32-S3-Touch-LCD-1.83-EN，内置 QMI8658、CST816D、ST7789P、AXP2101 |
| 用什么口 | **Type-C 就是 ESP32-S3 原生 USB**（非 UART 转 USB），可枚举 HID |
| 报什么传感器 | HID Sensor Page 0x20 / Usage **0x8A** → **Orientation: Device Orientation**（v12 起；v1–v11 是 `0x73` Accelerometer 3D） |
| Windows 侧 | 零程序，靠系统内置传感器类驱动；`U:008A` 映射到 `SENSOR_TYPE_AGGREGATED_DEVICE_ORIENTATION` |
| 报什么数据 | **四元数 Quaternion**（`0x0483`，4 × int16，**`Input(Data,Var,Abs) + ReportCount(4)`** —— v13 按 Waratah 基线修正，v12 曾误用 `Data,Ary,Abs` 且缺 UsageMin/Max），由 IMU 解算出的稳定象限生成；旋转矩阵为可选字段，交由驱动推算。报告按位打包：Feature payload 11 B / Input payload 9 B，共用 `ReportId(1)` |
| 为什么不是 Arduino | Arduino-ESP32 的 `USBHID` 只提供 Keyboard/Mouse/Gamepad，**没有自定义 HID 报告描述符的入口**，做不了传感器类。所以用 ESP-IDF + `espressif/esp_tinyusb`（自带上游 TinyUSB 与 S3 的 PHY/任务/描述符移植层），自行提供 HID 报告描述符 |
| 为什么改成 Device Orientation | 白皮书《HID Sensors Usages》§2 明确 `0x8A` 对应 Windows 自动旋转消费的 `SENSOR_TYPE_AGGREGATED_DEVICE_ORIENTATION`；§3.3.21 有完整示例描述符（Quaternion 必需、Rotation Matrix 可选），INF 也有 `HID_DEVICE_UP:0020_U:008A` 匹配项。**注意**：v12 换类型后 Code 10 并未改变，后来证实根因是集合层级 / ReportId / 字段编码（v13 按 Waratah 基线解决），不是传感器类型本身 |

### 一个必须提前知道的判断

Windows 会不会因为插上这块传感器就**自动转屏**，取决于两件事：

1. 这台机器在系统里是不是 **Slate/平板形态**。本机实测 `PCSystemType=2 (Mobile)`、`ChassisTypes=10 (Notebook)`，
   `AutoRotation` 注册表键存在（`Enable=1`、`SlateEnable=1`）但**缺 `SensorPresent` 值**，且当前**零个传感器设备**。
2. 你要转的那块屏是不是**内屏**。若是笔记本内屏，"屏幕物理方向会变"这个前提本身不成立。

所以本工程的验收标准分两级：

- **一级（v13 已达成）**：Windows 设备管理器出现「HID 传感器集合 V2」，
  `Get-PnpDevice -Class Sensor` 能列出且 `ProblemCode=0`；
  `OrientationSensor.GetDefault()` 返回真实传感器对象（见第三节）。
- **二级（需要实测）**：系统真的跟着板子转向自动改显示方向。
  → 取决于上面的形态判定，可能需要额外处理（见第六节）。

---

## 二、目录结构

```
hid-sensor-1.83/
├── CMakeLists.txt              顶层
├── sdkconfig.defaults          S3 / 240MHz / Octal PSRAM / 16MB Flash
├── tools/                      构建/版本/诊断脚本
└── main/
    ├── CMakeLists.txt          源码清单与组件依赖
    ├── idf_component.yml       依赖 espressif/esp_tinyusb 3.0.0
    ├── app/                    应用入口与板级常量（main.c / board.h）
    ├── drivers/                外设驱动（imu / lcd / touch / power / screen_timeout）
    ├── ui/                     界面：字体原语、时钟页、传感器页、各设置子页
    │   ├── ui.c/.h             页面状态与导航分发
    │   ├── ui_font.c/.h        中文点阵字体与绘制原语
    │   ├── ui_page_*.c         按屏幕拆分的页面绘制
    │   └── ui_settings_*.c     按屏幕拆分的设置页绘制/点击
    ├── usb/                    TinyUSB、CDC 日志、HID 报告与变体
    └── net/                    Wi-Fi、OTA、CDC 固件写入
```

引脚与地址（官方 `pin_config.h` + BSP 头文件，2026-11-14 已逐项复核，
来源 https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/ ）：

| 器件 | 引脚 / 地址 |
|---|---|
| LCD ST7789P 240×284 | DC=4 CS=5 SCLK=6 MOSI=7 RST=38 BL=40 |
| 触摸 CST816D | I2C **0x15**，RST=39，INT=13 |
| IMU QMI8658 | I2C **0x6B**，SDA=15 SCL=14，INT1=11 INT2=21 |
| PMIC AXP2101 | I2C 0x34（与 IMU 共用 15/14） |

---

## 三、编译与烧录（2026-11-14 已在本机实测通过）

本机装的是 **ESP-IDF v6.1.0**（不是 5.x）：框架在
`X:\Programs_Ext\ESP-IDF\.espressif\v6.1\esp-idf`，工具链在 `C:\Espressif\tools`。
**必须走官方激活脚本**，自己手设 `IDF_PATH` 会因缺 `ESP_IDF_VERSION` 报 semver 错误。

```powershell
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1"
$proj = "f:/WorkBuddy_Project/display-auto-rotate/hid-sensor-1.83"
idf.py -C $proj build
idf.py -C $proj -p COM3 -b 460800 flash   # 本机真机端口；按实际替换
```

`set-target` 不必单独跑：`sdkconfig.defaults` 里已写 `CONFIG_IDF_TARGET="esp32s3"`。
注意 `idf.py set-target` 会触发 fullclean，在本机沙箱里删 `build/.ninja_deps` 可能被拦；
直接 `build` 即可，CMake 会自动生成正确的 sdkconfig。

### 关键配置

| 位置 | 内容 |
|---|---|
| `main/idf_component.yml` | `espressif/esp_tinyusb: "3.0.0"`，本地组件缓存已有离线副本 |
| `sdkconfig.defaults` | `CONFIG_TINYUSB_HID_COUNT=1`（默认 0，不开则 `hid_device.c` 不编译）、`CONFIG_TINYUSB_DEBUG_LEVEL=0` |
| `main/CMakeLists.txt` | `REQUIRES esp_tinyusb esp_driver_i2c esp_driver_spi esp_driver_ledc esp_driver_gpio esp_lcd esp_timer`（IDF 6.1 把 `driver` 拆了） |
| `main/tusb_config.h` | **已删除**。esp_tinyusb 3.0.0 自带同名文件，由 Kconfig 驱动；main 里再放一份会造成编译单元间配置不一致 |

`tinyusb_config_t` 在 3.0.0 已重构为 `.port / .phy / .task / .descriptor.*`，
工程用 `TINYUSB_DEFAULT_CONFIG()` + `.descriptor.device / .string / .full_speed_config` 注入描述符。
组件的 `descriptors_control.c` 强定义了 `tud_descriptor_*_cb`，所以**工程里不能再定义同名回调**，
只保留它没提供的 `tud_hid_descriptor_report_cb`。

### 关于日志（v10 起固件自带 CDC 调试口）

TinyUSB 一旦接管 USB PHY，**USB-Serial-JTAG（COM5）就会消失**，`idf.py monitor` 走不通 USB
（`CONFIG_ESP_CONSOLE_UART_DEFAULT=y` 把 console 放在 UART0）。
但 v10 起固件是 **CDC-ACM + HID 复合设备**：`main/usb/cdc_log.c` 把 `esp_log` 输出钩到 CDC，
8KB RAM 环形缓冲，主机打开串口（DTR 0→1）自动倾倒全部历史日志——**USB 枚举阶段的日志不丢**，
能看到 Windows 驱动拉取描述符 / GET_REPORT / SET_REPORT 的完整请求序列。

```powershell
# 找到新出现的「USB 串行设备 (COMx)」（设备管理器或 Win32_SerialPort），
# 用任意串口工具打开 115200 即可；或 PowerShell：
$sp = New-Object System.IO.Ports.SerialPort('COM9', 115200); $sp.DtrEnable = $true; $sp.Open()  # v13 为 COM9，按设备管理器实际口号替换
```

注意：USB-JTAG/Serial 外设与 USB-OTG **共用同一个内部 PHY，不能与 TinyUSB 并存**，
所以固件运行期间无法保留原生 USB-JTAG；重烧仍按下面的 BOOT + 插拔流程走 ROM 下载模式。
需要在线 JTAG 调试时另接外部 JTAG（板上排针），CDC 只提供串口日志。

### ⚠ 重新烧录的坑（很重要）

app 运行时 COM5 不存在，所以每次重烧都要让芯片回到 ROM 下载模式：

1. **按住板子上的 BOOT 键，重新插拔一次 Type-C**（或按住 BOOT 再按 RESET）。
   Windows 会重新出现 COM5 + `USB JTAG/serial debug unit`。
2. 正常执行 `idf.py -p COM5 flash`。
3. 烧完 esptool 的 `--after hard-reset` 在 ESP32-S3 上会留下
   `rst:0x15 (USB_UART_CHIP_RESET), boot:0x23 (DOWNLOAD)`，芯片**卡在下载模式不跑 app**。
   用下面这条让看门狗复位一次，ROM 才会从 flash 正常启动：

```powershell
python -m esptool --chip esp32s3 -p COM5 --before no-reset --after watchdog-reset flash-id
```

（`--after soft-reset` 只支持 ESP8266，别用。命令末尾报串口消失属正常，说明 app 已启动。）

---

## 三之二、OTA 动态更新（v17.0.0 新增，v17.5.2 起仅手动触发）

### 分区表变化

`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE` → `CONFIG_PARTITION_TABLE_TWO_OTA_LARGE`。
因此**从 v16 或更早版本升级时，必须先 USB 全量烧录一次**
`firmware/hid_sensor_183_v17.0.0_full_flash.zip`（bootloader + partition-table + ota_data_initial + app）。
完成这次迁移后，后续版本可通过 OTA 更新。

### Wi-Fi 凭据

固件源码和公开 Release 二进制不包含 Wi-Fi 密码。首次配网通过 CDC 调试口完成：

```text
WIFI <ssid> <password>
```

凭据保存到 NVS 命名空间 `sensorota`，开机自动连接。Windows 端请通过
`SensorAutoRotateNet.exe`（C# 版）托盘菜单的 **WiFi同步** 完成：由固件执行 `SCAN` 命令扫描附近
2.4G 网络回传，选择 SSID、手动输入密码后经 CDC 下发（不依赖 Windows 位置权限）。
不再提供独立命令行配网脚本。

### 手动更新流程（v17.5.2 起）

**固件不再开机自动检查或下载 OTA**（`ota_auto_task` 已删除）。只有用户显式触发才更新：

1. 用户在屏幕「固件更新」页点击「更新」，或在 CDC 口发送 `OTA` / `u`；
2. GET `https://api.github.com/repos/fjkdashg/display-controler/releases/latest`；
3. 解析 `tag_name` 与当前应用版本比较；发现新版本则查找资产 `hid_sensor_183.bin`；
4. `esp_https_ota()` 下载并写入备用 app 分区，显示进度；
5. 下载完成后屏幕出现「重启」按钮，**必须由用户点击**才切换固件；失败保留旧分区。

TLS 使用 mbedTLS certificate bundle 校验 GitHub 证书，未禁用证书验证。
**AI 助手严禁主动触发 OTA**，只允许 `VER` / `STATUS` 只读查询。

### CDC 命令

| 命令 | 作用 |
|---|---|
| `WIFI <ssid> <password>` | 保存 Wi-Fi 凭据到 NVS 并连接（密码不回显） |
| `OTA` 或 `u` | 用户手动触发完整 OTA 检查/下载/重启 |
| `STATUS` | 打印 Wi-Fi / OTA 状态 |
| `VER` | 打印固件版本 |
| `HELP` 或 `?` | 打印全部命令 |

### 屏幕滑动菜单（当前 v17.6.x）

- 页 0 = 时钟页，页 1 = 传感器页；在页 0/1 上**向左滑动**进入 **-1 设置页**，向右滑动返回。
- 设置页一级菜单：网络信息 / 固件更新 / 屏幕显示 / 系统；全屏任意位置上下滑动滚动菜单，
  内容跟随手指方向（上滑看下方内容），无可见滚动条。
- 二级页标题位于顶行（20×20），右上角统一 `⫷` 返回按钮（30×20，右间距 10px）。
- 网络信息页：SSID 按码点完整折行、无省略号；其他字段标题左对齐、值右对齐另起一行，
  内容超屏时上下滑动查看。
- 屏幕显示页：息屏超时 30/60/120/300/600 秒/常亮，点选即生效并保存到 NVS。
- 系统页：固件版本、重启设备、写入模式。
- 固件更新页：仅在用户点击后才下载；下载完成后需用户点「重启」。
- Windows 托盘菜单 `WiFi同步` 会扫描可用 Wi-Fi，选择 SSID 并手动输入密码后写入设备 NVS。

### 发布新固件

1. 版本由顶层 `CMakeLists.txt` + `version_build.txt` 管理；新增功能用
   `python tools/bump_version.py minor`，主版本递增须人工确认并带 `--major-confirm`；
2. `idf.py build`（成功后构建序号自动 +1）；
3. 把 `build/hid_sensor_183.bin` 作为 Release 资产上传，资产名固定为 `hid_sensor_183.bin`；
4. Release 标签用 `vX.Y.Z`，例如 `v17.6.49`；
5. 带版本号的 OTA bin / 全量烧录包放**仓库根 `firmware/`**（jsDelivr 回退依赖该路径）；
6. 提交与推送必须包含 `.codebuddy/` 项目记忆目录及全部文件；
7. 发布后不要触发 OTA，升级必须由用户本人操作。

### 已验证事实

- 首次全量编译 1094 个目标全过；后续各版均编译通过、三段烧录哈希校验全过。
- Windows 能枚举出传感器设备并匹配系统内置 `sensorshidclassdriver.inf`。
- **【2026-11-14 已解决】v13 按 Waratah 合规基线重建描述符后，Code 10 消失**：
  当前硬件是 v13（PID 0x1009 / 序列号 183-DO-0013，CDC 调试口 COM9），
  设备名「HID 传感器集合 V2」，`HID\VID_303A&PID_1009&MI_02\...`，
  **`Status=OK` / `ProblemCode=0`**，HardwareId `HID_DEVICE_UP:0020_U:0001`，
  `setupapi.dev.log` 为 `Exit status: SUCCESS`（此前各版均为
  `CM_PROB_FAILED_START / 0xC000000D`）。
- **CDC 固件日志（COM9）证实驱动完成初始化交互**：`1425ms` 拉取 193 B 描述符，
  `1498ms` 发出 `GET_REPORT FEATURE id=1 reqlen=11`，固件正确应答 11 B。
  前十二版则全部是「拉完描述符、零请求即失败」，这是根因收敛的分水岭。
- **Windows 传感器 API 已暴露方向传感器对象**：
  `Windows.Devices.Sensors.OrientationSensor.GetDefault()` 返回的 DeviceId 正是
  `HID#VID_303A&PID_1009&MI_02#...`，`MinimumReportInterval=50ms`；
  `Accelerometer.GetDefault()` 为 NULL（符合只报 Device Orientation）。
- **根因**：`Application(0x0001) → Physical(0x008A) → ReportId(1)` +
  `Quaternion Input(Data,Var,Abs)+Count(4)` + Logical/SEL 数组属性 +
  `0x0FFFFFFF` 逻辑最大值，这套组合前十二版从未同时具备。
  由微软 hidtools / Waratah 校验定位，详见下节与
  `../.workbuddy/reference/hidtools/VALIDATION-REPORT.md`。**不要再盲改描述符**。
  v1–v12 的完整失败记录保留在 `00-交接说明.md` 第 3 节。
- **仍未验证 / 未完成**：`SensorService` / `SensorDataService` 仍 Stopped、
  `AutoRotation.SensorPresent` 仍缺、`OrientationSensor.GetCurrentReading()`
  返回 NULL（事件订阅被会话安全策略拦截，无法用脚本激活数据流）。
  本机是 LENOVO 21J2 / `PCSystemType=2` / `ChassisTypes={10}`（笔记本形态），
  Windows 可能主动禁用自动旋转。
  下一步：① 换一台平板形态或另一台 Win10/11 机器验证自动转屏；
  ② 用独立程序订阅 `ReadingChanged` 验证四元数数据流；
  ③ 若需观测 Input report，给固件加发送日志后重烧（打开 CDC COM 口即可看）。
  详见 `00-交接说明.md` 第 3 节。

### Waratah 校验（2026-11-14，微软官方工具）

用 `F:\5_Programs_Green\Waratah-Published\WaratahCmd.exe`（1.9.0，内建 HUT 1.7，
并用本地 HUT 1.3 PDF 交叉复验）对 v12 的 `hid_report_desc[]` 做正式校验：

- **排除项**：所有 usage 编号（含手写的 `0x2483/0x3483`）在 HUT 1.3 / 1.7 下都合法；
  Feature 13 B / Input 10 B 位宽自洽、集合平衡 → 不是编号或长度问题。
- **工具拒绝的三处**：顶层裸 `Physical`（唯一合法根是 `Application(0x0001)`）、
  Report Interval 逻辑最大值 `0xFFFFFFFF`（Int32 溢出，官方值 `0x0FFFFFFF`）、
  把单个数据字段 `0x0483` 当 Array item。
- **字节级硬伤**：新增只读脚本 `tools/hid_descriptor_audit.py` 解析出 v12 为
  170 B / 72 items，唯一 finding 是 Quaternion 的 `Input(Data,Ary,Abs)`
  **缺 UsageMinimum/Maximum**，HID 解析器无法解析成四元数数值数组；
  白皮书 §3.3.21（2012）确这么写，但 2021 HidSpi §11.3 与 Waratah 都用
  `Input(Data,Var,Abs) + ReportCount(4)`（对应 `HidP_GetUsageValueArray`）。
- **未实测的合规结构**：微软官方 `sensor.wara`（自称兼容 Windows Sensor API）是
  `Application(0x0001) → Physical(0x008A) → ReportId(1)`，Feature/Input 共用 ID；
  这套组合十二版从未同时具备（v7 有前两层但无 ID，v3/v4 有 ID 但无该层级）。
- 已生成零 findings 的合规基线 `../.workbuddy/reference/hidtools/
  device_orientation_reference_out.h`（193 B）。
- **【v13 已按此基线重建并烧录，结果见上「已验证事实」】**：
  新增 `tools/gen_waratah_desc.py` 逐字节提取基线生成
  `main/hid_report_desc_waratah.h`（审计 0 findings，勿手改），
  `usb_descriptors.c` 直接引用，`hid_sensor.c` 改位打包报告布局。
  **Code 10 消失、设备 OK、WinRT 方向传感器对象已暴露。**

完整报告：`../.workbuddy/reference/hidtools/VALIDATION-REPORT.md`（第 5 节为 v13 实机结果）。


---

## 四、屏幕上显示什么

```
TILT2HID                USB HID      ← 右上角，绿色=已枚举
────────────────────────────────
ROT  90        ┌──────┐
               │      │            ← 方框 + 青色高亮条，
LANDSCAPE      │━━━━  │              高亮条指示"屏幕顶部"朝哪
               └──────┘
────────────────────────────────
ANGLE  91.4
X +0.02 G
Y -0.98 G
Z +0.01 G
────────────────────────────────
STABLE  YES                      ← 连续 6 帧同象限才算稳定
────────────────────────────────
BLANK IN 28s                     ← 距离息屏还剩几秒
TOUCH TO WAKE
Q1 / 90 DEG                      ← 左下角，标定时对照用
```

刷新 10Hz（`UI_REFRESH_MS`），整屏重绘（240×284 RGB565 帧缓冲放 PSRAM）。

---

## 五、息屏逻辑

状态机在 `main.c`，三行核心：

```c
if (pressed) { last_touch_us = now; if (!screen_on) { screen_on = true; lcd_backlight(100); } }
if (screen_on && (now - last_touch_us) > 30000ms) { screen_on = false; lcd_backlight(0); }
```

- **上电**：`lcd_backlight(100)`，计时从启动那一刻算起；
- **30 秒无触摸**：背光拉到 0（`ledc_set_duty(..., 0)`），屏仍在跑，只是不亮；
- **息屏中触摸**：立刻拉满背光，**计时重新从此刻算起**；
- 息屏期间 **IMU 采样和 HID 上报照常**——这点很重要，Windows 的方向判断不能因为息屏就断流。

只关背光、不给 ST7789 发 SLPIN，是为了唤醒时不必重新初始化面板（重新 init 会有一次闪白）。
如果你更在意功耗，可以在息屏时加 `esp_lcd_panel_disp_on_off(panel, false)`，唤醒时再开，代价是唤醒慢约 50ms。

参数都在 `board.h`：

| 宏 | 默认 | 含义 |
|---|---|---|
| `SCREEN_TIMEOUT_MS` | 30000 | 无触摸多久息屏 |
| `UI_REFRESH_MS` | 100 | 亮屏重绘周期 |
| `HID_REPORT_MS` | 100 | HID 上报周期（可被主机 Feature Report 覆盖） |
| `ANGLE_HYST_DEG` | 8 | 象限边界迟滞 |
| `STABLE_FRAMES` | 6 | 连续几帧确认 |
| `EMA_ALPHA` | 0.12 | 加速度低通系数 |

---

## 六、验证 Windows 认不认

插上后先跑这几条（PowerShell）：

```powershell
# 1) 有没有传感器类设备
Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'Sensor' } |
    Format-Table Status, FriendlyName, InstanceId -AutoSize

# 2) 有没有本次插入的 HID 设备（VID 303A / PID 1008）
Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like '*VID_303A*PID_1008*' } |
    Format-Table Status, Class, FriendlyName, InstanceId -AutoSize

# 3) 轮询服务是否起来了
Get-Service SensorService, SensorDataService | Format-Table Name, Status, StartType
```

预期：第 2 条能列出设备；第 1 条能出现「HID 设备方向传感器」；
`SensorService` 从 `Stopped` 变成 `Running`（它是按需启动的，插入传感器后应自动拉起）。

**当前实测**：前两条满足（设备名/HardwareId 都对），但设备带
`ProblemCode=10 / 0xC000000D`，`SensorService` 仍 Stopped。
若第 2 条有、第 1 条空，说明 HID 枚举成功但**报告描述符没被传感器类驱动接受**，
这时去看 `设备管理器 → 人体学输入设备` 里它落在哪个类下，以及 `事件` 里的错误码。

### 二级验收：会不会自动转屏

```
设置 → 系统 → 显示 → 显示方向
```

如果这里是灰的/不出现，"设备方向"这条路就没被启用。当前最可能的原因：

1. 形态判定不满足（笔记本 + `PCSystemType=2`），Windows 主动禁用了自动旋转；
2. **传感器设备本身 Code 10 未启动**（v12 现状）——`SensorService` 起不来，
   `AutoRotation.SensorPresent` 也就不会被写入。

对应的排查见下一节。

---

## 七、设备方向传感器的实现（v12 起）

工程**从 v12 起就已经是 Device Orientation**，不用再改顶层 usage：

```c
0x05, 0x20,        /* Usage Page (Sensors) */
0x09, 0x8A,        /* Usage (Orientation: Device Orientation, 0x008A) */
0xA1, 0x00,        /* Collection (Physical) —— 裸顶层 */
...
0x0A, 0x83, 0x04,  /* Data Field: Quaternion (0x0483) */
0x75, 0x10, 0x95, 0x04,
0x55, 0x0E,
0x81, 0x00,        /* Input (Data,Ary,Abs) */
```

依据：白皮书《HID Sensors Usages》§3.3.21 完整示例（Quaternion 必需、
Rotation Matrix 可选且驱动能自行推算）、§2 类型表、`sensorshidclassdriver.inf`
的 `HID_DEVICE_UP:0020_U:008A` 匹配项。Feature 用 HidSpi §11.3 的属性骨架，
修饰符改成基于 Quaternion 的 `0x2483/0x3483`（HUT 1.3 §22.2 的
`MOD_MAX=0x2000` / `MOD_MIN=0x3000` 与基 usage 相或）。

`hid_sensor.c` 里 `s_quat[4][4]` 是四张象限查表：物理模型为「显示器竖直、
屏幕法线水平，绕法线旋转 quad×90°」，
`q = q_base(绕世界 X +90°) ⊗ q_spin(绕设备 Z θ)`。
这样重力方向在设备坐标系里随 θ 变化；若只给纯 yaw 四元数，
旋转矩阵里重力恒沿设备 Z，会被判成「平放」而不触发自动旋转。
**实机若旋转方向相反，只需调 `s_quat` 表的象限映射，不用改描述符。**

### 另一条候选：`U:008F` 简易设备方向传感器

INF 里还有 `HID_DEVICE_UP:0020_U:008F → HID 简单设备方向传感器`，
HUT 1.3 §22.13.2 定义其数据字段 `0x0489 Simple Orientation Direction`，
SEL 值为 `0x08F0` 未旋转 / `0x08F1` 90°CCW / `0x08F2` 180° /
`0x08F3` 270°CCW / `0x08F4` 正面朝上 / `0x08F5` 正面朝下，
只需 1 字节枚举，可直接映射 `imu_sample_t.quad`。
但白皮书（2012）没有它的示例描述符，且 v12 已证明换 usage 不改变
「零请求纯解析失败」——**不建议仅为换类型再烧一版**。
v11（加速度计）固件已备份在 `firmware/hid_sensor_183_v11_hidspi_accel3d.bin`。

---

## 八、标定（板子怎么贴都能用）

板子贴在显示器背面时，方向不一定和屏幕轴对齐。`imu_qmi8658.c` 里用
`atan2(ax, ay)` 得到重力在板面内的角度，象限 = 最近的四分之一圆。

标定方法：
1. 显示器摆正（0°），看屏幕左下角 `Q? / ? DEG`；
2. 若显示的不是 `Q0 / 0 DEG`，把板子转到屏幕顶部朝上再贴，或者改 `imu_qmi8658.c` 里给 `ang` 加一个偏移：

```c
float ang = atan2f(s_ax, s_ay) * 57.29578f;
ang += QUAD_OFFSET_DEG;      // ← 例如 90 / 180 / 270
if (ang < 0) ang += 360.0f;
if (ang >= 360.0f) ang -= 360.0f;
```

3. 分别把显示器转 90/180/270，确认屏上 `Q` 依次是 1/2/3。

---

## 九、排错清单

| 现象 | 原因 / 处理 |
|---|---|
| 屏全黑，但串口有日志 | 背光 LEDC 没起来，查 `PIN_LCD_BL=40`；或 gap 不对——官方 BSP / Arduino 示例均为 **0**，实机错位时才试 20（`board.h` 的 `LCD_GAP_Y`）。SPI 时钟已按官方 BSP 设 24MHz |
| 屏白屏/花屏 | 面板 `invert_color` 设反（官方 BSP 为 `true`）；或 SPI 时钟过高 |
| `QMI8658 not found` | 地址试 `0x6A`（`imu_qmi8658.c::probe()` 已自动依次探测 0x6B / 0x6A）；或 PMIC 没给 3.3V，看 `board_power_init()` 的日志 |
| 加速度恒为 0 | 查 I2C 与 `CTRL7`（应为 0x03，bit0=ACC_EN、bit1=GYR_EN）。**不要改 `CTRL1`**：0x40 已与官方 SensorLib 核对一致 |
| `CST816 no ACK` | 触摸没复位成功，查 `TP_RST=39` 是否被别的东西占用 |
| 息屏后唤不醒 | 触摸没检测到，先确认亮屏时能读到坐标 |
| Windows 看不到设备 | 先确认 USB 口是**板子的 Type-C**而不是 UART 转串口；再看 `Get-PnpDevice` 里有没有未知设备 |
| 认到了但不转屏 | 见第六、七节 |

---

## 十、和旧方案的关系

| 方案 | Windows 侧 | 依赖 | 状态 |
|---|---|---|---|
| A. 串口 + 服务 | 跑 Python 服务 | `pyserial` | 已验证可行（本机实测旋转 0.12s） |
| B. HID 键盘发快捷键 | 零程序 | **显卡驱动 Display Hotkeys** | 本机四键实测无响应，已放弃 |
| **本工程：HID 传感器集合** | 零程序 | Windows 内置传感器栈 | **v14 实机：4 个传感器 devnode 全部 OK、WinRT 4 对象、`SensorPresent=1`；自动转屏未实测** |

旧的 `firmware/waveshare_s3_lcd_128`、`host/`、`tools/` 都还在原目录，没有被本工程覆盖。

---

## 十一、参考（硬件参数以这些为唯一权威来源）

- 微雪 1.83 官方文档：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/
- 微雪 1.83 原理图：https://www.waveshare.net/w/upload/6/6a/ESP32-S3-Touch-LCD-1.83-schematic.pdf
- 官方示例仓库（含 Arduino / ESP-IDF 全部示例）：https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.83
  - `examples/arduino/libraries/Mylibrary/pin_config.h` → 全部 GPIO 宏
  - `examples/arduino/libraries/SensorLib/src/` → QMI8658 寄存器、量程、CTRL7 使能位
  - `examples/esp-idf/01_AXP2101/main/axp2101_registers.h` → AXP2101 LDO 寄存器
- 官方 BSP 组件 `waveshare/esp32_s3_touch_lcd_1_83` v2.0.0：
  https://components.espressif.com/components/waveshare/esp32_s3_touch_lcd_1_83
  （给出 SPI 24MHz、RGB、16bpp、invert_color(true)、gap=0；注意 `BSP_CAPS_IMU=0`，官方 BSP 不含 IMU 驱动）
- 微软 Sensor HID Class Driver：https://learn.microsoft.com/zh-cn/windows-hardware/drivers/hid/sensor-hid-class-driver
- HID Usage Tables / Sensor Page 数值：`hid-sensor-ids.h`（Linux 内核同源定义）

> 离线副本（原理图 PDF、BSP 源码、官方示例关键文件）已存在 `.workbuddy/reference/` 下。

---

## 十二、v14：一个 HID 设备同时上报 4 路旋转相关传感器（2026-11-14 实机）

> 本节记录 v14 多传感器阶段。**当前工程状态见第十三节（v15）**。
> 第一~十一节记录的是 v1–v13 单传感器阶段，保留供回溯。

### 12.1 目标与结论

用户要求「固件应同时向 Windows 报告 3D 加速计、设备方向、3D 陀螺仪等与旋转有关联的
传感器状态」。最终交付 **V4 变体**：4 个**独立顶层 Application 集合**（TLC 架构），
ReportId 1..4，765 B 描述符：

| ReportId | Usage | Windows devnode | WinRT 对象 |
|---|---|---|---|
| 1 | `0x0073` Accelerometer 3D | HID 3D 加速度传感器 | `Accelerometer` |
| 2 | `0x0076` Gyrometer 3D | HID 3D 陀螺测试仪传感器 | `Gyrometer` |
| 3 | `0x0086` Inclinometer 3D | HID 3D 测斜仪传感器 | `Inclinometer` |
| 4 | `0x008A` Device Orientation | HID 设备方向传感器 | `OrientationSensor` |

四个 devnode 全部 `Status=OK / ProblemCode=0`；四个 `GetDefault()` 全部指向板子；
`SensorService` / `SensorDataService` Running；`AutoRotation.SensorPresent=1`。

### 12.2 为什么不提供 `Simple Orientation (0x008F)`

8 个变体扫测（`tools/sweep_variants.py`）证明 **`0x008F` 是唯一让类驱动 Code 10 的
传感器**：嵌套 V2 集合里加它会拖垮整个集合（零 GET_REPORT 即失败），独立 TLC 里
只让它自己的 `COL05` 节点 Code 10。其余四种传感器在两种架构下都能正常初始化。

而且 **Windows 会自行派生**：`SensorDataService` 启动后系统生成
`Simple Device Orientation Sensor`（`SWD\SENSORSWDEVICEENUMERATOR\SDO#...`，OK）。
硬件不必、也不应再报 `0x008F`。

### 12.3 变体机制（交付配置已固化）

历史调试期的 `'0'..'7'` / `'v'` / `'?'` 单字符 CDC 命令与 `sweep_variants.py`
已在重构中删除。交付配置固定为 `HID_DEFAULT_VARIANT = 4`
（`main/usb/hid_report_variants.h`，由 `tools/gen_variants.py` 生成），
冷启动直接落 V4，避免调试基线 V0 的 Code 10/数据流问题。

每个变体有独立 PID（`0x1010 + 变体号`）与序列号 `183-Vn`，强制 Windows 新建 devnode，
避免驱动缓存干扰。运行时 `hid_variant_apply_usb()` 会 patch 设备描述符的 PID、
序列号，以及**配置描述符里 HID 类描述符的 `wReportLength`**（偏移 =
`TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + 9`，那个 `+9` 是 HID 接口描述符，
漏掉会把长度写进接口协议字段导致 HID 接口自身 Code 10）。
`hid_variant_dump()` 在 CDC 日志里打印自检结果。

### 12.4 报告布局与固件实现

Feature 11 B / Input 7,7,7,9 B（不含 TinyUSB 自动加/剥的 1 B ReportId）。
HID 报告是 LSB-first 连续位流：Feature = Connection Type 2b + Reporting State 2b +
Power State 3b + Sensor State 3b + Report Interval 28b + Change Sensitivity 16b +
Maximum/Minimum 2×16b + 2b padding；Input = Sensor State 3b + Event Type 3b +
数据字段自 **bit 6** 起（非字节对齐，必须 `put_bits` 逐位打包）。

- 所有 Feature 的 `Connection Type = PC Integrated(1)`：白皮书 §3.2 表 6 规定这是
  参与 Windows 传感器融合 / 自动旋转的必要条件。
- `imu_qmi8658.c` 已补读 **陀螺仪 GX/GY/GZ**（`0x3B` 起 6 B，CTRL3=0x53 → ±2048 dps），
  不再是 v13 时代的恒 0 占位。
- `hid_sensor_pump()` 每个 interval 生成一批 4 份报告，按 R1..R4 轮转发送
  （HID 中断端点一帧只能承载一份）；CDC 日志每 50 批打一次 `burst #N sent (4 reports)`。
- `tud_hid_get_report_cb` / `tud_hid_set_report_cb` 按 ReportId 路由；
  GET_REPORT 永不返回 0（TinyUSB `TU_ASSERT(xferlen>0)`，返回 0 会 STALL）。

### 12.5 数据流问题（已由 v15 解决，保留结论供回溯）

v13–v14 时代曾有「`GetCurrentReading()` 全 NULL、`ReadingChanged` 0 事件」的
遗留，当时误判为 Windows 侧问题。**2026-11-15 定案：根因在固件 Feature 报告的
selector 数组槽位非 0**（旧默认全按下 `{1,1,1,1}`），Windows hidparse 的
`HidP_UnsetUsages` 清不掉已按下的槽 → `HidP_SetUsages` 找不到空槽 →
`0xC0110007`，数据流静默死亡。详见第十三节。

### 12.6 相关文件

| 文件 | 作用 |
|---|---|
| `tools/gen_variants.py` | 变体生成器（Waratah 编译 + 字节级派生 + 审计） |
| `tools/hid_read_reports.py` | HID 层直读原始 Input report（诊断） |
| `main/usb/hid_report_variants.{h,c}` | 自动生成的描述符 / 布局 / 默认变体 |
| `../.workbuddy/reference/hidtools/rotation_collection.wara` | 多传感器 TOML 源 |
| `../firmware/hid_sensor_183_v14_final_default_V4.bin` | v14 存档固件（308976 B） |

---

## 十三、v15：Feature selector 槽位清零，数据流全线打通（2026-11-15 实机）

> 本节是**当前工程状态**。设备/描述符层面与 v14 完全相同（V4、PID 0x1014、
> 765B 描述符），v15 只改了 Feature 报告的 selector 默认值策略。

### 13.1 问题与根因

v14 设备层面一切正常（4 devnode OK、WinRT 四对象在、`SensorPresent=1`），
但 `GetCurrentReading()` 全 NULL。用 WPP trace + ETL 二进制解析定位到
SensorsHid.dll 内部 `CHidManager::SetSelector` 第三步 `HidP_SetUsages(0x840)`
返回 `0xC0110007`（BUFFER_TOO_SMALL）。

**根因**：Feature 报告的 4 个 selector（Reporting State / Power State /
Sensor State / Connection Type）旧默认全按下 `{1,1,1,1}`。Windows hidparse 的
Unset 清不掉已按下的槽，Set 的槽位扫描只找**字节值==0 的空槽** → 找不到空槽
→ 数组已满错误。真机 Intel ISH 设备的 feature 报告上电槽位全 0——
**官方推荐值应该由 Windows 通过 SET_REPORT 自己来设，固件不该预置**。

### 13.2 修复：value_mode 机制与固化

`main/usb/hid_sensor.c` 的 `s_vmodes[8][4]` 保留 selector 值对照表
（conn/reporting/power/state），供 RTC 中历史值读取兼容；重构后不再提供
`'v'` 循环切换命令。

- **交付默认 = 1**（`{1,0,0,0}`，仅 Connection Type=PC Integrated 按下，
  其余槽位 0）：实机验证 trace 全绿 + WinRT 四传感器实时读数。
- **固化在 `main/usb/hid_report_variants.c` 的 `HID_DEFAULT_VALUE_MODE = 1u`**：
  `hid_variant_get()` 冷启动重建 RTC 字时带上默认 mode，
  `hid_value_mode_get()` 在 magic 失效时兜底返回该默认值。
  历史写入接口 `hid_value_mode_set()` / 变体切换命令已删除。

### 13.3 v15 实机验证结论

- 断电冷启动：`?` 查询 `value_mode = 1` ✓，variant=4 ✓。
- WPP trace：0007 = 0 次，流订阅（manifest 1039）0x0 成功，DDI 失败汇总消失。
- **WinRT 四传感器实时读数**（Accelerometer/Gyrometer/Inclinometer/
  OrientationSensor），`ReportInterval=100` 被驱动成功下发。
- **SDO 派生方向传感器实时跟随板子转动**（Faceup/Rotated90/180/270/Facedown，
  `../tools/watch_rotation.ps1` 90s 窗口实测）。
- 屏幕不自动转 = 本机 Desktop（chassis=3）政策限制，非固件问题。
- 已知数值遗留：四元数恒 `-163.84`（Q14 缩放，应 ±1）、Inclinometer
  （-180/45/-45）——见《01-项目经验总结.md》第五节。

### 13.4 排障时的附带发现

CDC OUT 端点可能停摆（上位机 `WriteFile` 无限阻塞、读正常）。重启单个 HID
接口无效，必须重启**整个复合设备**（USB 总线复位让 tinyusb 重建 OUT 端点）：

```powershell
pnputil /restart-device "USB\VID_303A&PID_1014\183-V4"
```

### 13.5 交付固件

`../firmware/hid_sensor_183_v15_default_vm1.bin`
（310080 B，SHA256 `2500EA41462F5C5D2B85EDFCFBC87B04011F6CC8B04050BBC6EB90B69A67902E`）。
v14 及更早版本保留在 `../firmware/` 作存档。
