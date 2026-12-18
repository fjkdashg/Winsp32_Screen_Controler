# 项目记忆：Winsp32_Screen_Controler / display-auto-rotate

## v17.0.0 OTA 决策（2026-11-28）

- 主固件：`Winsp32_Screen_Controler/`，ESP-IDF v6.1.0，ESP32-S3，USB HID 传感器。
- 新增 Wi-Fi STA + GitHub Releases OTA：
  - 仓库：`fjkdashg/Winsp32_Screen_Controler`（公开）。
  - Release 查询：`https://api.github.com/repos/fjkdashg/Winsp32_Screen_Controler/releases/latest`。
  - 固件资源名固定为 `Winsp32_Screen_Controler.bin`，版本取 release 的 `tag_name`。
  - 当前应用版本来自顶层 `project(Winsp32_Screen_Controler VERSION 17.0.0)`。
- Wi-Fi 凭据策略（用户确认）：**不把密码写入源码或公开 Release 固件**。
  首次通过 CDC 口发送 `WIFI <ssid> <password>`，保存到 NVS 命名空间 `sensorota`；
  Windows 端通过 `SensorAutoRotate.exe` 托盘菜单 **WiFi同步** 选择 SSID 并手动输入密码下发。
- 分区方案：从 `SINGLE_APP_LARGE` 切到 `TWO_OTA_LARGE`；首次必须从 USB 全量烧录
  `firmware/Winsp32_Screen_Controler_v17.0.0_full_flash.zip`（含 bootloader/分区表/ota_data/app）。
- CDC 命令：`0..7`/`v` 保持原有诊断；新增 `WIFI <ssid> <password>`、`OTA`/`u`、`STATUS`、`VER`、`HELP`。
- OTA TLS 使用 mbedTLS certificate bundle，不禁用证书校验；Release 下载链接来自 GitHub API，不硬编码。
- 构建命令：
  `idf.py -C Winsp32_Screen_Controler build`
  （需先执行 `C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1`）。
- 发布资产：Windows 端 `SensorAutoRotate.exe`；固件端 `Winsp32_Screen_Controler.bin`、
  `Winsp32_Screen_Controler_v17.0.0_ota.bin`、`Winsp32_Screen_Controler_v17.0.0_full_flash.zip`。

## v17.1.0 滑动菜单与 PC WiFi同步（2026-11-28）

- 固件版本升为 `17.1.0`；默认首屏 = 0，左滑进入 -1 设置页，右滑返回。
- -1 页菜单：`NETWORK INFO`（SSID/IP，不显示密码）、`UPDATE`（本机版本/最新版本）。
  - 版本不一致显示 `UPDATE` 按钮 → OTA 下载并显示进度百分比；
  - 下载完成后显示 `REBOOT` 按钮 → 用户点击才重启。
- OTA 模块新增 `ota_state_t`、异步查询任务、HTTP 下载进度回调、`ota_update_reboot()`；
  开机改成只查询版本，不再自动下载；CDC `OTA`/`u` 仍是自动下载+重启。
- PC 托盘菜单新增 `WiFi同步`：自动读取当前 Windows Wi-Fi 配置，经 CDC 写入设备 NVS；
  PyInstaller spec 已加入 `serial` hiddenimports。
- v17.1.0 资产：固件 `Winsp32_Screen_Controler.bin`、`Winsp32_Screen_Controler_v17.1.0_ota.bin`、
  `Winsp32_Screen_Controler_v17.1.0_full_flash.zip`；Windows `SensorAutoRotate.exe`（含 WiFi同步）。

## WiFi 同步链路排障记录（2026-11-28 实机打通）

- **根因 1（Write timeout）**：TinyUSB CDC RX FIFO（64B）只被读 16 字节导致 OUT 端点停摆。
  修复：`cdc_log.c rx_cb()` 改为 128B 缓冲循环排空。
- **根因 2（设备无响应且离线重启）**：SSID 含数字（如 `HelloWorld_2.4G` 的 `2`）被
  `rx_append()` 误判为 legacy 单字符变体切换命令 → `esp_restart()`。
  修复：legacy 命令只在**行首**（`s_line_len==0`）生效。注意被误切变体会写 NVS，需发正确数字恢复。
- **根因 3（IP 0.0.0.0）**：`wifi_manager.c` authmode 阈值写死 `WPA2_WPA3_PSK`(7)，
  拒绝只广播 WPA/WPA2(4) 的路由器（日志特征：`authmode threshold failure (recvd,thresh):(4,7)`）。
  修复：改为 `WIFI_AUTH_WPA_WPA2_PSK`(4)，接受 ≥4 所有模式。
- PC 端 `send_wifi_to_firmware` 确认等待 0.8s→3s（日志 tag `wifi sync:`）。
- HID Feature 保活（`hid_keepalive.py`）在本设备上 `GetPreparsedData` 恒失败 GLE=0，
  但 CDC OUT 不需要它也能写入——保活非必需。
- 验证手段：CDC 口 DTR 拉起自动倾倒 8KB 历史；但 HID 上报日志会快速冲掉环形缓冲，
  实时查询用 `STATUS` 命令（回 `wifi=connected ssid=... ip=...`、`ota=...`）。
- 实机结果：ip=10.10.10.110，OTA 查询 up-to-date (17.1.0)。

## v17.1.1 发布（2026-11-28）

- 版本升 17.1.1；包含 WiFi 下发链路三项修复（CDC RX 排空 / 行首 legacy 命令 / authmode WPA_WPA2）。
- PC exe 已重建（确认等待 3s）；资产：`Winsp32_Screen_Controler.bin`（OTA 主资产名固定）+ 带版本名 ota.bin /
  full_flash.zip / SensorAutoRotate.exe，SHA256 见 RELEASE_NOTES_v17.1.1.md。
- 发布流程（无 gh CLI，用 Git 凭据管理器 token 调 GitHub API，脚本用完即删）：
  git add -A → commit → push origin main → POST /releases（tag_name=v17.1.1, target main）→
  POST uploads.github.com 资产（注意 PS 5.1 需 [IO.File]::ReadAllText + UTF8 字节体）。
- 设备当前烧录的是 17.1.0+authmode 修复版，用于测试 OTA 升级到 17.1.1。

## v17.1.4 迭代与 OTA 下载可达性（2026-11-28 晚）

- 设备后经 USB 刷入 17.1.2（含 CDN 回退）；latest Release 直接迭代到 v17.1.4（重发同名 tag：
  删 Release+tag 重建，资产随源码提交在 tag 上）。
- 17.1.4 内容：NETWORK INFO 逐字段（STATE/SSID/IP/MASK/GW/DNS/RSSI，wifi_manager_get_netinfo()）；
  BACK 命中区外扩 8px + `ui: tap (x,y)` 诊断日志；圆角安全边距 UI_EDGE_MARGIN=12；
  失败态显示 RETRY 按钮（ota_update_start_manual 重走全流程）；
  下载中显示 `TIME xxs`（整秒，UI 10Hz 刷新）；HTTP timeout 20s→60s。
