# -*- coding: utf-8 -*-
r"""Windows 本机硬件占用采集 + 每秒经 CDC 上报给 ESP32 页面 2。

上报行（与固件 main/ui/pc_stats.c 严格对应）：
    SYS cpu,mem,gpu,vram,rx,tx,disk,dr,dw\n
  cpu/mem/gpu/vram 为 0~100 的整数百分数；
  rx/tx 为活动网卡接收/发送速度，dr/dw 为 Top1 磁盘读/写速度，
  均为 0~9999 的整数 MB/s。

数据源：
  psutil  -> CPU、物理内存、网卡字节数
  PDH     -> GPU 引擎利用率(取各引擎最大值)、GPU 专用显存占用、
             PhysicalDisk 的 Disk Read/Write Bytes/sec（换算 MB/s）
  注册表  -> 显卡 HardwareInformation.qwMemorySize（显存总量）

CDC OUT 端点需要 HID Feature 保活，复用 hid_keepalive.start()。
WiFi 同步 / 固件更新要独占 CDC 口，调用 pause()/resume() 让本发送器让出端口。
"""

import ctypes
import ctypes.wintypes as wt
import re
import threading
import time

import psutil

# ---------------------------------------------------------------------------
# PDH 封装（Windows 性能计数器）
# ---------------------------------------------------------------------------
PDH_FMT_DOUBLE = 0x00000200
PDH_MORE_DATA = ctypes.c_long(0x80000702).value   # 有符号 LONG


class _PDH_FMT_COUNTERVALUE(ctypes.Structure):
    _fields_ = [("CStatus", wt.DWORD),
                ("doubleValue", ctypes.c_double)]


class _PDH_FMT_COUNTERVALUE_ITEM_W(ctypes.Structure):
    _fields_ = [("szName", wt.LPWSTR),
                ("FmtValue", _PDH_FMT_COUNTERVALUE)]


