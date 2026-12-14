# 封装 JSON 请求和异步 TTL 缓存，远程刷新失败时将上次结果标记为过期。
import json
import threading
import time
from urllib.request import Request, urlopen


def fetch_json(url, *, data=None, headers=None):
    # 允许调用方补充表单正文和请求头，限时读取有大小上限的 JSON 响应。
    request = Request(url, data=data, headers={
        "User-Agent": "Mozilla/5.0", "Accept": "application/json", **(headers or {}),
    })
    with urlopen(request, timeout=4) as response:
        return json.loads(response.read(512 * 1024))


# 读取时返回最近完整值的浅拷贝，TTL 到期后由单个后台线程刷新。
class RemoteCache:
    """Make the last complete value available while a daemon worker refreshes it."""

    def __init__(self, placeholder, fetch, ttl):
        self._value = {**placeholder, "stale": True, "source": "placeholder"}
        self._fetch = fetch
        self._ttl = ttl
        # 初始截止点为零，首次读取即可从占位状态启动刷新。
        self._next = 0
        self._running = False
        self._lock = threading.Lock()

    def read(self):
        with self._lock:
            if not self._running and time.monotonic() >= self._next:
                # 检查和置位都在锁内，多个读者只会启动一个工作线程。
                self._running = True
                threading.Thread(target=self._refresh, daemon=True).start()
            # 直接返回当前顶层字段的浅拷贝，请求线程无需等待网络。
            return self._value.copy()

    # 成功后按 TTL 安排下次刷新，失败时保留旧值并在至多 60 秒后允许重试。
    def _refresh(self):
        value = None
        try:
            # 慢速采集在锁外执行；只有发布完整结果时才与读者互斥。
            value = self._fetch()
        except (OSError, ValueError, KeyError, IndexError, TypeError, OverflowError):
            pass
        finally:
            with self._lock:
                if value is None:
                    self._value = {**self._value, "stale": True}
                else:
                    self._value = {**value, "stale": False}
                # 失败沿用旧值并缩短重试间隔，成功则从本次完成时开始计满 TTL。
                self._next = time.monotonic() + (min(60, self._ttl) if value is None else self._ttl)
                self._running = False


def number(value, low, high, digits=2):
    # 转成浮点后验证闭区间，非法数据抛错交由采集器或缓存降级。
    value = float(value)
    if not low <= value <= high:
        raise ValueError("unusable numeric value")
    return round(value, digits)