- **jsDelivr tag 缓存坑**：重发同名 tag 后 CDN 仍回旧内容（实测 purge 无效、传播>10min）。
  已改固件：回退 URL 用 tag→commit SHA（api.github.com/git/ref/tags/<tag>，附注 tag 二次解析），
  `@<sha>` 路径不可变无缓存问题。SHA 解析失败才退回 tag 路径。
- github.com 直连 TLS 超时（ESP_ERR_HTTP_CONNECT）而 api.github.com 正常——回退链路为：
  Release asset URL（github.com）→ cdn.jsdelivr.net `@<sha>`。
- 发版流程注意：asset `Winsp32_Screen_Controler.bin` 名固定；每版 tag 必须含
  `firmware/Winsp32_Screen_Controler_vX.Y.Z_ota.bin`；先 commit/push 再建 Release。

## 项目目录清理（2026-11-28）

- 历史方案/旧板卡工程/旧版本资产/过时文档已统一归档到根目录 **【废弃】/** 文件夹
  （含 方案-*.md、00-交接说明.md、旧 RELEASE_NOTES、tilt_sensor_* 与 waveshare_s3_lcd_128
  旧工程、v14–v17.1.3 固件资产、方案 A 旧 host（auto_rotate_service 等）、SensorAutoRotate.cs
  旧 C# 实现、tools 历史调试脚本、v15 前归档 zip）。
- **规则：除非用户明确指令，后续不得参考【废弃】内任何资料**；当前生效内容仅以
  README.md、01-项目经验总结.md、Winsp32_Screen_Controler/、host/SensorAutoRotate/、
  firmware/v17.1.4 资产、tools/（cdc_send.py、read_cdc_log.py、switch_variant.py、
  watch_rotation.ps1）为准。
- 清理后已验证：idf.py build 与 PyInstaller 构建均通过，当前代码无对归档内容的引用。

## v17.1.5 时钟默认页（2026-11-28）

- 页面 0 = 时钟页（默认）：时上行左对齐（scale19 @(12,12)）、分下行右对齐
  （scale18 右对齐 @(30,146)），底 #392f41(0x3968) 字 #f0f0f4(0xF79E)，
  圆角安全边距保留；SNTP 对时（ntp.aliyun.com + pool.ntp.org，TZ=CST-8，
  GOT_IP 时 esp_netif_sntp_start()），未同步显示 "--"。
- 原传感器页变页 1；左滑链 0→1→-1，右滑反向；设置页提示改 "SWIPE RIGHT -> SENSOR"。
- CONFIG_LWIP_SNTP_MAX_SERVERS 1→2（sdkconfig+defaults）。
- 坑：newlib sys/types.h 有 "#define quad quad_t"，time.h 引入后污染 imu_sample_t.quad
  → ui.c 需 #undef quad（加 time.h 的文件若用到 quad 成员都要注意）。

## v17.1.6 屏幕显示设置页（2026-11-28）

- 设置菜单三按钮：NETWORK INFO(64) / UPDATE(110) / DISPLAY(156) / BACK(232)。
- DISPLAY 子页：息屏超时 30/60/120/300/600s / ALWAYS(0=长亮)，整行点选即生效，
  NVS 命名空间 "ui" 键 "blank_s"；新模块 screen_timeout.c/h（get/set/init/get_us，
  长亮 get_us 返回 INT64_MAX）。
- main.c：移除写死 SCREEN_TIMEOUT_MS/WAKE_TIMEOUT_MS 策略，唤醒后同样遵循设置；
  长亮时页 1 倒计时区显示 "BLANK: ALWAYS ON"（ui_draw secs_to_blank=-1 表示长亮）。

## 版本号管理机制（2026-11-28，本项目已落地，规则全局适用）

- 规则（全局，适用于本项目及未来所有项目）：格式 **主.次.构建**。
  构建序号每次成功构建自动 +1；新增功能 → 次版本号 +1 且构建序号归 0；
  主版本号永不自动递增，整体方案重大变动须用户明确确认后手动递增。
- 本项目实现：`Winsp32_Screen_Controler/version_build.txt` 计数 + CMakeLists 配置期读入
  `project(... VERSION 17.1.${VERSION_BUILD_STR})` + `CMAKE_CONFIGURE_DEPENDS` 触发重配置
  + POST_BUILD `tools/bump_build.py` 计数+1；`tools/bump_version.py minor|major --major-confirm`
  管 feature/major（major 无 --major-confirm 直接拒绝，exit 2）。
- 已实测：build1=17.1.7→counter8，build2=17.1.8→counter9；minor→17.2.0/0；major 拒绝。
- 当前基线：VERSION 17.1、counter=9（下次构建 17.1.9）。Release tag 用当前版本号（vX.Y.Z）。

## v17.2.x：SYSTEM 页 + 菜单滚动（2026-11-28，版本规则首次应用）

- 版本规则生效：新增功能 minor++ → 17.2.0（SYSTEM 页）/构建 17.2.1（菜单滚动修复）。
- SYSTEM 子页：显示固件版本 + REBOOT 按钮（esp_restart 立即重启）。
- 菜单滚动：设置菜单为可滚动列表（BTN_H 恢复 34、间距 46，视口 64..224），
  按住拖动实时滚动（main.c 轮询调 ui_scroll_by，仅 -1 页菜单视图响应），
  右侧滚动条，视口外项不画/不可点，拖动>30px 抑制点按，BACK 固定底部。
- latest Release = v17.2.1（设备 17.1.2 可 OTA 直达）。
- 待办：设备 OTA 报 ESP_FAIL 的根因仍未定位（需复现时抓 CDC 日志；
  17.1.2 的回退 URL 是 tag 路径，可能受 jsDelivr tag 缓存影响）。

## OTA ESP_FAIL 根因与修复（2026-11-28，已实机解决）

- **根因**：v17.3.0 发布时固件资产错放在 `Winsp32_Screen_Controler/firmware/`，而设备端
  OTA 回退 URL 写死为**仓库根 `firmware/Winsp32_Screen_Controler_<tag>_ota.bin`** →
  jsDelivr 404；同时 github.com 直连下载在本机网络 TLS 握手失败（ESP_FAIL），
  两条路全断 → UI 显示 "OTA failed: ESP_FAIL"。
- **修复**：git mv 资产到根 `firmware/`（含 ota-v17.3.0/、覆盖根 Winsp32_Screen_Controler.bin），
  commit + `tag -f v17.3.0` 强推 tag（Release 仍挂 tag 名不受影响）→
  设备解析 tag→新 commit SHA → CDN 下载成功 → 重启入 17.3.0。
- **发版规则（今后必须遵守）**：release 固件资产一律放**仓库根 firmware/**
  （`Winsp32_Screen_Controler_vX.Y.Z_ota.bin`、`_full_flash.zip`、`ota-vX.Y.Z/` 四件、
  覆盖根 `Winsp32_Screen_Controler.bin`），`Winsp32_Screen_Controler/firmware/` 不放 release 资产。
- 诊断工具 `tools/_ota_capture_once.py`（发 OTA 命令）**已删除**：
  【强制规则】OTA 升级只能由用户本人手动触发，AI 助手严禁主动发起/调度/触发
  任何 OTA（CDC 命令、脚本、API 皆然）。AI 只能做只读查询（`VER`/`STATUS`）。
  用户复现时需由用户自己点 UPDATE 或发 OTA 命令，AI 可搭好纯抓日志工具
  （只读、不发命令）配合。8KB 日志环形缓冲会被 Windows HID Feature 轮询
  （~125ms 一次）约 35s 刷满，事后倒历史拿不到 OTA 日志。
- 设备实际版本轨迹：17.1.2 → 17.1.6（记忆中"设备在 17.1.2"已过时）
  → 2026-11-28 OTA 成功升级至 **17.3.0**（CDC `VER` 确认）。
- 顺带发现：LCD SPI 偶发 `panel_io_spi_tx_color failed`（10Hz UI 刷新时批量报错），
  与 OTA 无关，后续可排查（DMA/总线竞争），暂不影响功能。

## v17.3.0 时钟页 DS-DIGIT 七段字体（2026-11-28）

- 时钟页数字改用 DS-DIGIT 风格七段段码绘制（ui.c `draw_7seg_digit/draw_7seg_pair`，
  a–g 位表，段厚 h/7，宽 0.55h，高 124px）；未同步显示 `--`（仅 g 段）。
- 布局：时上行 y=12，右边距≈73px（≥25%×240=60）；分下行 x=LCD_W*30%=72，y=148；
  行间距 12px（>10px）。
- 版本：minor++ → 17.3.0（构建 0）；已 build+commit+push+Release。
- latest Release = v17.3.0（资产：ota.bin / full_flash.zip / ota-v17.3.0 四件 /
  RELEASE_NOTES；bin SHA256 A542E73E...36A1E4）。设备 17.1.2 可 OTA 直达。
- 本次发布踩坑（PS 5.1 + git credential fill + GitHub API）：
  1) credential 输出行尾带 `\r`，token 必须 Trim()（否则 401 "Requires authentication"）；
  2) API 头须用 hashtable 内联 `Authorization = "Bearer $token"`（拼接成字符串再传可 401）；
  3) PS 5.1 `Get-Content -Raw` 返回带 PSPath 等元属性的字符串，ConvertTo-Json 会把
     body 变成 {"value":...,"PSPath":...} 导致 422，须 `[string]` 强转；
  4) 中文发布说明须 `Get-Content -Encoding UTF8`（默认 ANSI 乱码）。
  临时上传脚本用完即删（延续既有约定）。


## v17.5.x→v17.6.0：CDC 刷写 + 仅手动 OTA + 中文字体（2026-11-28）

- 【强制规则】OTA 仅用户手动触发（已写入全局记忆）：AI 严禁发起/触发任何
  设备升级；只读查询（VER/STATUS）允许。曾两次违规触发，已删除触发脚本。
- 开机自动查询已删除（ota_auto_task）。手动入口：屏幕 UPDATE 页 / CDC OTA 命令 /
  PC「更新固件」。v17.5.2 起生效。
- CDC 刷写协议（ota_cdc.c）：FLASH <size> -> 帧传输(2048B+CRC16 逐块 ACK) ->
  SHA256 校验 -> FLASHOK 重启；60s 超时；与 Wi-Fi OTA 互斥。PC 端
  「更新固件」托盘菜单对接（下载/传输双进度、重试、取消）。
- v17.6.0 中文字体：tools/gen_font_cn.py 生成 main/font_cn.h
  （114 汉字 16x16 + 95 ASCII 8x16，约 5KB，simhei@16px 阈值二值化）；
  ui.c 增 draw_text_cn/text_width_cn/draw_wrapped_cn，传感器页与设置页
  全中文，字号 16px 起（标题/按钮 2x=32px）；未收录字符回退旧 5x7。
  改文案后必须重跑生成器。
- 【jsDelivr 50MB 坑】仓库 checkout 超过 50MB 时 jsDelivr 全目录 403
  （Package size exceeded）。根因：31MB PC exe 与历届固件资产入库。
  处置（已执行）：exe 改为 Release 资产分发（.gitignore 排除 bin/），
  git 仅保留当前版本固件资产；发新版时 tag 必须指向资产齐全的**瘦身后**
  提交，否则设备 CDN 回退 403。历史大对象仍在 git 历史中，若 jsDelivr
  日后按含历史大小计限额，需 history rewrite（须用户确认）。
- 设备版本：仍为 17.3.0（17.4.0/17.5.2 OTA 写入后重启未生效的现象未解，
  17.6.0 待用户手动升级验证）。

## 主工程重构：模块化目录 + UI 按屏幕拆分（2026-11-28）

- `Winsp32_Screen_Controler/main/` 统一为 5 个模块目录：`app/`（main.c + board.h）、
  `drivers/`（IMU/LCD/触摸/电源/息屏设置）、`ui/`（字体与页面）、
  `usb/`（TinyUSB/CDC/HID 描述符与变体）、`net/`（Wi-Fi/OTA/CDC 固件写入）。
  `CMakeLists.txt` 用 `INCLUDE_DIRS` 暴露各目录，源码路径全部显式列出。
- `ui.c` 从单文件 858 行拆为：`ui.c`（页面状态/导航）、`ui_font.c/.h`
  （中文点阵与绘制原语）、`ui_page_clock.c`、`ui_page_sensor.c`、
  `ui_settings.c` + `ui_settings_menu/network/update/display/system.c`。
  页面绘制/点击分离，`ui_internal.h` 仅模块内共享状态与接口。
  `quad` 宏污染只在 `ui_page_sensor.c` 中显式 `#undef quad`。
- 修复原 `draw_progress`/“用时”文本调用参数顺序错误（color/scale 写反），
  原本会导致下载中进度页按超大 scale 绘制；未改变其他页面布局。
- 删除历史/死代码：`hid_report_layout.h`、`hid_report_desc_waratah.h`、
  `tools/build_descriptor.py`、`tools/gen_waratah_desc.py`、
  `tools/sweep_variants.py`；删除 CDC legacy 单字符命令
  （`0..7`/`v`/`u`/`?`）及对应 `hid_variant_set` / `hid_value_mode_set`、
  `hid_sensor_get_interval_ms`、`wifi_manager_has_credentials` 与未用板级宏。
  PC host 不依赖这些命令；Wi-Fi 凭据中的数字不再可能被误判为重启命令。
- `tools/gen_variants.py` 已内联原 `build_descriptor.py` 所需函数、
  输出改到 `main/usb/hid_report_variants.{h,c}`，并同步移除 setter 模板、
  固化 `HID_DEFAULT_VALUE_MODE=1u`，避免重跑生成器回退到旧默认/旧路径。
  `tools/gen_font_cn.py` 输出改到 `main/ui/font_cn.h`；改文案后仍需重跑。
- 全量 `idf.py fullclean && build` 通过；固件 app 大小 0x11cc80 B
  （重构前约 0x11cbb0 B，+176 B；因拆分为更多编译单元，功能不变）。
  git 追踪文件 diff 显示删除 2264 行、新增 262 行（另有 11 个新 UI 文件未计入 diff stat）。
  构建序号按全局规则自动递增到 `version_build.txt=5`，未改 minor/major。
- 本次只做本地重构与编译验证，**未烧录、未触发 OTA、未推送 git**。

## 自定义字体改用阿里妈妈普惠体（2026-11-28）

- `tools/gen_font_cn.py` 的 `FONT_PATH` 改为
  `H:\Downloads\AlibabaPuHuiTi-3-45-Light\AlibabaPuHuiTi-3-45-Light.ttf`
  （同目录还有 eot/otf/woff/woff2，生成器固定用 ttf）。
  渲染仍为 16px 网格、阈值 100、CJK 16×16 / ASCII 8×16，预览确认 Light 字重在
  16px 下清晰；生成头自动写入字体文件名。
- 字符来源补全：新增 OTA 初始状态 `"待机"`，因此 CJK 从 114 增至 115；
  总字库 95 ASCII + 115 CJK = 5200 B（约 5.1KB）。
- 重新生成 `Winsp32_Screen_Controler/main/ui/font_cn.h` 后 `idf.py build` 通过，
  app 大小 0x11cca0（较重构版 +32 B，来自新增 1 个字形）。
- 同步清理源码注释中已删除的 `'u'` / `'0'..'7'` 命令提示，并把
  `main/hid_report_variants.*` 路径注释更新为 `main/usb/`。
- 本次未烧录、未触发 OTA、未推送 git。

## 传感器页异常根因与布局重组（2026-11-28）

- 【关键 bug】`tools/gen_font_cn.py` 的 `render_char()` 原用 `0x80 >> rx`
  逐像素置位，只适用于 8 宽 ASCII；16 宽 CJK 时列 8..15 被移成 0，
  生成的汉字只剩右半边并整体右移，导致**所有页面的中文点阵都显示异常**
  （传感器页最明显）。已改为 `1 << (cell_w - 1 - rx)`，并重新生成
  `main/ui/font_cn.h`；位序约定（高 bit = 最左像素）不变。
- `ui_page_sensor.c` 重新组织为分区布局：
  - 顶部标题/USB 状态左右贴边；
  - 主区左侧大角度、右侧重力方向示意、下方横/竖屏；
  - 数据区“标签固定列 x=12 / 数值固定列 x=72”，角度用 `%+.1f`、
    三轴用 `%+.2f`，避免数值长短挤压；
  - 状态区“状态/息屏”同列对齐，息屏提示右对齐；
  - 底部象限改为 `Q%d · %d°`（去掉冗长“方向”和双空格），
    与“左滑进入设置”分别左右对齐，180°/270° 也不再重叠。
- 用最坏值（quad=2/180°、600 秒、-180.0、±9.99）渲染离屏预览确认无重叠；
  `idf.py build` 通过，app 大小 0x11cc80。
- 本节验证时未烧录、未触发 OTA、未推送 git。

## USB 烧录 v17.6.8（2026-11-28，用户明确要求）

- 用户指令“烧录，完成后重启设备”属于 USB 全量烧录授权，非 OTA。
- 端口确认：`COM3` = ESP32-S3 USB-Serial/JTAG（MAC 44:bd:8d:77:54:20）。
- 执行 `idf.py -C Winsp32_Screen_Controler -p COM3 -b 460800 flash`：
  bootloader / partition-table / ota_data_initial / app 全部写入，
  `Hash of data verified.`，结束 `Hard resetting via RTS pin... Done`。
- 镜像信息：App version **17.6.8**，大小 1166464 B，编译时间 2026-11-28 23:19:46，
  ELF SHA256 888e5b57...c49bcfce7；`version_build.txt` 递增到 9（下次构建 17.6.9）。
- 烧录后 COM3 只读 `VER` 查询未收到回包（未做进一步操作）；
  设备已由 esptool 硬复位重启。仍严格遵守：AI 不触发任何 OTA。

## 全页面最坏情况预览与显示异常修复（2026-11-28）

- 用 Python + `font_cn.h` 位图做了 11 张离屏预览（时钟同步/未同步、传感器、
  菜单滚动两端、网络、更新四种状态、显示、系统），最坏值包括 180°/600 秒/
  ±9.99/32 字符 SSID/255.255.255.255/99.99.999/9999 秒/长错误串。
- 发现并修复：
  1. 网络页长 SSID 越出右边界；新增 `draw_fit_text()` 按像素宽度截断 UTF-8
     并加 `...`；标签“DNS 服务器”缩短为“DNS”，消除与 IP 数值重叠。
  2. 显示页“息屏超时”标题与第一选项同行重叠；选项起点 76→96、行距 24→22。
  3. 菜单滚动到两端时首/末项被视口裁切后仍绘制，压住标题或返回按钮；
     绘制条件改为“完整落在 [72,224] 视口内才画”（点击判定原本已正确）。
  4. 系统页“固件写入模式”在 2 倍字号下超出按钮边框；缩短为“写入模式”。
- 修复后重新预览确认无重叠；`idf.py build` 通过，app 大小 0x11cd90
  （较 0x11cc80 +272 B，来自宽度自适应绘制函数）。
- 本轮只做离屏预览与编译，**未重新烧录、未触发 OTA、未推送 git**。

## SSID 改为折行显示（2026-11-28）

- 用户要求超长 SSID 不截断单行，而是折行。
- `ui_settings_network.c` 新增 `draw_wrapped_fit_2()`：按 UTF-8 码点拆分，
  最多两行（行高 18px），第二行仍超宽时在行尾补 `...`。
- 网络页字段重新排布：状态 y=76、网络名称 y=96（预留两行）、
  IP y=132、掩码 y=152、网关 y=172、DNS y=192、信号 y=212；
  折行后不与 IP 行重叠。
- 离屏预览了 32 字符 ASCII、短 SSID、中文 SSID 三种情况，确认无重叠；
  `idf.py build` 通过，app 大小 0x11cf10，当前源码固件版本 17.6.10。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 网络信息页按用户要求重排（2026-11-28）

- 用户明确要求：SSID 一行不够就 2 行、2 行不够就 3 行，**严禁省略号**；
  其他信息项目标题左对齐一行、值另起一行右对齐。
- `ui_settings_network.c` 重写为可滚动页面：
  - SSID 标题 y=72，值最多 3 行（y=90/108/126，行高 18），左对齐，无省略号；
  - 其他 6 项（状态/IP/掩码/网关/DNS/信号）每项标题左对齐 + 值右对齐，
    起始 y=150，步长 36；
  - 新增 `ui_s_network_scroll`，`ui_scroll_by()` 在 `SETTINGS_NETWORK` 下
    调用 `ui_settings_network_scroll_by()`；进入网络页时滚动位置归零；
  - 视口 [72,224] 外文本不绘制，右侧显示滚动条。
- 删除上一版的 `draw_fit_text()` / 两行截断省略号逻辑，避免任何 `...`。
- `idf.py build` 通过，app 大小 0x11cec0（较 0x11cf10 -80 B），
  当前源码固件版本 17.6.11。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## SSID 每个字符完整显示（2026-11-28）

- 用户进一步要求 SSID 值每个字符都完整显示，不能因行数上限丢字符。
- 取消 `NET_SSID_MAX_LINES` 上限：`draw_wrap_lines()` 行数不限、行缓冲区
  放大到 256 字节，遇宽度或缓冲区边界时换到下一行继续绘制，绝不 break 丢字。
- 新增 `ssid_line_count()` 与 `net_item_y0()`：按当前 SSID 实际折行数动态
  计算其他信息项的起始 Y 和滚动范围，行数增加时自动扩展可滚动区域。
- 源码中已无任何 `...` 省略号逻辑。
- `idf.py build` 通过，app 大小 0x11cfa0，当前源码固件版本 17.6.12。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 字库改为 ASCII 10x10 / 中文 20x20（2026-11-28）

- 用户要求英文字符 10x10、中文字符 20x20。
- `gen_font_cn.py` 改为双尺寸渲染：ASCII 10x10（2B/行，20B/字，
  阈值 60），CJK 20x20（3B/行，60B/字，阈值 100）；字库 7850B（约 7.7KB）。
- 【关键 bug】`render_char()` 原用 `1 << (cell_w-1-rx)`，仅适用于 8/16 宽；
  10/20 宽时必须按输出字节数对齐到 16/24 位字（`word_bits = 8*ceil(w/8)`），
  否则字形整体右移且只剩边缘笔画。已修复并重新生成。
- `ui_font.c` 按新宏解析：ASCII 10x10/2BPR、CJK 20x20/3BPR；
  `ui_font.h` 新增 `UI_BODY_H=20` / `UI_TITLE_H=40`。
- 全部页面按 20px 正文 / 40px 标题重排：按钮高度 34→44，视口 72..224→80..228，
  移除底部提示；传感器页、菜单/网络/显示/更新/系统页均重新定位。
  离屏预览 6 页确认无重叠、ASCII/中文均完整。
- `idf.py build` 通过，app 大小 0x11dd30，当前源码固件版本 17.6.14。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 设置页滚动交互优化（2026-11-28）

- 用户要求：全屏触摸滑动作为滚动唯一驱动；菜单区域任意位置上下滑动均可滚动；
  彻底移除可见滚动条；保持流畅且与菜单行为一致。
- 确认 `main.c` 已在 `ui_page() == -1`（所有设置页）下，用全屏任意触摸点的
  `dy_poll` 调 `ui_scroll_by()`，并更新注释明确“唯一滚动驱动”。
  `ui_scroll_by()` 对 `SETTINGS_MENU` / `SETTINGS_NETWORK` 分别转发到对应
  `scroll_by()`，两者使用同一原始 dy，行为一致。
- 删除 `ui_settings_menu.c` 与 `ui_settings_network.c` 中全部滚动条绘制代码
  （track/thumb），设置界面不再有任何滚动条；滚动状态与裁剪逻辑保留。
- `idf.py build` 通过，app 大小 0x11dc80，当前源码固件版本 17.6.15。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 按钮文字统一居中（2026-11-28）

- 用户要求所有按钮文字水平、垂直居中，各尺寸/状态一致。
- `ui_draw_button()` 不再假定标签全为 CJK：新增 `text_height_cn()`，
  按标签实际字形（ASCII 10 / CJK 20）计算 2 倍缩放后的真实高度；
  水平用 `ui_text_width_cn(label,2)`，垂直用真实高度计算 `(w-tw)/2` / `(h-th)/2`。
- 默认仍为 2 倍字号；若按钮过小导致 `tw>w-8` 或 `th>h-4`，自动降为 1 倍，
  保证文字完整且不越边框。44px 按钮仍保留 2 倍字号（th=40 <= h-4=40）。
- 全部 10 处按钮均通过 `ui_draw_button()` 绘制，统一生效。
- `idf.py build` 通过，app 大小 0x11dd20，当前源码固件版本 17.6.16。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 按钮最小间距规则（2026-11-28）

- 用户要求所有按钮间至少 20px 水平/垂直间距，并在按钮组/工具栏/紧凑布局一致应用。
- 在 `ui_internal.h` 集中定义 `UI_BTN_GAP 20`，并写清规则：
  - 单列堆叠：`步长 = BTN_H + UI_BTN_GAP`（菜单项 44+20=64）；
  - 水平工具栏：右按钮 x = 左按钮 x + 按钮宽 + UI_BTN_GAP；
  - 一屏放不下不压缩间距，改为滚动/视口裁剪。
- 菜单页 `MENU_ITEM_STEP` 48→64，完整视口内只绘制不重叠的按钮，其余靠滚动。
- 系统页三按钮改为 y=104 / 168 / 232，间距 20；移除与首按钮重叠的“立即重启”标签。
- 更新页非下载状态改为底部水平工具栏：操作按钮 x=12、返回 x=128，各宽 96，
  水平间距 20；下载状态仍为单个全宽返回按钮。点击判定同步更新。
- 显示页/网络页各只有一个按钮，无按钮间间距问题。
- `idf.py build` 通过，app 大小 0x11dd20，当前源码固件版本 17.6.17。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 统一右上角返回按钮（2026-11-28）

- 用户要求所有设置页返回按钮统一置于右上角，仅显示 `↩` 符号，无文字标签，
  位置/尺寸/显示方式一致，并适配不同屏幕尺寸。
- `ui_internal.h` 定义 `BACK_BTN_SIZE=44`、`BACK_BTN_X=(LCD_W-UI_EDGE_MARGIN-44)`、
  `BACK_BTN_Y=6`；`ui_settings.c` 实现 `ui_draw_back_button()` /
  `ui_hit_back_button()`，所有页面共用。
- 菜单/网络/显示/系统/更新页全部移除底部“返回”按钮与旧命中判定，
  统一调用右上角按钮；更新页底部仅保留状态对应的操作按钮（下载中不显示）。
- 字库 `EXTRA_CHARS` 增加 `↩`，生成时 CJK 116 字、7910B；
  `gen_font_cn.py` 的输出改为 UTF-8，避免 GBK 控制台打印 ↩ 报错。
- `ui_draw_button()` 缩放阈值从 `w-8` 放宽为 `w-4`，44x44 返回按钮内
  `↩` 仍以 2 倍字号（40px）完整居中。
- `idf.py build` 通过，app 大小 0x11dcb0，当前源码固件版本 17.6.19。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## 全界面预览与字符完整性审计（2026-11-28）

- 新增 `tools/ui_preview_audit.py`：解析 `font_cn.h` 并按实际 10x10/20x20
  位图离屏渲染全部 13 个界面状态，输出 `ui_previews/` 下逐页 PNG、
  `all_pages.png` 拼图和 `check_report.txt`。
- 检查覆盖：字库缺字、文本越界、按钮文案超内框、文字重叠、滚动可达性
  （菜单/网络页分别渲染顶部与最大滚动位置）。
- 修复 `ui_settings_network.c` 的 `net_max_scroll()`：内容下界从 `+16`
  改为 `+2*UI_BODY_H`，确保最后一个信息项的值在最大滚动位置也完整可见。
- 审计结果：13 个界面状态全部通过，无缺字/越界/重叠/截断；菜单和网络页
  超出单屏的内容均可通过上下滑动完整访问。
- 本轮未烧录、未触发 OTA、未推送 git；设备仍运行 17.6.8。

## ASCII 10×20 与 ↩ 20×20 / 右间距 10px（2026-11-28）

- 用户最新要求：英文字符 10×20（宽10高20）；`↩` 符号 20×20 且右边缘距屏幕右侧 10px。
- `tools/gen_font_cn.py`：`ASCII_H` 10→20（10x20/2B行/40B字）；
  `render_char()` 改为先在临时图按 20px 字号取字形、超宽时仅横向压缩到单元格宽，
  再居中贴入单元格，避免 10px 窄格裁掉宽字符；阈值/位序规则不变。
  重新生成 `font_cn.h`：ASCII 95x40B=3800B + CJK 116x60B=6960B，共 8860B。
- `ui_internal.h`：返回按钮改为 `BACK_BTN_SIZE=20`、
  `BACK_BTN_X=(LCD_W-10-20)`、`BACK_BTN_Y=6`，新增 `BACK_BTN_RIGHT_MARGIN=10`。
- `ui_settings.c`：`ui_draw_back_button()` 直接用 `ui_draw_text_cn(...,1)` 绘制
  20×20 的 `↩`，确保符号本体尺寸与右间距精确；点击命中仍用 `ui_hit_box_margin(...,6)` 外扩。
- `ui_font.c`：删除 `ui_draw_button()` 中文字起始坐标的 +2 强推，
  使任何尺寸按钮的文字都按 `(w-tw)/2 / (h-th)/2` 真正居中（包括紧凑按钮）。
- `tools/ui_preview_audit.py`：改为从 `font_cn.h` 宏读取字形尺寸；按钮缩放逻辑
  与固件一致（2 倍放不下自动降 1 倍）；返回按钮审计改为 20×20 文本、右间距 10px。
- 重新生成 13 张界面预览，`check_report.txt` 全部通过：无缺字/越界/重叠/截断；
  菜单与网络页滚动可达性正常。
- `idf.py build` 通过，app 大小 0x11e3d0；当前源码固件版本 17.6.20
  （`version_build.txt` 已自增到 21）。本轮未烧录、未触发 OTA、未推送 git。

## 时钟页分钟值颜色（2026-11-28）

- 用户要求：时间显示屏幕的分钟值颜色改为 `#d6ecf0`。
- `ui_font.h` 新增 `C_CLOCK_MIN 0xD77E`（`#d6ecf0` 转 RGB565：R5=26/G6=59/B5=30）。
- `ui_page_clock.c`：小时仍用 `C_CLOCK_FG`，分钟 `draw_7seg_pair()` 改用 `C_CLOCK_MIN`。
- `tools/ui_preview_audit.py` 同步新增 `C_CLOCK_MIN`，时钟预览分钟改为浅蓝；
  13 个界面状态审计全部通过。
- `idf.py build` 通过，app 大小 0x11e3e0；当前源码固件版本 17.6.21
  （`version_build.txt` 已自增到 22）。本轮未烧录、未触发 OTA、未推送 git。

## USB 全量烧录（2026-11-29，用户明确要求“烧录”）

- 用户指令“烧录”按既有约定视为 USB 全量烧录授权，非 OTA。
- 执行 `. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1';
  idf.py -C Winsp32_Screen_Controler -p COM3 -b 460800 flash`。
- 写入 bootloader / partition-table / ota_data_initial / app，
  全部 `Hash of data verified.`，结束 `Hard resetting via RTS pin... Done`。
- 实际烧录镜像应用版本 **17.6.23**（`version_build.txt` 最终自增到 24；
  `flash` 隐含 `all` 触发两次重链接，配置期版本 22→23，烧录镜像为 17.6.23）。
- 本次镜像包含：ASCII 10×20 字体、↩ 20×20 且右间距 10px、
  按钮文字真正居中、网络页滚动下界修复、时钟分钟值 `#d6ecf0`。
- 全程未触发任何 OTA 操作，未推送 git。

## 返回按钮改为 ⫷ 30×20（2026-11-29）

- 用户要求：返回按钮的 `↩` 改为 `⫷`，大小 30×20（右间距 10px 规则保留）。
- `tools/gen_font_cn.py`：
  - 新增独立宽字形规格 `WIDE_W/H/BPR = 30/20/4`，`WIDE_CP = U+2AF7`；
    `EXTRA_CHARS` 加入 `⫷`（原 `↩` 保留在 CJK 字库，不影响显示）。
  - `render_char(..., stretch=True)`：将 `⫷` 字形拉伸填满 30×20 单元格。
  - `font_cn.h` 新增 `FONT_CN_WIDE_*` 宏与 `FONT_CN_WIDE[]`（80B）；
    字库实际字节数修正为 3800+6960+80=10840B（此前打印口径少算 ASCII 字节，
    不影响生成数据）。
- `ui_font.c`：`font_cn_glyph()` 签名扩展为返回 `w/h/bpr`，按字形类别直接给出，
  不再用宽度反推字体类型；`ui_draw_text_cn()` / `text_height_cn()` 同步适配。
- `ui_internal.h`：`BACK_BTN_SIZE` 拆为 `BACK_BTN_W=30` / `BACK_BTN_H=20`，
  `BACK_BTN_X=LCD_W-10-30`；`ui_settings.c` 改画 `⫷`，点击区仍外扩 6px。
- `tools/ui_preview_audit.py`：解析 `FONT_CN_WIDE_*`，`glyph()` 支持宽字形；
  `back()` 改为 30×20 `⫷`。13 个界面状态审计全部通过。
- `idf.py build` 通过，app 大小 0x11e460；当前源码固件版本 17.6.24
  （`version_build.txt` 已自增到 25）。本轮未烧录、未触发 OTA、未推送 git。

## 取消一级菜单页“硬件菜单”标题（2026-11-29）

- 用户要求：设置页面一级菜单页取消“硬件菜单”这一行字。
- `Winsp32_Screen_Controler/main/ui/ui_settings_menu.c`：删除
  `ui_draw_text_cn(..., 32, "硬件菜单", C_WHITE, 2)`；分隔线、返回按钮、
  菜单项位置与滚动范围均保持不变。
- `tools/ui_preview_audit.py`：`menu()` 改为 `head(p,"")`，仅跳过标题绘制，
  其余头部布局不变；13 个界面状态审计全部通过，菜单页文本块 5→4。
- `gen_font_cn.py` 的 `UI_STRINGS` 仍保留“硬件菜单”（未使用字形保留，避免
  不必要的字库变动）。
- `idf.py build` 通过，app 大小 0x11e440；当前源码固件版本 17.6.25
  （`version_build.txt` 已自增到 26）。本轮未烧录、未触发 OTA、未推送 git。

## 二级设置页页面名称移到顶行（2026-11-29）

- 用户要求：二级设置页的页面名称挪到最顶那一行，替换原顶行文字“设置”，
  中文号 20×20（即 scale=1、C_DIM，与原顶行样式一致）。
- 四个二级页 `ui_settings_network.c` / `ui_settings_update.c` /
  `ui_settings_display.c` / `ui_settings_system.c`：把顶行 `"设置"` 改为各自页面名
  （网络信息 / 固件更新 / 屏幕显示 / 系统），删除原 y=32 的 2 倍大标题绘制；
  y=28、y=74 分隔线与内容起始坐标均保持不变。
- 一级菜单页 `ui_settings_menu.c` 仍显示顶行“设置”，未改动。
- `tools/ui_preview_audit.py`：`head(p,title)` 改为在 y=6 绘制 `title or "设置"`
  （scale=1、C_DIM），不再绘制 y=32 大标题；13 个界面状态审计全部通过。
- `idf.py build` 通过，app 大小 0x11e3f0；当前源码固件版本 17.6.26
  （`version_build.txt` 已自增到 27）。本轮未烧录、未触发 OTA、未推送 git。

## 移除二级页空标题行 + 修复 ⫷ 豆腐块（2026-11-29）

- 用户指出：二级页标题移顶行后，原标题所在的第二行仍空着，未移除；并要求
  检查所有设置页预览中返回按钮 `⫷` 是否按预期显示。
- **空行移除**：四个二级页删除 `ui_fill_rect(0,74,...)` 分隔线，内容整体上移 44px：
  - 网络页：`NET_VIEW_TOP/NET_SSID_TITLE_Y` 80→36，`NET_SSID_VALUE_Y` 100→56，
    视口下界仍 228，最大滚动 184→140（自动计算）。
  - 显示页：`DISP_ROW_Y0` 102→58，标题 80→36。
  - 系统页：`BTN_REBOOT_Y` 104→60，版本行 80→36。
  - 更新页：版本行 80→36 / 102→58，状态 124→80，进度 192→148，
    用时 170→126，操作按钮 236→192。
- **⫷ 豆腐块根因**：主字体 AlibabaPuHuiTi 不含 U+2AF7，渲染为方框（tofu）。
  `gen_font_cn.py` 新增 `WIDE_FONT_PATH = C:\Windows\Fonts\seguisym.ttf`，
  仅宽字形 `⫷` 改用 Segoe UI Symbol 渲染，重新生成 `font_cn.h`；
  位图由方框变为左向箭头/双尖括号，预览中各设置页右上角均正常显示。
- `tools/ui_preview_audit.py`：`head(...,compact=True)` 默认不再画 y=74 线，
  一级菜单传 `compact=False` 保持原样；各页坐标同步上移，
  网络页标题也按滚动量裁剪；13 个界面状态审计全部通过。
- 一级菜单页仍保留之前布局（顶行“设置”+ y=28/y=74 两条线与空白带），
  本轮未改动。
- `idf.py build` 通过，app 大小 0x11e3a0；当前源码固件版本 17.6.27
  （`version_build.txt` 已自增到 28）。本轮未烧录、未触发 OTA、未推送 git。

## USB 全量烧录（2026-11-29，用户再次明确要求“烧录”）

- 执行 `. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1';
  idf.py -C Winsp32_Screen_Controler -p COM3 -b 460800 flash`。
- bootloader / partition-table / ota_data_initial / app 全部写入并
  `Hash of data verified.`，结束 `Hard resetting via RTS pin... Done`。
- 实际烧录镜像应用版本 **17.6.29**（`version_build.txt` 最终自增到 30；
  `flash` 隐含 `all`，配置期版本 28→29，镜像为 17.6.29）。
- 本次镜像包含：二级页紧凑头部（删除空标题行/内容上移 44px）、
  `⫷` 改用 Segoe UI Symbol 生成的 30×20 字形、
  二级页顶行页面名称、一级菜单无“硬件菜单”、分钟值 `#d6ecf0` 等。
- 全程未触发任何 OTA 操作，未推送 git。

## 一级菜单页也移除空白标题行（2026-11-29）

- 用户指出二级页空行已修，一级菜单同样有空白带不应保留。
- `ui_internal.h`：`MENU_VIEW_TOP` 80→36（`MENU_VIEW_BOTTOM` 仍 228）。
- `ui_settings_menu.c`：删除 `ui_fill_rect(0,74,...)`；菜单项整体上移 44px，
  最大滚动由 108 变为 64（4*64-(228-36)），点击判定随宏自动生效。
- `tools/ui_preview_audit.py`：`menu()` 改用紧凑 `head()`，坐标 80→36、
  最大滚动 108→64；`menu_top/menu_bottom` 预览均通过，顶部/底部各 3 项可见，
  返回按钮 `⫷` 正常显示。13 个界面状态审计全部通过。
- `idf.py build` 通过，app 大小 0x11e390；当前源码固件版本 17.6.30
  （`version_build.txt` 已自增到 31）。本轮未烧录、未触发 OTA、未推送 git。

## 修复一二级菜单触摸滚动方向反转（2026-11-29）

- 用户反馈：设置页触摸上下滑动时，页面内容移动方向与手指滑动方向相反。
- 根因：`ui_scroll_by(dy)` 增加 scroll，而页面绘制用 `内容Y = 基准Y - scroll`；
  `main.c` 原先把 `dy_poll = 当前Y - 上一轮Y` 直接传给 `ui_scroll_by`，
  手指下滑（dy>0）导致 scroll 增大、内容反而上移。
- `main/app/main.c`：改为 `scroll_delta = -dy_poll` 再传给 `ui_scroll_by()`，
  `drag_scroll` 同步累计实际 scroll 量；效果为内容跟随手指：
  上滑查看下方内容，下滑回到上方，一级菜单与网络信息页同时生效。
- `idf.py build` 通过，app 大小 0x11e390；当前源码固件版本 17.6.31
  （`version_build.txt` 已自增到 32）。本轮未烧录、未触发 OTA、未推送 git。

## 时钟页背景色改为 #161823（2026-11-29）

- 用户要求时钟页背景色为 `#161823`；换算 RGB565 = `0x10C4`
  （R5=2 / G6=6 / B5=4）。
- `ui_font.h`：`C_CLOCK_BG` 由 `0x3968` 改为 `0x10C4` 并加注释。
- `tools/ui_preview_audit.py`：`COL["C_CLOCK_BG"]` 同步更新；时钟预览
  确认为深色背景，小时 `#f0f0f4` / 分钟 `#d6ecf0` 保持不变；
  13 个界面状态审计全部通过。
- `idf.py build` 通过，app 大小 0x11e390；当前源码固件版本 17.6.32
  （`version_build.txt` 已自增到 33）。本轮未烧录、未触发 OTA、未推送 git。

## USB 全量烧录（2026-11-29，用户再次明确要求“烧录”）

- 执行 `. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1';
  idf.py -C Winsp32_Screen_Controler -p COM3 -b 460800 flash`。
- bootloader / partition-table / ota_data_initial / app 全部写入并
  `Hash of data verified.`，结束 `Hard resetting via RTS pin... Done`。
- 实际烧录镜像应用版本 **17.6.34**（`version_build.txt` 最终自增到 35；
  `flash` 隐含 `all`，配置期版本 33→34，镜像为 17.6.34）。
- 本次镜像包含：一级菜单与二级页紧凑头部、自然方向触摸滚动、
  `⫷` 正确字形、二级页顶行页面名、时钟页背景 `#161823`、
  小时 `#f0f0f4` / 分钟 `#d6ecf0` 等全部改动。
- 全程未触发任何 OTA 操作，未推送 git。

## 时钟页背景改为纯黑 #000000（2026-11-29，推送后新要求）

- 用户要求时间屏幕背景改为 `#000000`。
- `ui_font.h`：`C_CLOCK_BG` 由 `0x10C4` 改为 `0x0000`；
  `tools/ui_preview_audit.py` 的 `COL["C_CLOCK_BG"]` 同步更新。
- 13 个界面状态审计全部通过；小时 `#f0f0f4` / 分钟 `#d6ecf0` 不变。
- `idf.py build` 通过，app 大小 0x11e390；当前源码固件版本 17.6.35
  （`version_build.txt` 已自增到 36）。
- 本轮发生在用户上次“推送 git / 结束今日工作”之后，当时尚未烧录、未推送 git、未触发 OTA。

## 发布 v17.6.35 Release（2026-11-29，用户明确要求“推送 Releases”）

- 当前源码/构建版本 v17.6.35（app SHA256 `FC18C5655CA1E...846097B`）。
- 生成发布资产到仓库根 `firmware/`：`Winsp32_Screen_Controler.bin`（固定名）、
  `Winsp32_Screen_Controler_v17.6.35_ota.bin`、`Winsp32_Screen_Controler_v17.6.35_full_flash.zip`、
  `ota-v17.6.35/` 四个拆件；删除上一版 v17.6.0 资产并在 `.gitignore` 中排除。
- 新增 `RELEASE_NOTES_v17.6.35.md`，同步更新根目录 README、`Winsp32_Screen_Controler/README.md`
  与 `01-项目经验总结.md` 的版本说明。
- 用户明确要求推送 Release，按流程先提交并推送包含 `.codebuddy/` 的项目记忆
  （提交 `60a8b22 release: v17.6.35 firmware assets and release notes`）。
- 已创建 GitHub Release **v17.6.35**，id `461702149`，
  URL https://github.com/fjkdashg/Winsp32_Screen_Controler/releases/tag/v17.6.35；
  上传 7 个资产：版本 OTA bin、全量烧录 zip、四个拆件（含固定名 `Winsp32_Screen_Controler.bin`）、
  Release Notes，API 只读复核资产数量与大小均正确。
- 一次性上传脚本 `tools/_release_17635.ps1` 已删除。
- 未触发设备 OTA；升级必须由用户本人操作。

## Release Notes 不纳入 git（2026-11-29，用户明确要求）

- 用户要求 `RELEASE_NOTES_*.md` 不推送 git。
- `.gitignore` 新增 `RELEASE_NOTES_*.md`；对已跟踪的 14 个发布说明文件执行
  `git rm --cached -- ":(glob)**/RELEASE_NOTES_*.md"`，仅从索引移除，本地文件保留。