class PdhCollector:
    """一次查询，多个计数器句柄；每秒 Collect + 读取。失败时字段退化为 0。"""

    PATH_CPU = r"\Processor(_Total)\% Processor Time"
    PATH_GPU_ENG = r"\GPU Engine(*)\Utilization Percentage"
    PATH_GPU_MEM = r"\GPU Adapter Memory(*)\Dedicated Usage"
    PATH_DISK_R = r"\PhysicalDisk(*)\Disk Read Bytes/sec"
    PATH_DISK_W = r"\PhysicalDisk(*)\Disk Write Bytes/sec"

    def __init__(self):
        self.dll = ctypes.WinDLL("pdh")
        self.dll.PdhOpenQueryW.argtypes = [wt.LPCWSTR, wt.DWORD,
                                           ctypes.POINTER(ctypes.c_void_p)]
        self.dll.PdhOpenQueryW.restype = ctypes.c_long
        self.dll.PdhAddEnglishCounterW.argtypes = [
            ctypes.c_void_p, wt.LPCWSTR, wt.DWORD, ctypes.POINTER(ctypes.c_void_p)]
        self.dll.PdhAddEnglishCounterW.restype = ctypes.c_long
        self.dll.PdhCollectQueryData.argtypes = [ctypes.c_void_p]
        self.dll.PdhCollectQueryData.restype = ctypes.c_long
        self.dll.PdhGetFormattedCounterValue.argtypes = [
            ctypes.c_void_p, wt.DWORD, ctypes.c_void_p,
            ctypes.POINTER(_PDH_FMT_COUNTERVALUE)]
        self.dll.PdhGetFormattedCounterValue.restype = ctypes.c_long
        self.dll.PdhCloseQuery.argtypes = [ctypes.c_void_p]
        self.dll.PdhCloseQuery.restype = ctypes.c_long
        self.dll.PdhGetFormattedCounterArrayW.argtypes = [
            ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD),
            ctypes.POINTER(wt.DWORD), ctypes.c_void_p]
        self.dll.PdhGetFormattedCounterArrayW.restype = ctypes.c_long

        self.query = ctypes.c_void_p()
        st = self.dll.PdhOpenQueryW(None, 0, ctypes.byref(self.query))
        if st != 0:
            raise OSError("PdhOpenQueryW failed: %d" % st)

        self.handles = {}
        for key, path in (("cpu", self.PATH_CPU), ("gpu_eng", self.PATH_GPU_ENG),
                          ("gpu_mem", self.PATH_GPU_MEM),
                          ("disk_r", self.PATH_DISK_R), ("disk_w", self.PATH_DISK_W)):
            h = ctypes.c_void_p()
            st2 = self.dll.PdhAddEnglishCounterW(
                self.query, path, 0, ctypes.byref(h))
            if st2 != 0:
                # 某些机器没有 GPU 计数器；单个失败不影响其他项
                self.handles[key] = None
            else:
                self.handles[key] = h
        self.dll.PdhCollectQueryData(self.query)   # 首次采样（预热）

    def close(self):
        if self.query.value:
            try:
                self.dll.PdhCloseQuery(self.query)
            except Exception:
                pass
            self.query = ctypes.c_void_p()

    def collect(self):
        if self.query.value:
            self.dll.PdhCollectQueryData(self.query)

    def _scalar(self, key):
        h = self.handles.get(key)
        if h is None or not h.value:
            return 0.0
        value = _PDH_FMT_COUNTERVALUE()
        st = self.dll.PdhGetFormattedCounterValue(
            h, PDH_FMT_DOUBLE, None, ctypes.byref(value))
        if st != 0 or value.CStatus != 0:
            return 0.0
        return float(value.doubleValue)

    def _array(self, key):
        h = self.handles.get(key)
        if h is None or not h.value:
            return {}
        size = wt.DWORD(0)
        count = wt.DWORD(0)
        # 第一次不带缓冲区时 Windows 可能返回警告码但仍给出 size/count；
        # 只要拿到了尺寸就继续分配缓冲区再取一次。
        self.dll.PdhGetFormattedCounterArrayW(
            h, PDH_FMT_DOUBLE, ctypes.byref(size), ctypes.byref(count), None)
        if size.value == 0 or count.value == 0:
            return {}
        buf = None
        for _ in range(8):
            buf = ctypes.create_string_buffer(size.value)
            st = self.dll.PdhGetFormattedCounterArrayW(
                h, PDH_FMT_DOUBLE, ctypes.byref(size), ctypes.byref(count), buf)
            if st != PDH_MORE_DATA:
                break
        if st != 0:
            return {}
        arr = ctypes.cast(buf, ctypes.POINTER(_PDH_FMT_COUNTERVALUE_ITEM_W))
        out = {}
        for i in range(count.value):
            item = arr[i]
            if item.FmtValue.CStatus == 0 and item.szName:
                out[item.szName] = float(item.FmtValue.doubleValue)
        return out

    def metrics(self):
        self.collect()
        cpu = self._scalar("cpu") if self.handles.get("cpu") else \
            psutil.cpu_percent(interval=None)

        gpu = 0.0
        for value in self._array("gpu_eng").values():
            if value > gpu:
                gpu = value

        dedicated = sum(self._array("gpu_mem").values())

        # 磁盘读写速度：PDH 字节/秒 -> MB/s，选读写之和最大的 Top1 磁盘
        disk_r = self._array("disk_r")
        disk_w = self._array("disk_w")
        mb = 1024.0 * 1024.0
        disk_name, r, w = "", 0.0, 0.0
        for name, rv in disk_r.items():
            if name.lower() == "_total":
                continue
            rv_mb = max(0.0, rv) / mb
            wv_mb = max(0.0, disk_w.get(name, 0.0)) / mb
            if rv_mb + wv_mb > r + w:
                disk_name, r, w = name, rv_mb, wv_mb
        return {
            "cpu": cpu,
            "gpu": gpu,
            "dedicated_bytes": dedicated,
            "disk_name": disk_name,
            "disk_r": r,
            "disk_w": w,
        }


