#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""
SensorAutoRotate — 传感器转屏代理（开机自启动，打包为单文件 exe）

数据源：Windows HID 加速度计（ESP32-S3 板载 QMI8658，VID_303A&PID_1014）。
不用 SimpleOrientationSensor(SDO)：实测固件加速度轴映射与板子物理姿态
相差 90°（板子平放时重力落在 HID X 轴上），导致 SDO 恰好卡在扇区边界
来回抖动。改为用加速度原始向量自行判定，带迟滞防抖。

判定模型（双姿态标定）：
  --calibrate 标定 0° 姿态重力向量 g0；--calibrate 90 标定 90° 姿态 g90。
  两者叉积给出旋转轴（板子法向）。运行时取当前重力 g：
    a = g·g0, b = g·g90（板平面内投影）
    - hypot(a,b) < FLAT_THRESHOLD（板子接近水平/平放）：保持现状不转屏
    - 否则 θ = atan2(b, a)，取最近 90° 扇区，距扇区中心 < EDGE_MARGIN
      才生效（迟滞），再加 angle_offset 微调。
  板子按"面对自己转方向盘"方式旋转时，0/90/180/270 姿态分别得到
  θ=0/90/180/270，转向与基准全自动学习。

命令行：
  (无参数)           常驻模式：托盘图标 + 轮询加速度计，姿态稳定后自动转屏
  --once             读取一次加速度并显示判定结果（诊断）
  --calibrate        把当前板子姿态标定为 0°（保存到 config.json）
  --calibrate 90     把当前板子姿态标定为 90°（顺时针转 90° 后执行）
  --set 0|90|180|270 立即旋转主显示器（测试）
  --remove-autorun   移除开机自启动注册表项

托盘：运行时在系统托盘显示图标；右键菜单含「显示状态 / WiFi同步 / 本地固件更新 / 打开日志 / 退出」。
「WiFi同步」扫描可用 Wi-Fi，用户选择 SSID 并手动输入密码，经 CDC 口写入 ESP32 的 NVS 配置。
「本地固件更新」选本地 bin，经 CDC 口写入设备备用 OTA 分区，校验后触发重启生效
（设备端协议见固件 main/ota_cdc.c；不访问网络、无需按 BOOT 进 ROM 模式）。
常驻时另起后台线程每秒采集本机 CPU/内存/GPU/显存/网速/活动磁盘占用，
以 SYS 帧写入 CDC 口供固件页面 2 实时显示；WiFi同步和本地固件更新时会临时让出串口。
单实例：检测到已有进程时弹窗询问，确认后结束旧进程并由本实例接管。