- `README.md` 发布流程补充说明：发布说明仅作为 GitHub Release 资产分发，不纳入 git。
- 后续发版仍会生成本地 `RELEASE_NOTES_vX.Y.Z.md` 并上传 Release，但不提交/推送到仓库。

## 构建并发布 v17.6.36（2026-11-29，用户要求“构建，推送git和Releases”）

- 执行 `idf.py clean` + `idf.py build`，确保构建序号递增；镜像版本 **v17.6.36**
  （`version_build.txt` 现为 37，下一次构建会从 37 递增），app SHA256
  `2214AEBCFF3ED5AFCC264FCA1924CE730EAA0808E24DBB028F8C00449A539423`。
- 生成 `firmware/` 资产：`Winsp32_Screen_Controler.bin`、`Winsp32_Screen_Controler_v17.6.36_ota.bin`、
  `Winsp32_Screen_Controler_v17.6.36_full_flash.zip`、`ota-v17.6.36/` 四个拆件；
  删除 v17.6.35 资产并在 `.gitignore` 中排除。
- 本地生成 `RELEASE_NOTES_v17.6.36.md`（不提交 git，仅上传 Release）；
  根目录 README、`Winsp32_Screen_Controler/README.md`、`01-项目经验总结.md`
  的版本说明更新到 v17.6.36。
- 已按流程提交并推送包含 `.codebuddy/` 的项目记忆
  （提交 `2913d62 release: v17.6.36 firmware assets and docs`）。
- 已创建 GitHub Release **v17.6.36**，id `461707600`，
  URL https://github.com/fjkdashg/Winsp32_Screen_Controler/releases/tag/v17.6.36；
  上传 7 个资产：版本 OTA bin、全量烧录 zip、四个拆件（含固定名 `Winsp32_Screen_Controler.bin`）、
  Release Notes，API 只读复核资产数量与大小均正确。
- 一次性上传脚本 `tools/_release_17636.ps1` 已删除。
- 未触发设备 OTA；升级必须由用户本人操作。