def _vram_total_bytes():
    """从注册表读显卡专用显存容量（QWORD），多显卡求和；失败返回 0。"""
    import winreg
    base = r"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}"
    total = 0
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, base, 0, winreg.KEY_READ) as root:
            i = 0
            while True:
                try:
                    sub_name = winreg.EnumKey(root, i)
                except OSError:
                    break
                i += 1
                try:
                    with winreg.OpenKey(root, sub_name, 0, winreg.KEY_READ) as sub:
                        value, _ = winreg.QueryValueEx(sub, "HardwareInformation.qwMemorySize")
                        if isinstance(value, int) and value > 0:
                            total += value
                except OSError:
                    continue
    except OSError:
        pass
    return total


def _disk_label(instance):
    """把 PDH 实例名压成单个盘符字母（如 '3 c: d:' -> 'C'），固件截 2 字符显示。"""
    m = re.search(r"\b([A-Za-z]):", instance or "")
    if m:
        return m.group(1).upper()
    m = re.search(r"(PhysicalDrive\d+|Disk\s*\d+)", instance or "", re.I)
    if m:
        return re.sub(r"\s+", "", m.group(1))
    label = re.sub(r"[^A-Za-z0-9_:.\-]", "", instance or "")[:15]
    return label or "Disk"


def _clamp(value, low=0, high=100):
    try:
        n = int(round(float(value)))
    except (TypeError, ValueError):
        n = low
    return max(low, min(high, n))


class SystemMetrics:
    """psutil + PDH 合成一帧数据。"""

    def __init__(self):
        self.pdh = None
        self.pdh_error = None
        try:
            self.pdh = PdhCollector()
        except Exception as e:
            self.pdh_error = repr(e)
        self.vram_total = _vram_total_bytes()
        self.cpu_warmup = psutil.cpu_percent(interval=None)
        self.prev_net = {name: (c.bytes_sent, c.bytes_recv)
                         for name, c in (psutil.net_io_counters(pernic=True) or {}).items()}
        self.active_nic = None

    def close(self):
        if self.pdh:
            self.pdh.close()
            self.pdh = None

    def _network(self):
        cur = psutil.net_io_counters(pernic=True) or {}
        rates = {}
        for name, c in cur.items():
            low = name.lower()
            if low.startswith(("lo", "loopback", "isatap")):
                continue
            prev = self.prev_net.get(name)
            if prev is None:
                rates[name] = (0.0, 0.0)
                continue
            tx = c.bytes_sent - prev[0]
            rx = c.bytes_recv - prev[1]
            if tx < 0 or rx < 0:      # 计数器复位
                tx = rx = 0
            scale = 1024.0 * 1024.0
            rates[name] = (tx / scale, rx / scale)
        self.prev_net = {name: (c.bytes_sent, c.bytes_recv)
                         for name, c in cur.items()}

        best = max(rates.items(), key=lambda kv: kv[1][0] + kv[1][1]) if rates else \
            (None, (0.0, 0.0))
        # 轻微迟滞：当前活动网卡还有流量就保持，避免每秒来回跳
        if self.active_nic and self.active_nic in rates:
            atx, arx = rates[self.active_nic]
            btx, brx = best[1]
            if atx + arx > 0.01 and atx + arx >= (btx + brx) * 0.6:
                return self.active_nic, atx, arx
        self.active_nic = best[0]
        return best[0], best[1][0], best[1][1]

    def sample(self):
        if self.pdh:
            p = self.pdh.metrics()
            cpu = p["cpu"]
            gpu = p["gpu"]
            dedicated = p["dedicated_bytes"]
            disk_name = p["disk_name"]
            disk_r, disk_w = p["disk_r"], p["disk_w"]
        else:
            cpu = psutil.cpu_percent(interval=None)
            gpu = 0.0
            dedicated = 0.0
            disk_name, disk_r, disk_w = "", 0.0, 0.0

        mem = psutil.virtual_memory().percent
        vram = (dedicated * 100.0 / self.vram_total) if self.vram_total > 0 else 0.0
        _, tx, rx = self._network()   # MB/s（浮点）

        return {
            "cpu": _clamp(cpu),
            "mem": _clamp(mem),
            "gpu": _clamp(gpu),
            "vram": _clamp(vram),
            "rx": _clamp(rx, 0, 9999),
            "tx": _clamp(tx, 0, 9999),
            "disk": _disk_label(disk_name),
            "disk_r": _clamp(disk_r, 0, 9999),
            "disk_w": _clamp(disk_w, 0, 9999),
        }

    def format_line(self, m):
        return ("SYS %d,%d,%d,%d,%d,%d,%s,%d,%d\n" % (
            m["cpu"], m["mem"], m["gpu"], m["vram"],
            m["rx"], m["tx"], m["disk"], m["disk_r"], m["disk_w"]))