配置：%LOCALAPPDATA%\SensorAutoRotate\config.json
日志：%LOCALAPPDATA%\SensorAutoRotate\log.txt
"""

import argparse
import atexit
import csv
import ctypes
import ctypes.wintypes as wt
import io
import json
import math
import os
import queue
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback

# ---------------------------------------------------------------------------
# 可调参数
# ---------------------------------------------------------------------------
INVERT_ANGLE = False     # 转动方向映射相反时改为 True（θ 取负）
ANGLE_OFFSET = 0         # 角度整体偏移（0/90/180/270），按实测定
FLAT_THRESHOLD = 0.45    # 垂直分量低于此值(g)视为平放姿态（约 27°）
EDGE_MARGIN = 25.0       # 倾斜姿态距 90° 扇区中心超过此角度则不判定
STABLE_POLLS = 3         # 判定结果连续稳定 N 次(每次 0.5s)才转屏
POLL_SEC = 0.5
G_MIN, G_MAX = 0.6, 1.5  # 合模态范围，超出视为晃动

CONF_DIR = os.path.join(os.environ.get("LOCALAPPDATA", "."), "SensorAutoRotate")
CONF_FILE = os.path.join(CONF_DIR, "config.json")

# 常驻时每秒向固件页面 2 上报本机硬件占用；WiFi同步/本地固件更新时临时让出 CDC 口
_SYSINFO = None
_LOCAL_FLASH_BUSY = False   # 防止连点「本地固件更新」起多个 worker 线程（Tk 跨线程会崩）


# ---------------------------------------------------------------------------
# 日志：按"日"分文件（log-YYYYMMDD.txt），自动清理 2 天前的日志
# ---------------------------------------------------------------------------
LOG_KEEP_DAYS = 2          # 保留最近 2 天（今天 + 昨天）
_last_cleanup_day = None

def log_path():
    """当前日志文件路径：log-YYYYMMDD.txt（按日分文件）"""
    os.makedirs(CONF_DIR, exist_ok=True)
    return os.path.join(CONF_DIR, "log-%s.txt" % time.strftime("%Y%m%d"))

def cleanup_old_logs():
    """删除 2 天前的日志文件（保留今天与昨天）及旧版单文件 log.txt"""
    keep = set()
    now = time.time()
    for d in range(LOG_KEEP_DAYS):
        keep.add("log-%s.txt" % time.strftime("%Y%m%d", time.localtime(now - 86400 * d)))
    try:
        for name in os.listdir(CONF_DIR):
            if name == "log.txt":
                os.remove(os.path.join(CONF_DIR, name))   # 旧版单文件，迁移后移除
                continue
            if name.startswith("log-") and name.endswith(".txt") and name not in keep:
                os.remove(os.path.join(CONF_DIR, name))
    except OSError:
        pass

def log(msg):
    global _last_cleanup_day
    try:
        today = time.strftime("%Y%m%d")
        if _last_cleanup_day != today:
            cleanup_old_logs()
            _last_cleanup_day = today
        p = log_path()
        if os.path.exists(p) and os.path.getsize(p) > 512 * 1024:
            os.remove(p)
        with open(p, "a", encoding="utf-8") as f:
            f.write("[%s] %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), msg))
    except OSError:
        pass

# ---------------------------------------------------------------------------
# 退出原因日志 + 心跳
# 外部强杀（任务管理器等）无法在进程内捕获，只能靠 heartbeat.txt 最后时间判断。
# ---------------------------------------------------------------------------
_PROC_START = time.time()
_EXIT_REASON = "未指定（未调用 set_exit_reason）"
HEARTBEAT_FILE = os.path.join(CONF_DIR, "heartbeat.txt")

def set_exit_reason(reason):
    global _EXIT_REASON
    _EXIT_REASON = reason

def log_exit_reason():
    try:
        log("进程退出: pid=%d ppid=%d uptime=%.0fs reason=%s" % (
            os.getpid(), os.getppid(), time.time() - _PROC_START, _EXIT_REASON))
    except Exception:
        pass

atexit.register(log_exit_reason)

def _signal_exit(signum, frame):
    set_exit_reason("收到信号 %d" % signum)
    raise SystemExit(0)

for _sig_name in ("SIGTERM", "SIGINT", "SIGBREAK"):
    _sig = getattr(signal, _sig_name, None)
    if _sig is not None:
        try:
            signal.signal(_sig, _signal_exit)
        except (ValueError, OSError):
            pass

def _heartbeat_loop(stop):
    """每 5 秒写一次心跳；进程被外部结束时最后时间即死亡时间。"""
    while not stop.is_set():
        try:
            with open(HEARTBEAT_FILE, "w", encoding="utf-8") as f:
                f.write("%.3f pid=%d\n" % (time.time(), os.getpid()))
        except OSError:
            pass
        stop.wait(5.0)

def _place_on_screen(win, where="center"):
    """窗口定位：center = 屏幕居中，br = 右下角（大致避开任务栏）。
    必须在控件布局完成后、mainloop 之前调用。"""
    win.update_idletasks()
    sw = win.winfo_screenwidth()
    sh = win.winfo_screenheight()
    w = win.winfo_reqwidth()
    h = win.winfo_reqheight()
    if where == "br":
        x = sw - w - 40
        y = sh - h - 90
    else:
        x = (sw - w) // 2
        y = (sh - h) // 2
    win.geometry("+%d+%d" % (max(0, x), max(0, y)))

def copyable_dialog(title, message, parent=None, buttons=None):
    """文本可选中复制的弹窗；buttons=[(标签, 返回值)]，返回所点按钮的值"""
    import tkinter as tk
    from tkinter import ttk

    result = {"value": None}
    root = tk.Toplevel(parent) if parent is not None else tk.Tk()
    root.title(title)
    root.resizable(True, True)
    try:
        root.iconbitmap(_resource_path("旋转屏幕.ico"))
    except Exception:
        pass

    frame = ttk.Frame(root, padding=10)
    frame.pack(fill="both", expand=True)

    text_widget = tk.Text(frame, wrap="word", height=8, width=62)
    text_widget.insert("1.0", message)
    text_widget.configure(state="disabled")
    text_widget.pack(side="left", fill="both", expand=True)

    scroll = ttk.Scrollbar(frame, orient="vertical", command=text_widget.yview)
    scroll.pack(side="right", fill="y")
    text_widget.configure(yscrollcommand=scroll.set)

    def copy_all():
        root.clipboard_clear()
        root.clipboard_append(message)

    btn_frame = ttk.Frame(root, padding=(10, 0, 10, 10))
    btn_frame.pack(fill="x")
    ttk.Button(btn_frame, text="复制全部", command=copy_all).pack(side="left")

    def make_command(value):
        def _cmd():
            result["value"] = value
            root.destroy()
        return _cmd

    for label, value in (buttons or [("关闭", None)]):
        ttk.Button(btn_frame, text=label, command=make_command(value)).pack(side="right", padx=(6, 0))

    _place_on_screen(root, "center")

    if parent is not None:
        root.transient(parent)
        root.grab_set()
        root.wait_window()
    else:
        root.mainloop()
    return result["value"]

def info_box(text, title="SensorAutoRotate"):
    """独立线程弹窗：文本可选中复制，避免阻塞托盘消息循环"""
    def _box():
        copyable_dialog(title, text)
    threading.Thread(target=_box, daemon=True).start()

def show(msg):
    if getattr(sys, "frozen", False):
        info_box(msg)
    else:
        print(msg)

# ---------------------------------------------------------------------------
# 配置读写
# ---------------------------------------------------------------------------
def load_config():
    try:
        with open(CONF_FILE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}

def save_config(cfg):
    os.makedirs(CONF_DIR, exist_ok=True)
    with open(CONF_FILE, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)

# ---------------------------------------------------------------------------
# WiFi 同步：扫描可用 Wi-Fi，用户选择 SSID 并手动输入密码，经 CDC 写入 NVS
# ---------------------------------------------------------------------------
def _netsh(args):
    try:
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
        r = subprocess.run(["netsh"] + args, capture_output=True, text=True,
                           encoding="utf-8", errors="ignore", timeout=15,
                           creationflags=flags)
        return r.stdout or ""
    except Exception as e:
        log("netsh %s 失败: %r" % (" ".join(args), e))
        return ""

def _powershell(command):
    try:
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
        r = subprocess.run(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", command],
            capture_output=True, text=True, encoding="utf-8", errors="ignore",
            timeout=15, creationflags=flags)
        return r.stdout or ""
    except Exception as e:
        log("powershell 查询失败: %r" % e)
        return ""

def _profile_names(output):
    names = []
    for line in output.splitlines():
        if ":" not in line:
            continue
        value = line.split(":", 1)[1].strip()
        if value and not value.startswith("<") and not set(value) <= {"-"}:
            names.append(value)
    return names

def scan_wifi_networks():
    """返回可用 SSID 列表；扫描失败时退回已保存配置文件和当前连接名"""
    ssids = []
    profiles = _profile_names(_netsh(["wlan", "show", "profiles"]))
    out = _netsh(["wlan", "show", "networks"])
    for line in out.splitlines():
        m = re.match(r"^\s*SSID\s*\d+\s*:\s*(.+?)\s*$", line)
        if m:
            name = m.group(1).strip()
            for profile in profiles:
                if name == profile or name.startswith(profile + " ") or profile in name:
                    name = profile
                    break
            if name and name not in ssids:
                ssids.append(name)
    if ssids:
        return ssids

    current = _powershell(
        r"(Get-NetConnectionProfile | "
        r"Where-Object {$_.InterfaceAlias -match 'Wi-?Fi|WLAN'} | "
        r"Select-Object -First 1).Name").strip()
    if current:
        for profile in profiles:
            if current == profile or current.startswith(profile + " ") or profile in current:
                current = profile
                break
        if current not in profiles:
            profiles.insert(0, current)
    return profiles

def find_firmware_cdc_port():
    """按 VID_303A + PID_1014 找 ESP32 HID 复合设备里的 CDC 串口"""
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    for p in list_ports.comports():
        hwid = (p.hwid or "").upper()
        if "303A" in hwid and "1014" in hwid:
            return p.device
    return None

def send_wifi_to_firmware(ssid, password):
    """下发 WiFi 配置；先让 PC 状态上报释放 CDC 口。"""
    if _SYSINFO is not None:
        _SYSINFO.pause()
    try:
        return _send_wifi_to_firmware_impl(ssid, password)
    finally:
        if _SYSINFO is not None:
            _SYSINFO.resume()

def _send_wifi_to_firmware_impl(ssid, password):
    """把用户选择的 SSID/密码下发到设备。返回 (ok, 用户可见消息)，不回显密码。"""
    ssid = (ssid or "").strip()
    password = password or ""
    if not ssid or " " in ssid:
        return False, "SSID 不能为空，也不能包含空格。"
    if not password:
        return False, "请输入 Wi-Fi 密码。"

    port = find_firmware_cdc_port()
    if not port:
        return False, "未找到固件 CDC 串口（VID_303A/PID_1014），请确认设备已连接。"

    try:
        import serial
    except ImportError:
        return False, "缺少 pyserial，请重装程序或运行 python -m pip install pyserial。"

    # CDC OUT 端点需要 HID Feature 保活；保活在本进程内完成，不另起外部进程
    stop_keepalive = None
    try:
        from hid_keepalive import start as start_hid_keepalive
        stop_keepalive = start_hid_keepalive(log)
    except Exception as e:
        log("HID保活启动失败: %r" % e)
    log("HID Feature 保活: %s" % ("已启动" if stop_keepalive else "未启动"))
    if stop_keepalive is None:
        stop_keepalive = lambda: None

    ser = None
    last_error = None
    try:
        for attempt in range(3):
            try:
                ser = serial.Serial(port, 115200, timeout=0.1, write_timeout=1.0)
                break
            except Exception as e:
                last_error = e
                log("打开 %s 失败(第%d次): %r" % (port, attempt + 1, e))
                if attempt < 2:
                    time.sleep(0.8)

        if ser is None:
            detail = repr(last_error) if last_error else "未知错误"
            if "PermissionError" in detail or "拒绝访问" in detail:
                return False, ("无法打开 %s：端口正被其他程序占用。"
                               "请关闭 CDC 日志窗口/其他串口工具后重试。" % port)
            return False, "无法打开 %s：%s" % (port, detail)

        confirmed = False
        ser.dtr = True
        time.sleep(0.3)
        ser.reset_input_buffer()
        ser.write(("WIFI %s %s\n" % (ssid, password)).encode("utf-8"))
        ser.flush()

        # 等待设备确认（NVS 写入 + WiFi 启动日志可能需要数秒）
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            line = ser.readline()
            if not line:
                continue
            text = line.decode("utf-8", errors="replace")
            log("wifi sync: " + text.rstrip())
            if "credentials saved" in text.lower():
                confirmed = True
                break

        if confirmed:
            return True, ("WiFi 已同步到设备（SSID=%s，端口=%s）。\n"
                          "密码已写入设备 NVS，未在日志中显示。" % (ssid, port))
        return True, ("已向设备发送 WiFi 配置（SSID=%s，端口=%s）。\n"
                      "请在设备 -1 页 NETWORK INFO 确认连接状态。" % (ssid, port))
    except Exception as e:
        log("WiFi同步失败: %r" % e)
        return False, "下发失败：%r" % e
    finally:
        stop_keepalive()
        if ser is not None:
            try:
                ser.close()
            except Exception:
                pass

def show_wifi_sync_dialog():
    """弹出 SSID 选择 + 密码输入窗口，点“下发”后写入设备"""
    import tkinter as tk
    from tkinter import ttk

    networks = scan_wifi_networks()
    root = tk.Tk()
    root.title("WiFi同步")
    root.resizable(False, False)
    try:
        root.iconbitmap(_resource_path("旋转屏幕.ico"))
    except Exception:
        pass

    ssid_var = tk.StringVar(value=networks[0] if networks else "")
    pwd_var = tk.StringVar()
    show_var = tk.BooleanVar(value=False)

    ttk.Label(root, text="选择 Wi-Fi（SSID）：").grid(row=0, column=0, sticky="w", padx=12, pady=(12, 4))
    combo = ttk.Combobox(root, textvariable=ssid_var, values=networks, width=30)
    combo.grid(row=0, column=1, sticky="ew", padx=(4, 4), pady=(12, 4))
    ttk.Button(root, text="刷新", command=lambda: refresh_networks()).grid(
        row=0, column=2, padx=(4, 12), pady=(12, 4))

    ttk.Label(root, text="密码：").grid(row=1, column=0, sticky="w", padx=12, pady=4)
    pwd_entry = ttk.Entry(root, textvariable=pwd_var, show="*", width=30)
    pwd_entry.grid(row=1, column=1, columnspan=2, sticky="ew", padx=(4, 12), pady=4)
    ttk.Checkbutton(root, text="显示密码", variable=show_var,
                    command=lambda: pwd_entry.configure(show="" if show_var.get() else "*")).grid(
        row=2, column=1, sticky="w", padx=4, pady=(0, 6))

    status_text = tk.Text(root, wrap="word", height=2, width=52)
    status_text.grid(row=3, column=0, columnspan=3, sticky="w", padx=12, pady=(0, 8))
    status_text.insert("1.0", "选择 SSID 并输入密码后点击“下发”。")
    status_text.configure(state="disabled")

    def set_status(msg):
        status_text.configure(state="normal")
        status_text.delete("1.0", "end")
        status_text.insert("1.0", msg)
        status_text.configure(state="disabled")

    def refresh_networks():
        nets = scan_wifi_networks()
        combo["values"] = nets
        if nets and ssid_var.get() not in nets:
            ssid_var.set(nets[0])
        set_status("已扫描到 %d 个网络。" % len(nets) if nets else "未扫描到网络，可直接输入 SSID。")

    def submit():
        ssid = ssid_var.get().strip()
        password = pwd_var.get()
        if not ssid or not password:
            copyable_dialog("WiFi同步", "请选择/输入 SSID 并填写密码。", parent=root)
            return
        if " " in ssid:
            copyable_dialog("WiFi同步", "SSID 不能包含空格。", parent=root)
            return
        set_status("正在下发到设备，请稍候…")
        root.update_idletasks()

        def finish(ok, msg):
            set_status(msg)
            copyable_dialog("WiFi同步" if ok else "WiFi同步失败", msg, parent=root)

        def work():
            ok, msg = send_wifi_to_firmware(ssid, password)
            log("WiFi同步(手动): %s" % msg)
            root.after(0, lambda: finish(ok, msg))

        threading.Thread(target=work, daemon=True).start()

    btn_frame = ttk.Frame(root)
    btn_frame.grid(row=4, column=0, columnspan=3, sticky="e", padx=12, pady=(0, 12))
    ttk.Button(btn_frame, text="取消", command=root.destroy).pack(side="right", padx=(6, 0))
    ttk.Button(btn_frame, text="下发", command=submit).pack(side="right")

    _place_on_screen(root, "center")
    root.mainloop()

# ---------------------------------------------------------------------------
# 固件 CDC 直传：选本地 bin -> CDC 传输写入设备备用 OTA 分区 -> 重启生效。
# 与固件侧 ota_cdc.c 协议一一对应；不访问网络，无需按 BOOT 进 ROM 模式。
# ---------------------------------------------------------------------------
FLASH_BLOCK = 2048                      # 每帧 payload 大小（<= OTA_CDC_FRAME_MAX）
FLASH_ACK_TIMEOUT = 8.0
FLASH_RETRIES = 3

def _parse_version(s):
    """'v17.5.0' -> (17,5,0)；解析失败返回 None"""
    if not s:
        return None
    m = re.search(r"(\d+)\.(\d+)\.(\d+)", str(s))
    return tuple(int(x) for x in m.groups()) if m else None

def _crc16_ccitt(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc

def read_device_version(ser, timeout=3.0):
    """向设备发 VER 并解析当前固件版本，失败返回 None"""
    try:
        ser.reset_input_buffer()
        ser.write(b"VER\n")
        ser.flush()
    except Exception:
        return None
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = ser.readline()
        if not line:
            continue
        text = line.decode("utf-8", errors="replace")
        m = re.search(r"firmware version:\s*(\d+\.\d+\.\d+)", text, re.I)
        if m:
            return m.group(1)
    return None

def _open_cdc_port(port, tries=3, delay=0.8):
    import serial
    ser = None
    last_error = None
    for attempt in range(tries):
        try:
            ser = serial.Serial(port, 115200, timeout=0.5, write_timeout=3.0)
            ser.dtr = True
            time.sleep(0.3)
            ser.reset_input_buffer()
            return ser
        except Exception as e:
            last_error = e
            log("打开 %s 失败(第%d次): %r" % (port, attempt + 1, e))
            if attempt < tries - 1:
                time.sleep(delay)
    raise IOError("无法打开 %s：%r" % (port, last_error))

def _read_reply_line(ser):
    """读一行（跳过空行与 ESP-IDF 日志行）；返回原始文本或 None"""
    line = ser.readline()
    if not line:
        return None
    text = line.decode("utf-8", errors="replace").strip("\r\n")
    if not text or re.match(r"^[IWE]\s*\(\d+\)", text):
        return None
    return text

def transfer_firmware(ser, file_path, on_progress, on_status, cancel_event):
    """按 OTA-CDC 协议把固件写入设备。失败抛异常（设备侧有 60s 超时兜底）。"""
    size = os.path.getsize(file_path)
    sha = __import__("hashlib").sha256(open(file_path, "rb").read()).hexdigest().upper()

    on_status("进入刷写模式（正在擦除分区，可能需要几秒）…")
    ser.reset_input_buffer()
    ser.write(("FLASH %d\n" % size).encode("ascii"))
    ser.flush()

    ready = False
    deadline = time.monotonic() + 30.0   # esp_ota_begin 整片擦除需要时间
    while time.monotonic() < deadline:
        if cancel_event.is_set():
            raise RuntimeError("用户取消")
        text = _read_reply_line(ser)
        if text == "READY":
            ready = True
            break
        if text and text.startswith("ERR "):
            raise RuntimeError("设备拒绝刷写：%s" % text)
    if not ready:
        raise RuntimeError("等待 READY 超时")

    on_status("正在传输固件…")
    sent = 0
    with open(file_path, "rb") as f:
        while sent < size:
            if cancel_event.is_set():
                raise RuntimeError("用户取消传输")
            block = f.read(FLASH_BLOCK)
            if not block:
                break
            frame = (b"\x01" + len(block).to_bytes(2, "little") + block +
                     _crc16_ccitt(block).to_bytes(2, "little"))
            acked = False
            for retry in range(FLASH_RETRIES):
                ser.write(frame)
                ser.flush()
                ack_deadline = time.monotonic() + FLASH_ACK_TIMEOUT
                while time.monotonic() < ack_deadline:
                    text = _read_reply_line(ser)
                    if not text:
                        continue
                    if text == "OK %d" % (sent + len(block)):
                        sent += len(block)
                        acked = True
                        break
                    if text == "ERR CRC":
                        log("块重试(CRC) @%d" % sent)
                        break
                    if text.startswith("ERR "):
                        raise RuntimeError("设备报错：%s" % text)
                if acked:
                    break
            if not acked:
                raise RuntimeError("块 %d 传输失败（已重试 %d 次）" % (sent, FLASH_RETRIES))
            on_progress(sent, size)

    on_status("校验镜像…")
    ser.reset_input_buffer()
    device_sha = None
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline:
        text = _read_reply_line(ser)
        if text and text.startswith("SHA "):
            device_sha = text[4:].strip().upper()
            break
        if text and text.startswith("ERR "):
            raise RuntimeError("设备报错：%s" % text)
    if device_sha is None:
        raise RuntimeError("等待镜像校验(SHA)超时")
    if device_sha != sha:
        ser.write(b"FLASHFAIL\n")
        ser.flush()
        raise RuntimeError("SHA256 校验失败：\n本地 %s\n设备 %s" % (sha[:16] + "…", device_sha[:16] + "…"))

    on_status("校验通过，触发设备重启…")
    ser.write(b"FLASHOK\n")
    ser.flush()
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        text = _read_reply_line(ser)
        if text == "REBOOTING":
            return device_sha
        if text and text.startswith("ERR "):
            raise RuntimeError("设备报错：%s" % text)
    raise RuntimeError("等待设备重启确认超时")

def wait_device_reboot(expected_version, on_status, cancel_event, timeout=90):
    """等设备重启完成并确认新版本。返回 (ok, message)"""
    on_status("设备重启中，等待重新上线…")
    time.sleep(8)
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if cancel_event.is_set():
            return False, "已取消"
        try:
            port = find_firmware_cdc_port()
            if port:
                try:
                    ser = _open_cdc_port(port)
                except IOError:
                    time.sleep(2)
                    continue
                try:
                    ver = read_device_version(ser, timeout=2.0)
                finally:
                    try:
                        ser.close()
                    except Exception:
                        pass
                if ver:
                    if expected_version and ver == expected_version.lstrip("v"):
                        return True, "固件已更新到 %s" % ver
                    return True, "设备已上线，当前版本 %s" % ver
            time.sleep(2)
        except Exception as e:
            log("等待设备上线异常: %r" % e)
            time.sleep(2)
    return False, "未能在 %d 秒内确认设备版本（可稍后用「显示状态」检查）" % timeout

class _FlashProgressWindow:
    """固件更新进度窗口（在 worker 线程创建并拥有自己的 Tk mainloop；
    worker 通过消息队列更新 UI，避免跨线程操作 Tk）"""

    def __init__(self, title="本地固件更新"):
        import tkinter as tk
        from tkinter import ttk
        self.cancelled = threading.Event()
        self._q = queue.Queue()
        self.root = tk.Tk()
        self.root.title(title)
        self.root.resizable(False, False)
        try:
            self.root.iconbitmap(_resource_path("旋转屏幕.ico"))
        except Exception:
            pass

        self.status_var = tk.StringVar(value="准备中…")
        ttk.Label(self.root, textvariable=self.status_var, width=52,
                  wraplength=380, anchor="w").grid(row=0, column=0, columnspan=2,
                                                   sticky="w", padx=12, pady=(12, 6))
        ttk.Label(self.root, text="传输：").grid(row=1, column=0, sticky="e", padx=12)
        self.tx = ttk.Progressbar(self.root, length=320, maximum=100)
        self.tx.grid(row=1, column=1, padx=(0, 12), pady=4)
        ttk.Button(self.root, text="取消", command=self.cancelled.set).grid(
            row=2, column=1, sticky="e", padx=12, pady=(6, 12))

        _place_on_screen(self.root, "center")
        self.root.after(100, self._poll)
        self.root.mainloop()

    def _poll(self):
        try:
            while True:
                kind, a, b = self._q.get_nowait()
                if kind == "status":
                    self.status_var.set(a)
                elif kind == "tx":
                    self.tx["maximum"] = 100
                    self.tx["value"] = a
        except queue.Empty:
            pass
        self.root.after(100, self._poll)

    def status(self, msg):
        self._q.put(("status", msg, None))

    def tx_progress(self, done, total):
        pct = min(100.0, done * 100.0 / total) if total else 0.0
        self._q.put(("tx", pct, None))

    def close(self):
        self.root.after(0, self.root.destroy)

# ---------------------------------------------------------------------------
# 本地固件直传：不经网络、不经 ROM 模式，选本地 bin 直接写入设备 OTA 分区
# 复用与固件 OTA 完全相同的 CDC 刷写协议（transfer_firmware）。
# ---------------------------------------------------------------------------
# 独立文件选择助手脚本：由系统 pythonw.exe 执行，不经过 PyInstaller。
# 托盘是 onefile frozen 进程，自 spawn 同一 exe 会在特定上下文静默 exit 5
# （bootloader 祖先链问题，Python 层拦不到）。改用标准 pythonw 执行本脚本，
# 完全没有 PyInstaller bootloader，从根上消除 exit 5。
_FW_PICKER_SCRIPT = r'''# -*- coding: utf-8 -*-
import sys, os, json, re, tkinter
from tkinter import filedialog
out = sys.argv[1]
res = {"status": "error", "path": None, "version": None, "error": None}
try:
    initial = sys.argv[2] if len(sys.argv) > 2 else None
    root = tkinter.Tk()
    root.withdraw()
    root.attributes("-topmost", True)
    try:
        root.lift(); root.focus_force()
    except Exception:
        pass
    path = filedialog.askopenfilename(
        title="选择本地固件 bin",
        initialdir=initial or None,
        filetypes=[("固件镜像", "*.bin"), ("所有文件", "*.*")],
        parent=root)
    try:
        root.destroy()
    except Exception:
        pass
    if not path:
        res["status"] = "cancel"
    else:
        ver = None
        m = re.search(r"(\d+\.\d+\.\d+)", os.path.basename(path))
        if m:
            ver = m.group(1)
        else:
            try:
                with open(path, "rb") as f:
                    m = re.search(rb"(\d+\.\d+\.\d+)", f.read(1024 * 1024))
                if m:
                    ver = m.group(1).decode("ascii")
            except Exception:
                pass
        res["status"] = "ok"
        res["path"] = path
        res["version"] = ver
except Exception:
    import traceback
    res["status"] = "error"
    res["error"] = traceback.format_exc()
try:
    with open(out, "w", encoding="utf-8") as f:
        json.dump(res, f, ensure_ascii=False)
except Exception:
    pass
'''


def _find_pythonw():
    """找系统 pythonw.exe（无控制台弹 Tk 框）。"""
    import shutil
    # 优先已知解释器目录
    for cand in (r"E:\Python313\pythonw.exe", r"E:\Python313\python.exe"):
        if os.path.isfile(cand):
            return cand
    found = shutil.which("pythonw.exe") or shutil.which("python.exe")
    return found


def _spawn_picker_pythonw(script_path, out_path):
    """用系统 pythonw.exe 执行独立助手脚本，返回 Popen 对象（失败返回 None）。"""
    pyw = _find_pythonw()
    if not pyw:
        return None
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    try:
        return subprocess.Popen([pyw, script_path, out_path, CONF_DIR],
                                stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL,
                                creationflags=creationflags,
                                close_fds=True)
    except Exception:
        return None


def _pick_local_firmware():
    """弹文件选择框，返回 (path, version_str_or_None)；取消返回 (None, None)。

    用系统 pythonw 跑独立助手脚本（非 PyInstaller），彻底避开 frozen 托盘
    self-spawn 的 exit 5。结果经 JSON 回传，父进程轮询 JSON 而非退出码。
    """
    fd, out_path = tempfile.mkstemp(prefix="sensor_fw_pick_", suffix=".json")
    os.close(fd)
    try:
        os.unlink(out_path)
    except OSError:
        pass
    script_path = os.path.join(CONF_DIR, "firmware_picker.py")
    try:
        with open(script_path, "w", encoding="utf-8") as f:
            f.write(_FW_PICKER_SCRIPT)
    except OSError as e:
        raise RuntimeError("无法写入文件选择助手脚本: %s" % e)
    try:
        log("文件选择助手启动（pythonw）")
        proc = _spawn_picker_pythonw(script_path, out_path)
        if proc is None:
            raise RuntimeError("无法启动文件选择助手（未找到 pythonw.exe）")

        deadline = time.time() + 300.0       # 总超时 5 分钟
        exit_grace = time.time() + 2.0       # 启动宽限 2 秒，避免误判
        gone_since = None
        while time.time() < deadline:
            if os.path.exists(out_path):
                try:
                    with open(out_path, "r", encoding="utf-8") as f:
                        txt = f.read().strip()
                    if txt:
                        result = json.loads(txt)
                        status = result.get("status")
                        log("文件选择助手结果: status=%s" % status)
                        if status == "cancel":
                            return None, None
                        if status == "ok":
                            return result.get("path"), result.get("version")
                        raise RuntimeError("文件选择助手异常: %s" %
                                           (result.get("error") or "未知错误"))
                except (ValueError, OSError):
                    pass
            # 助手进程若已退出且迟迟不写结果 → 判定崩溃，尽快释放 busy
            if proc.poll() is not None and time.time() > exit_grace:
                if gone_since is None:
                    gone_since = time.time()
                elif time.time() - gone_since > 1.5:
                    log("文件选择助手已退出但无结果 rc=%s" % proc.returncode)
                    raise RuntimeError("文件选择助手异常退出（未返回结果，rc=%s）" %
                                       proc.returncode)
            else:
                gone_since = None
            time.sleep(0.25)
        raise RuntimeError("文件选择助手超时（5 分钟内未返回结果）")
    finally:
        for p in (out_path,):
            try:
                os.unlink(p)
            except OSError:
                pass


def _run_firmware_picker_helper(out_path):
    """隐藏命令行入口：弹一次文件框，结果(JSON)写回 out_path。

    status: ok / cancel / error。**无论成功、取消还是异常都会写结果文件**，
    这样父进程靠轮询结果文件判断，而不再依赖子进程退出码（退出码在
    PyInstaller self-spawn 的祖先链里会出现无法解释的 5）。
    """
    result = {"status": "error", "path": None, "version": None, "error": None}

    def _write():
        try:
            with open(out_path, "w", encoding="utf-8") as f:
                json.dump(result, f, ensure_ascii=False)
        except OSError:
            pass

    try:
        import tkinter as tk
        from tkinter import filedialog
        root = tk.Tk()
        root.withdraw()
        root.attributes("-topmost", True)
        try:
            root.lift()
            root.focus_force()
        except Exception:
            pass
        log("文件选择助手: 打开 tkinter 文件选择框")
        path = filedialog.askopenfilename(
            title="选择本地固件 bin",
            initialdir=CONF_DIR,
            filetypes=[("固件镜像", "*.bin"), ("所有文件", "*.*")],
            parent=root)
        try:
            root.destroy()
        except Exception:
            pass
        if not path:
            log("文件选择助手: 用户取消")
            result["status"] = "cancel"
            _write()
            return 2
        # 版本：优先文件名，其次从二进制里找 x.y.z
        ver = _parse_version(os.path.basename(path))
        if ver is None:
            try:
                with open(path, "rb") as f:
                    data = f.read(1024 * 1024)
                m = re.search(rb"(\d+\.\d+\.\d+)", data)
                if m:
                    ver = _parse_version(m.group(1).decode("ascii"))
            except Exception:
                ver = None
        result["status"] = "ok"
        result["path"] = path
        result["version"] = ("%d.%d.%d" % ver if ver else None)
        log("文件选择助手: 已选择 " + path)
        _write()
        return 0
    except Exception:
        result["status"] = "error"
        result["error"] = traceback.format_exc()
        log("文件选择助手异常: %s" % result["error"])
        _write()
        return 1


def _pick_local_firmware_native():
    """在专用 STA 线程里调用 Win32 GetOpenFileNameW。"""
    import ctypes
    from ctypes import wintypes

    class OPENFILENAMEW(ctypes.Structure):
        _fields_ = [
            ("lStructSize", wintypes.DWORD),
            ("hwndOwner", wintypes.HWND),
            ("hInstance", wintypes.HINSTANCE),
            ("lpstrFilter", wintypes.LPCWSTR),
            ("lpstrCustomFilter", wintypes.LPWSTR),
            ("nMaxCustFilter", wintypes.DWORD),
            ("nFilterIndex", wintypes.DWORD),
            ("lpstrFile", wintypes.LPWSTR),
            ("nMaxFile", wintypes.DWORD),
            ("lpstrFileTitle", wintypes.LPWSTR),
            ("nMaxFileTitle", wintypes.DWORD),
            ("lpstrInitialDir", wintypes.LPCWSTR),
            ("lpstrTitle", wintypes.LPCWSTR),
            ("Flags", wintypes.DWORD),
            ("nFileOffset", wintypes.WORD),
            ("nFileExtension", wintypes.WORD),
            ("lpstrDefExt", wintypes.LPCWSTR),
            ("lCustData", wintypes.LPARAM),
            ("lpfnHook", wintypes.LPVOID),
            ("lpTemplateName", wintypes.LPCWSTR),
            ("pvReserved", wintypes.LPVOID),
            ("dwReserved", wintypes.DWORD),
            ("FlagsEx", wintypes.DWORD),
        ]

    OFN_EXPLORER = 0x00080000
    OFN_FILEMUSTEXIST = 0x00001000
    OFN_HIDEREADONLY = 0x00000004
    OFN_PATHMUSTEXIST = 0x00000800

    ole32 = ctypes.windll.ole32
    # OleInitialize = CoInitializeEx(STA) + OLE 初始化，Shell 文件框更稳。
    # 本线程是新建专用线程，正常返回 S_OK(0)；S_FALSE(1) 也需配对释放。
    hr = ole32.OleInitialize(None)
    com_ready = hr in (0, 1)
    if not com_ready:
        raise RuntimeError("OleInitialize 失败 HRESULT=0x%08X" % (hr & 0xFFFFFFFF))
    try:
        buf = ctypes.create_unicode_buffer(32768)
        ofn = OPENFILENAMEW()
        ofn.lStructSize = ctypes.sizeof(OPENFILENAMEW)
        ofn.hwndOwner = None
        ofn.lpstrFilter = "固件镜像 (*.bin)\0*.bin\0所有文件 (*.*)\0*.*\0\0"
        ofn.nFilterIndex = 1
        ofn.lpstrFile = ctypes.cast(buf, wintypes.LPWSTR)
        ofn.nMaxFile = len(buf)
        ofn.lpstrInitialDir = CONF_DIR
        ofn.lpstrTitle = "选择本地固件 bin"
        ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST
        got = ctypes.windll.comdlg32.GetOpenFileNameW(ctypes.byref(ofn))
        if not got:
            err = ctypes.windll.comdlg32.CommDlgExtendedError() & 0xFFFFFFFF
            if err:
                raise RuntimeError("GetOpenFileNameW 失败 CommDlgExtendedError=0x%08X" % err)
            return None, None
        path = buf.value
    finally:
        if com_ready:
            ole32.OleUninitialize()
    # 版本：优先文件名，其次从二进制里找 x.y.z
    ver = _parse_version(os.path.basename(path))
    if ver is None:
        try:
            with open(path, "rb") as f:
                data = f.read(1024 * 1024)
            m = re.search(rb"(\d+\.\d+\.\d+)", data)
            if m:
                ver = _parse_version(m.group(1).decode("ascii"))
        except Exception:
            ver = None
    return path, ("%d.%d.%d" % ver if ver else None)

def local_flash_flow():
    """本地固件直传：让 PC 状态上报释放 CDC 口，完成后恢复。"""
    if _SYSINFO is not None:
        _SYSINFO.pause()
    try:
        _local_flash_flow_impl()
    finally:
        if _SYSINFO is not None:
            _SYSINFO.resume()

def _local_flash_flow_impl():
    win = None
    try:
        path, expected = _pick_local_firmware()
        if not path:
            return
        size = os.path.getsize(path)
        sha = __import__("hashlib").sha256(open(path, "rb").read()).hexdigest().upper()
        if size == 0 or size > 2 * 1024 * 1024:
            copyable_dialog("本地固件更新",
                            "固件大小异常（%d 字节），设备单分区上限 2MB。" % size)
            return
        log("本地固件更新: %s (%dB, SHA %s, 版本 %s)" %
            (path, size, sha[:16] + "…", expected or "未知"))

        ans = copyable_dialog(
            "本地固件更新",
            "将把本地固件写入设备（不经网络、无需按 BOOT）：\n"
            "文件：%s\n大小：%d KB\nSHA256：%s…\n\n"
            "通过 CDC 串口传到设备备用 OTA 分区，校验通过后自动重启生效。\n"
            "传输期间请勿断开设备或关闭窗口；失败不会变砖。" % (
                os.path.basename(path), size // 1024, sha[:24]),
            buttons=[("取消", False), ("开始传输", True)])
        if ans is not True:
            return

        port = find_firmware_cdc_port()
        if not port:
            raise RuntimeError("未找到固件 CDC 串口（VID_303A/PID_1014），请确认设备已连接。")

        while True:
            win = _FlashProgressWindow(title="本地固件更新")
            try:
                win.status("打开串口 %s…" % port)
                ser = _open_cdc_port(port)
                try:
                    device_sha = transfer_firmware(
                        ser, path, win.tx_progress, win.status, win.cancelled)
                finally:
                    try:
                        ser.close()
                    except Exception:
                        pass
                log("本地固件更新: 传输完成 SHA %s" % device_sha)

                ok, msg = wait_device_reboot(expected, win.status, win.cancelled)
                win.close()
                win = None
                copyable_dialog("本地固件更新" if ok else "本地固件更新",
                                "%s\n\n本地 SHA256：%s\n设备 SHA256：%s" %
                                (msg, sha, device_sha))
                return
            except Exception as e:
                log("本地固件更新失败: %s" % traceback.format_exc())
                if win is not None:
                    try:
                        win.close()
                    except Exception:
                        pass
                    win = None
                ans = copyable_dialog(
                    "本地固件更新失败",
                    "%s\n\n是否重试？" % e,
                    buttons=[("取消", False), ("重试", True)])
                if ans is not True:
                    return
    except Exception as e:
        log("本地固件更新异常: %s" % traceback.format_exc())
        if win is not None:
            try:
                win.close()
            except Exception:
                pass
        copyable_dialog("本地固件更新", "更新失败：%r" % e)

def show_local_flash():
    """托盘菜单入口：独立线程运行本地固件直传（防连点重入）"""
    global _LOCAL_FLASH_BUSY
    if _LOCAL_FLASH_BUSY:
        log("本地固件更新: 已在进行中，忽略重复点击")
        return
    _LOCAL_FLASH_BUSY = True
    def _run():
        try:
            local_flash_flow()
        finally:
            global _LOCAL_FLASH_BUSY
            _LOCAL_FLASH_BUSY = False
    threading.Thread(target=_run, daemon=True).start()

# ---------------------------------------------------------------------------
# 加速度计访问（WinRT）
# ---------------------------------------------------------------------------
from winrt.windows.devices.sensors import Accelerometer

_accel = None

def get_accel(force=False):
    global _accel
    if force:
        _accel = None
    if _accel is None:
        _accel = Accelerometer.get_default()
        if _accel is None:
            return None
        # 设备重插/重烧后 Windows 会保留旧 devnode，GetDefault() 可能拿到旧对象；
        # 只接受当前固件 PID_1014 的传感器。
        dev_id = (getattr(_accel, "device_id", "") or "").upper()
        if dev_id and "VID_303A&PID_1014" not in dev_id:
            log("忽略非当前固件传感器: %s" % dev_id[:100])
            _accel = None
            return None
        try:
            _accel.report_interval = max(_accel.min_report_interval, 100)
        except Exception:
            pass
    return _accel

def read_g():
    """读取归一化重力向量 (x,y,z)，单位 g；失败时自动重建 WinRT 对象重试"""
    global _accel
    for attempt in range(3):
        s = get_accel(force=(attempt > 0))
        if s is None:
            return None
        try:
            r = s.get_current_reading()
        except Exception as e:
            log("read_g 异常(第%d次): %r" % (attempt + 1, e))
            _accel = None
            time.sleep(0.5)
            continue
        if r is None:
            _accel = None
            time.sleep(0.5)
            continue
        g = (r.acceleration_x, r.acceleration_y, r.acceleration_z)
        mag = math.sqrt(sum(c * c for c in g))
        if mag < 1e-6 or not (G_MIN <= mag <= G_MAX):
            return None
        return tuple(c / mag for c in g)
    return None

# ---------------------------------------------------------------------------
# 姿态判定
# ---------------------------------------------------------------------------
def _vec_unit(v):
    mag = math.sqrt(sum(c * c for c in v))
    return tuple(c / mag for c in v) if mag > 1e-6 else None

def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])

def classify(g, cfg):
    """g(归一化) -> 显示器 DMDO 索引 0/1/2/3；无法判定返回 None"""
    g0 = cfg.get("g0")
    offset = cfg.get("angle_offset", ANGLE_OFFSET)
    g90 = cfg.get("g90")

    if not g0:
        # 未标定：无法判定，保持现状
        return None

    g0 = _vec_unit(g0)
    if not g90:
        # 只标定了 0°：退化模式，无法区分 90/270，仅判 0/180
        dot = sum(x * y for x, y in zip(g, g0))
        if abs(dot) < 0.85:
            return None
        return 0 if dot > 0 else 2

    g90 = _vec_unit(g90)
    a = sum(x * y for x, y in zip(g, g0))   # 板平面内沿 0° 基准的投影
    b = sum(x * y for x, y in zip(g, g90))  # 板平面内沿 90° 基准的投影
    mag = math.hypot(a, b)

    if mag < FLAT_THRESHOLD:
        return None  # 板子接近水平（平放/翻面放），保持现状

    theta = math.degrees(math.atan2(b, a))
    if INVERT_ANGLE:
        theta = -theta
    target = (round(theta / 90.0) * 90) % 360
    err = abs((theta - target + 180.0) % 360.0 - 180.0)
    if err > EDGE_MARGIN:
        return None  # 在扇区边界附近，保持现状
    return ((target + offset) % 360) // 90  # 度 -> DMDO 索引

# ---------------------------------------------------------------------------
# 显示器旋转（ChangeDisplaySettingsEx）
# ---------------------------------------------------------------------------
class DEVMODE(ctypes.Structure):
    _fields_ = [
        ("dmDeviceName", wt.WCHAR * 32),
        ("dmSpecVersion", wt.WORD),
        ("dmDriverVersion", wt.WORD),
        ("dmSize", wt.WORD),
        ("dmDriverExtra", wt.WORD),
        ("dmFields", wt.DWORD),
        ("dmPositionX", ctypes.c_long),
        ("dmPositionY", ctypes.c_long),
        ("dmDisplayOrientation", wt.DWORD),
        ("dmDisplayFixedOutput", wt.DWORD),
        ("dmColor", ctypes.c_short),
        ("dmDuplex", ctypes.c_short),
        ("dmYResolution", ctypes.c_short),
        ("dmTTOption", ctypes.c_short),
        ("dmCollate", ctypes.c_short),
        ("dmFormName", wt.WCHAR * 32),
        ("dmLogPixels", wt.WORD),
        ("dmBitsPerPel", wt.DWORD),
        ("dmPelsWidth", wt.DWORD),
        ("dmPelsHeight", wt.DWORD),
        ("dmDisplayFlags", wt.DWORD),
        ("dmDisplayFrequency", wt.DWORD),
        ("dmICMMethod", wt.DWORD),
        ("dmICMIntent", wt.DWORD),
        ("dmMediaType", wt.DWORD),
        ("dmDitherType", wt.DWORD),
        ("dmReserved1", wt.DWORD),
        ("dmReserved2", wt.DWORD),
        ("dmPanningWidth", wt.DWORD),
        ("dmPanningHeight", wt.DWORD),
    ]

ENUM_CURRENT_SETTINGS = -1
DM_PELSWIDTH = 0x00080000
DM_PELSHEIGHT = 0x00100000
DM_DISPLAYORIENTATION = 0x00000080
CDS_UPDATEREGISTRY = 0x00000001

def dmdo_name(d):
    return {0: "0°", 1: "90°", 2: "180°", 3: "270°"}.get(d, "?" + str(d))

def get_display_orientation():
    dm = DEVMODE()
    dm.dmSize = ctypes.sizeof(DEVMODE)
    if ctypes.windll.user32.EnumDisplaySettingsW(None, ENUM_CURRENT_SETTINGS, ctypes.byref(dm)):
        return dm.dmDisplayOrientation
    return 0xFFFFFFFF

def apply_rotation(target):
    """旋转主显示器。返回 0=成功"""
    dm = DEVMODE()
    dm.dmSize = ctypes.sizeof(DEVMODE)
    if not ctypes.windll.user32.EnumDisplaySettingsW(None, ENUM_CURRENT_SETTINGS, ctypes.byref(dm)):
        log("apply_rotation: EnumDisplaySettings 失败")
        return -1
    cur = dm.dmDisplayOrientation
    if cur == target:
        return 0
    cur_portrait = cur in (1, 3)
    tgt_portrait = target in (1, 3)
    if cur_portrait != tgt_portrait:
        dm.dmPelsWidth, dm.dmPelsHeight = dm.dmPelsHeight, dm.dmPelsWidth
    dm.dmDisplayOrientation = target
    dm.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYORIENTATION
    r = ctypes.windll.user32.ChangeDisplaySettingsExW(None, ctypes.byref(dm), None, 0, None)
    if r != 0:
        log("apply_rotation: 动态应用失败 r=%d，重试 CDS_UPDATEREGISTRY" % r)
        r = ctypes.windll.user32.ChangeDisplaySettingsExW(
            None, ctypes.byref(dm), None, CDS_UPDATEREGISTRY, None)
    log("apply_rotation: %s -> %s, r=%d" % (dmdo_name(cur), dmdo_name(target), r))
    return r

# ---------------------------------------------------------------------------
# 开机自启动（HKCU Run 键，无需管理员）
# ---------------------------------------------------------------------------
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
RUN_VALUE = "SensorAutoRotate"

def exe_path():
    if getattr(sys, "frozen", False):
        return sys.executable
    return os.path.abspath(__file__)

def set_autorun(enable):
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as k:
        if enable:
            winreg.SetValueEx(k, RUN_VALUE, 0, winreg.REG_SZ, '"%s"' % exe_path())
            log("set_autorun: 已注册 -> %s" % exe_path())
        elif _get_autorun() is not None:
            winreg.DeleteValue(k, RUN_VALUE)
            log("set_autorun: 已删除")

def _get_autorun():
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
            return winreg.QueryValueEx(k, RUN_VALUE)[0]
    except FileNotFoundError:
        return None

# ---------------------------------------------------------------------------
# 各模式
# ---------------------------------------------------------------------------
def do_once():
    cfg = load_config()
    g = read_g()
    if g is None:
        show("加速度计读取失败（设备未连接？）")
        return
    ang = classify(g, cfg)
    diag = ""
    if cfg.get("g0") and cfg.get("g90"):
        g0 = _vec_unit(cfg["g0"])
        g90 = _vec_unit(cfg["g90"])
        a = sum(x * y for x, y in zip(g, g0))
        b = sum(x * y for x, y in zip(g, g90))
        diag = "\n投影 a(0°)=%.2f b(90°)=%.2f  θ=%.1f°" % (
            a, b, math.degrees(math.atan2(b, a)))
    msg = ("重力向量  : X=%+.3f Y=%+.3f Z=%+.3f (g)%s\n"
           "判定角度  : %s\n"
           "显示器状态: %s\n"
           "标定配置  : %s"
           % (g[0], g[1], g[2], diag,
              "保持现状" if ang is None else dmdo_name(ang),
              dmdo_name(get_display_orientation()),
              "双姿态已标定" if (cfg.get("g0") and cfg.get("g90"))
              else ("仅 0° 已标定（请补做 --calibrate 90）" if cfg.get("g0")
                    else "未标定")))
    log("--once: %s -> %s" % (
        "(%.2f,%.2f,%.2f)" % g, "hold" if ang is None else dmdo_name(ang)))
    show(msg)

def do_calibrate(pose):
    """pose: 0 或 90，把当前板子姿态标定为对应基准角"""
    g = read_g()
    if g is None:
        msg = "加速度计读取失败（设备未连接？）"
        log("--calibrate: " + msg)
    else:
        cfg = load_config()
        key = "g0" if pose == 0 else "g90"
        cfg[key] = [round(c, 4) for c in g]
        cfg.setdefault("angle_offset", ANGLE_OFFSET)
        msg = "标定 %d° 姿态完成：重力向量 (%.3f, %.3f, %.3f)" % (
            pose, g[0], g[1], g[2])
        if pose == 90 and cfg.get("g0"):
            n = _cross(_vec_unit(cfg["g0"]), _vec_unit(g))
            nmag = math.sqrt(sum(c * c for c in n))
            msg += "\n旋转轴模长 %.2f（≈1.0 表示两姿态夹角接近 90°）" % nmag
            if nmag < 0.8:
                msg += "\n⚠️ 夹角偏离 90° 较多，建议重新标定两个姿态"
        if not cfg.get("g90") and pose == 0:
            msg += "\n下一步：顺时针转 90° 后执行 --calibrate 90"
        save_config(cfg)
        msg += "\n配置已保存到 %s" % CONF_FILE
        log("--calibrate %d: g=%s" % (pose, cfg[key]))
    show(msg)

def do_set(target):
    r = apply_rotation(target)
    msg = "已旋转到 %s" % dmdo_name(target) if r == 0 else "旋转失败，错误码 %d" % r
    log("--set: " + msg)
    show(msg)

# ---------------------------------------------------------------------------
# 单实例（互斥量 + 冲突时提示结束旧进程接管）
# ---------------------------------------------------------------------------
MUTEX_NAME = "SensorAutoRotateMutex"
ERROR_ALREADY_EXISTS = 183

# 独立绑定并 use_last_error=True：windll 共享的 GetLastError 会被
# 之前的系统调用（尤其 subprocess）污染，导致误判"互斥量已存在"
_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.CreateMutexW.restype = wt.HANDLE
_kernel32.CreateMutexW.argtypes = [wt.LPCWSTR, wt.BOOL, wt.LPCWSTR]

def acquire_mutex():
    """尝试持有互斥量。成功返回句柄，已有实例返回 None"""
    h = _kernel32.CreateMutexW(None, False, MUTEX_NAME)
    err = ctypes.get_last_error()
    if h is None:
        log("CreateMutexW 失败 err=%d" % err)
        return None
    if err == ERROR_ALREADY_EXISTS:
        # 关键：必须关闭自己打开的句柄，否则这个命名互斥量对象
        # 因被本进程引用而永不销毁，旧实例死后也无法重新获取
        _kernel32.CloseHandle(h)
        return None
    return h

def kill_existing():
    """结束除本进程树之外的所有同名 exe 进程。
    返回 (成功结束的 PID 列表, 失败的 (PID, 原因) 列表)"""
    img = os.path.basename(sys.executable) if getattr(sys, "frozen", False) \
        else "SensorAutoRotate.exe"
    keep = {os.getpid(), os.getppid()}
    killed, failed = [], []
    try:
        out = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq %s" % img, "/FO", "CSV", "/NH"],
            capture_output=True, text=True, timeout=10).stdout
        for row in csv.reader(io.StringIO(out)):
            if len(row) >= 2 and row[0].lower() == img.lower():
                pid = int(row[1])
                if pid in keep:
                    continue
                r = subprocess.run(["taskkill", "/F", "/PID", str(pid)],
                                   capture_output=True, text=True, timeout=10)
                if r.returncode == 0:
                    killed.append(pid)
                    continue
                # 回退：直接 TerminateProcess
                try:
                    os.kill(pid, 9)
                    killed.append(pid)
                except OSError as e:
                    failed.append((pid, (r.stderr or "").strip() or repr(e)))
    except Exception as e:
        log("kill_existing 异常: %r" % e)
        failed.append((0, repr(e)))
    if killed:
        log("kill_existing: 已结束旧进程 %s" % killed)
        time.sleep(1.0)  # 等旧进程释放互斥量
    if failed:
        log("kill_existing: 结束失败 %s（可能是权限不足，"
            "请用管理员运行一次或手动在任务管理器结束）" % failed)
    return killed, failed

def single_instance_gate():
    """单实例闸门：冲突时弹窗询问是否结束旧进程接管。返回 True=可继续"""
    if acquire_mutex() is not None:
        return True
    log("检测到已有实例在运行")
    auto = os.environ.get("SENSORAUTOROTATE_AUTO_TAKEOVER") == "1"
    if not auto:
        r = copyable_dialog(
            "SensorAutoRotate 已在运行",
            "检测到 SensorAutoRotate 已在运行。\n\n"
            "是否结束原有进程，并由本次启动接管？",
            buttons=[("否", False), ("是", True)])
        if r is not True:
            log("用户选择不接管，退出")
            return False
    killed, failed = kill_existing()
    log("接管: 旧进程清理完成, 开始初始化")
    # 重试获取互斥量（进程退出到内核释放可能有毫秒级延迟）
    h = None
    for i in range(6):
        h = acquire_mutex()
        log("接管: acquire#%d -> %s (err=%d)" % (i, "OK" if h else "占用", ctypes.get_last_error()))
        if h is not None:
            break
        time.sleep(0.5)
    if h is not None and not failed:
        log("已接管：旧进程已结束 %s" % killed)
        return True
    # 互斥量仍被占用：再做一轮清理
    killed2, failed2 = kill_existing()
    failed = failed + failed2
    for _ in range(6):
        h = acquire_mutex()
        if h is not None:
            break
        time.sleep(0.5)
    if h is not None and not failed:
        log("已接管：旧进程已结束 %s" % (killed + killed2))
        return True
    show("旧进程结束失败，无法接管。\n\n"
         "失败详情: %s\n\n"
         "请在任务管理器中手动结束 SensorAutoRotate.exe 后重试。" % (failed or "互斥量仍被占用"))
    return False

# ---------------------------------------------------------------------------
# 托盘图标（pystray）
# ---------------------------------------------------------------------------
def _resource_path(name):
    """ PyInstaller 单文件模式下资源在 _MEIPASS，源码模式在脚本目录 """
    if getattr(sys, "frozen", False):
        base = getattr(sys, "_MEIPASS", os.path.dirname(sys.executable))
    else:
        base = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(base, name)

def _tray_image():
    from PIL import Image, ImageDraw
    try:
        img = Image.open(_resource_path("旋转屏幕.ico")).convert("RGBA")
        resample = getattr(Image, "Resampling", Image).LANCZOS
        return img.resize((64, 64), resample)
    except Exception as e:
        log("加载托盘图标失败，使用内置图标: %r" % e)
        img = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([4, 4, 60, 60], radius=12, fill=(30, 110, 220, 255))
        d.polygon([(32, 12), (50, 34), (14, 34)], fill=(255, 255, 255, 255))
        d.rectangle([28, 34, 36, 50], fill=(255, 255, 255, 255))
        return img

def run_tray():
    """托盘图标 + 后台轮询线程；菜单「退出」结束全部"""
    log("run_tray: 进入, 开始加载托盘模块 pid=%d ppid=%d heartbeat=%s" %
        (os.getpid(), os.getppid(), HEARTBEAT_FILE))
    import pystray
    log("run_tray: pystray 已加载")

    stop = threading.Event()

    global _SYSINFO
    try:
        from pc_stats_client import SysInfoSender
        _SYSINFO = SysInfoSender(find_firmware_cdc_port, log)
        _SYSINFO.start()
    except Exception as e:
        log("PC状态上报启动失败: %r" % e)

    threading.Thread(target=_heartbeat_loop, args=(stop,), daemon=True,
                     name="exit-heartbeat").start()

    def poll_loop():
        try:
            daemon_loop(stop)
        except Exception as e:
            log("poll_loop 退出: %r" % e)

    def on_status(icon, item):
        def _work():
            try:
                cfg = load_config()
                g = read_g()
                ang = classify(g, cfg) if g is not None else None
                info_box(
                    "显示器: %s\n判定姿态: %s\n重力向量: %s\n标定: %s" % (
                        dmdo_name(get_display_orientation()),
                        "保持现状" if ang is None else dmdo_name(ang),
                        ("(%.2f, %.2f, %.2f) g" % g) if g else "N/A",
                        "双姿态已标定" if (cfg.get("g0") and cfg.get("g90"))
                        else ("仅 0°" if cfg.get("g0") else "未标定")))
            except Exception as e:
                info_box("状态读取异常: %r" % e)
        threading.Thread(target=_work, daemon=True).start()

    def on_log(icon, item):
        try:
            os.startfile(log_path())
        except OSError as e:
            info_box("打开日志失败: %r" % e)

    def on_wifi_sync(icon, item):
        def _work():
            try:
                log("托盘菜单: WiFi同步窗口")
                show_wifi_sync_dialog()
            except Exception as e:
                log("WiFi同步窗口异常: %r" % e)
                info_box("WiFi同步异常: %r" % e, "WiFi同步失败")
        threading.Thread(target=_work, daemon=True).start()

    def on_local_flash(icon, item):
        log("托盘菜单: 本地固件更新")
        show_local_flash()

    def on_exit(icon, item):
        log("托盘菜单: 退出")
        set_exit_reason("托盘菜单退出")
        stop.set()
        if _SYSINFO is not None:
            _SYSINFO.stop()
        icon.stop()

    menu = pystray.Menu(
        pystray.MenuItem("显示状态", on_status, default=True),
        pystray.MenuItem("WiFi同步", on_wifi_sync),
        pystray.MenuItem("本地固件更新", on_local_flash),
        pystray.Menu.SEPARATOR,
        pystray.MenuItem("打开日志", on_log),
        pystray.MenuItem("退出", on_exit),
    )
    icon = pystray.Icon("SensorAutoRotate", _tray_image(),
                        "SensorAutoRotate 传感器转屏", menu)
    threading.Thread(target=poll_loop, daemon=True).start()
    try:
        icon.run()
    except Exception:
        set_exit_reason("托盘消息循环异常: %s" % traceback.format_exc().splitlines()[-1])
        log("托盘消息循环异常: %s" % traceback.format_exc())
        raise
    else:
        set_exit_reason("托盘消息循环正常结束")

def daemon_loop(stop):
    t0 = time.time()
    cfg = load_config()
    accel = get_accel()
    t1 = time.time()
    if accel is None:
        log("启动时未找到加速度计 (耗时 %.1fs)，进入后台重试" % (t1 - t0))
    applied = get_display_orientation()
    g = read_g()
    t2 = time.time()
    log("常驻启动: accel=%s, 显示器=%s, %s, 初始化耗时 %.1f/%.1fs"
        % (("(%.2f,%.2f,%.2f)" % g) if g else "N/A", dmdo_name(applied),
           "双姿态已标定" if (cfg.get("g0") and cfg.get("g90"))
           else ("仅 0° 已标定" if cfg.get("g0") else "未标定"),
           t1 - t0, t2 - t1))
    pending, stable = -2, 0
    while not stop.is_set():
        time.sleep(POLL_SEC)
        try:
            g = read_g()
            target = classify(g, cfg) if g is not None else None
        except Exception as e:
            log("Poll 异常: %r" % e)
            time.sleep(2)
            continue
        if target is None:
            stable = 0
            continue
        if target == pending:
            stable += 1
        else:
            pending, stable = target, 1
        if stable >= STABLE_POLLS and target != applied:
            log("姿态稳定 (g≈%.2f,%.2f,%.2f) -> 转 %s" % (g[0], g[1], g[2], dmdo_name(target)))
            if apply_rotation(target) == 0:
                applied = target

def main():
    if getattr(sys, "frozen", False):
        try:
            sys.stderr = open(os.path.join(CONF_DIR, "stderr.txt"), "a", encoding="utf-8")
        except OSError:
            pass
    ap = argparse.ArgumentParser()
    ap.add_argument("--pick-firmware", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--pick-firmware-out", help=argparse.SUPPRESS)
    ap.add_argument("--once", action="store_true", help="读取一次加速度并显示判定")
    ap.add_argument("--calibrate", nargs="?", type=int, const=0, choices=[0, 90],
                    metavar="POSE", help="标定当前姿态为 0° 或 90° 基准")
    ap.add_argument("--set", type=int, metavar="ANGLE", choices=[0, 90, 180, 270],
                    help="立即旋转主显示器并退出")
    ap.add_argument("--remove-autorun", action="store_true", help="移除开机自启动")
    args = ap.parse_args()

    if args.pick_firmware:
        if not args.pick_firmware_out:
            log("文件选择助手缺少 --pick-firmware-out")
            set_exit_reason("文件选择助手缺少输出参数")
            sys.exit(1)
        _rc = _run_firmware_picker_helper(args.pick_firmware_out)
        set_exit_reason("文件选择助手完成 rc=%d" % _rc)
        sys.exit(_rc)

    if args.once:
        do_once()
    elif args.set is not None:
        do_set(args.set)
    elif args.calibrate is not None:
        do_calibrate(args.calibrate)
    elif args.remove_autorun:
        set_autorun(False)
        show("开机自启动已移除")
    else:
        try:
            if not single_instance_gate():
                set_exit_reason("已有实例，用户选择不接管")
                sys.exit(0)
            run_tray()
        except Exception as e:
            set_exit_reason("主流程异常: %s" % type(e).__name__)
            log("主流程异常: %s" % traceback.format_exc())
            raise

if __name__ == "__main__":
    main()
