# 采集 Windows 系统计数器及系统盘用量，一秒内复用采样结果，无法取得的指标保留为空。
"""Windows system counters for the Desk HUD snapshot."""

import ctypes
from ctypes import wintypes
import os
import shutil
import threading
import time


GB = 1024**3
FIELDS = ("cpu_pct", "mem_pct", "mem_used_gb", "mem_total_gb",
          "disk_pct", "disk_free_gb", "uptime_min")


class MemoryStatus(ctypes.Structure):
    _fields_ = [("length", wintypes.DWORD), ("load", wintypes.DWORD)] + [
        (name, ctypes.c_uint64) for name in (
            "total_phys", "avail_phys", "total_page", "avail_page",
            "total_virtual", "avail_virtual", "avail_extended_virtual",
        )
    ]


def filetime_ticks(value):
    # FILETIME 的高低两个 DWORD 合并为同一个 64 位累计计数。
    return (value.dwHighDateTime << 32) | value.dwLowDateTime


# 在请求间共享最近的采样，并保留计算 CPU 占用率所需的上一组计数。
class PCStats:
    def __init__(self):
        self._lock = threading.Lock()
        self._previous = None
        self._next = 0
        self._sample = dict.fromkeys(FIELDS)
        self._api = None
        # 只在 Windows 绑定 kernel32，并声明指针和返回类型以保留 64 位精度。
        if os.name == "nt":
            self._api = ctypes.WinDLL("kernel32")
            self._api.GetSystemTimes.argtypes = [ctypes.POINTER(wintypes.FILETIME)] * 3
            self._api.GetSystemTimes.restype = wintypes.BOOL
            self._api.GlobalMemoryStatusEx.argtypes = [ctypes.POINTER(MemoryStatus)]
            self._api.GlobalMemoryStatusEx.restype = wintypes.BOOL
            self._api.GetTickCount64.argtypes = []
            self._api.GetTickCount64.restype = ctypes.c_uint64

    def read(self):
        with self._lock:
            now = time.monotonic()
            # 单调时钟控制一秒采样间隔，多线程共用同一基线；其他平台返回空字段。
            if self._api is not None and now >= self._next:
                self._sample = self._collect()
                self._next = now + 1
            return self._sample.copy()

    # 用相邻采样的空闲与总计数差计算 CPU 占用率，首次采样只建立基准。
    def _collect(self):
        sample = dict.fromkeys(FIELDS)
        idle, kernel, user = (wintypes.FILETIME() for _ in range(3))
        if self._api.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
            idle_ticks = filetime_ticks(idle)
            # 内核累计时间已含空闲时间，和用户时间相加即得到总计数。
            total_ticks = filetime_ticks(kernel) + filetime_ticks(user)
            if self._previous is not None:
                old_idle, old_total = self._previous
                elapsed = total_ticks - old_total
                # 两帧差值为正才计算忙碌比例，首帧或零间隔保留未知。
                if elapsed > 0:
                    busy = elapsed - (idle_ticks - old_idle)
                    sample["cpu_pct"] = round(max(0, min(100, 100 * busy / elapsed)), 1)
            self._previous = idle_ticks, total_ticks

        # 传入结构体大小，成功后用物理总量减可用量，按 1024 的三次方换算容量。
        mem = MemoryStatus(length=ctypes.sizeof(MemoryStatus))
        if self._api.GlobalMemoryStatusEx(ctypes.byref(mem)) and mem.total_phys:
            used = mem.total_phys - mem.avail_phys
            sample.update(mem_pct=round(100 * used / mem.total_phys, 1),
                          mem_used_gb=round(used / GB, 1), mem_total_gb=round(mem.total_phys / GB, 1))
        try:
            # 磁盘读取失败只影响磁盘字段，随后仍用开机毫秒数生成运行分钟数。
            disk = shutil.disk_usage("C:\\")
            if disk.total:
                sample.update(disk_pct=round(100 * disk.used / disk.total, 1),
                              disk_free_gb=round(disk.free / GB, 1))
        except OSError:
            pass
        sample["uptime_min"] = self._api.GetTickCount64() // 60_000
        return sample