class SysInfoSender:
    """后台线程：每 1 秒把本机占用写入固件 CDC 口。"""

    INTERVAL = 1.0

    def __init__(self, find_port, log=None):
        self.find_port = find_port
        self.log = log or (lambda msg: None)
        self.stop_event = threading.Event()
        self.pause_event = threading.Event()
        self.io_lock = threading.Lock()      # 写串口时独占；pause 持有它让出端口
        self.ctl_lock = threading.Lock()
        self._pause_count = 0
        self.ser = None
        self.port = None
        self.keepalive_stop = None
        self.thread = None
        self.metrics = None
        self._last_error = None
        self._last_error_log = 0.0

    def _log_throttled(self, msg, seconds=60):
        if msg == self._last_error and time.monotonic() - self._last_error_log < seconds:
            return
        self._last_error = msg
        self._last_error_log = time.monotonic()
        self.log(msg)

    def start(self):
        if self.thread and self.thread.is_alive():
            return
        self.stop_event.clear()
        try:
            from hid_keepalive import start as start_hid_keepalive
            self.keepalive_stop = start_hid_keepalive(self.log)
        except Exception as e:
            self.log("PC状态 HID保活启动失败: %r" % e)
            self.keepalive_stop = None
        self.thread = threading.Thread(target=self._run, daemon=True,
                                       name="pc-stats-sender")
        self.thread.start()
        self.log("PC状态上报已启动（1s 间隔）")

    def pause(self):
        """让出 CDC 口给 WiFi同步/固件更新等其他流程（可重入计数）。"""
        with self.ctl_lock:
            if self._pause_count == 0:
                self.pause_event.set()
                self.io_lock.acquire()
            self._pause_count += 1

    def resume(self):
        with self.ctl_lock:
            if self._pause_count == 0:
                return
            self._pause_count -= 1
            if self._pause_count == 0:
                self.io_lock.release()
                self.pause_event.clear()

    def stop(self):
        self.stop_event.set()
        if self.thread and self.thread.is_alive():
            self.thread.join(timeout=2)
        self._close_port()
        if self.keepalive_stop:
            try:
                self.keepalive_stop()
            except Exception:
                pass
            self.keepalive_stop = None
        if self.metrics:
            self.metrics.close()
            self.metrics = None

    def _close_port(self):
        if self.ser:
            try:
                self.ser.close()
            except Exception:
                pass
            self.ser = None
            self.port = None

    def _ensure_port(self):
        port = self.find_port()
        if not port:
            self._close_port()
            return False
        if self.ser is not None and self.port == port:
            return True
        self._close_port()
        import serial
        ser = serial.Serial(port, 115200, timeout=0.05, write_timeout=0.8)
        ser.dtr = True
        self.ser = ser
        self.port = port
        return True

    def _run(self):
        while not self.stop_event.is_set():
            got_lock = self.io_lock.acquire(blocking=False)
            try:
                if self.stop_event.is_set():
                    break
                if not got_lock or self.pause_event.is_set():
                    self._close_port()
                else:
                    try:
                        if self._ensure_port():
                            if self.metrics is None:
                                self.metrics = SystemMetrics()
                                if self.metrics.pdh_error:
                                    self.log("PC状态 PDH 不可用: %s" %
                                             self.metrics.pdh_error)
                                if not self.metrics.vram_total:
                                    self.log("PC状态 未读到显存容量，显存占用将显示 0")
                            frame = self.metrics.format_line(self.metrics.sample())
                            self.ser.write(frame.encode("ascii"))
                            self.ser.flush()
                    except Exception as e:
                        self._close_port()
                        self._log_throttled("PC状态上报失败: %r" % e)
            finally:
                if got_lock:
                    if self.pause_event.is_set():
                        self._close_port()
                    self.io_lock.release()
            self.stop_event.wait(self.INTERVAL)
