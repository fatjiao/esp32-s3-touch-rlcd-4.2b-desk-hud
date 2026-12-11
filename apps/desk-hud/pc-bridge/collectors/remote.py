# 封装 JSON 请求和异步 TTL 缓存，远程刷新失败时将上次结果标记为过期。
import json
import threading
import time
from urllib.request import Request, urlopen


def fetch_json(url, *, data=None, headers=None):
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
        self._next = 0
        self._running = False
        self._lock = threading.Lock()

    def read(self):
        with self._lock:
            if not self._running and time.monotonic() >= self._next:
                self._running = True
                threading.Thread(target=self._refresh, daemon=True).start()
            return self._value.copy()

    # 成功后按 TTL 安排下次刷新，失败时保留旧值并在至多 60 秒后允许重试。
    def _refresh(self):
        value = None
        try:
            value = self._fetch()
        except (OSError, ValueError, KeyError, IndexError, TypeError, OverflowError):
            pass
        finally:
            with self._lock:
                if value is None:
                    self._value = {**self._value, "stale": True}
                else:
                    self._value = {**value, "stale": False}
                self._next = time.monotonic() + (min(60, self._ttl) if value is None else self._ttl)
                self._running = False


def number(value, low, high, digits=2):
    value = float(value)
    if not low <= value <= high:
        raise ValueError("unusable numeric value")
    return round(value, digits)
