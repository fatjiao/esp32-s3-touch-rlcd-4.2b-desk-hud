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
