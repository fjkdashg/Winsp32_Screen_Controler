# 项目记忆：Winsp32_Screen_Controler / display-auto-rotate

> **精简整理 2026-12-19（v20.0.1 发布后）**：本文件原为 v17 时代逐版本流水账（约 640 行），
> 含大量已失效内容（C 盘旧 ESP-IDF 路径、jsDelivr CDN 回退、仓库 `firmware/` 目录发布、
> Python 端 `SensorAutoRotate.exe`、逐版本 UI 坐标/字体规格/构建号）。
> 按要求「仅保留最新有效记忆」清理，历史细节见 git 历史与各日期日志（只读追溯，勿据此决策）。

## 当前权威记忆（请以此为准）

- **构建 / 编译 / 工具链 / 烧录 / 发布**：`.workbuddy/memory/BUILD-TOOLS.md`
  —— 环境路径、激活方式、固件与 Win 端构建、版本规则、烧录、打包与 GitHub API 发布、字体工具、构建后动作。
- **项目概览 / 架构约定 / 关键坑**：`.workbuddy/memory/MEMORY.md`（精简版）。
- **历史过程**：`.workbuddy/memory/YYYY-MM-DD.md`（append-only，仅追溯）。

## 当前有效状态速览（v20.0.1）

- 固件源码 `Winsp32_Screen_Controler/`（ESP-IDF v6.1，工具链全在 `E:\.espressif`）；
  Win 端源码 `Winsp32_WindowsHost/`（.NET 8 WinForms，2026-12-19 由 `host/SensorAutoRotateCSharp` 迁入）。
- 版本规则 M.m.b，固件与 Win 端一致；最新 Release `v20.0.1`（固件镜像与 Win exe 均为 20.0.1）。
- 固件是屏幕方向唯一判定者，经 CDC 上报 `ROT <quad>`，Win 端只执行；OTA 固件仅走 Release 资产直连。
- 协作规则（2026-12-19 更新）：BOOT+插拔 Type-C 物理烧录须确认用户在场；OTA/CDC 更新可由 AI 自动执行；构建 Win 端后杀旧实例并重启。
