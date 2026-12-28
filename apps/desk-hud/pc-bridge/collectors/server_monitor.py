"""缓存云端主机读数，失败时沿用最近一次完整样本。"""
import math
from .remote import RemoteCache, fetch_json


class DisabledCache(RemoteCache):
    def read(self):
        return {"valid": False, "stale": True}


def server_cache(url, token="", ttl=15):
    if not url:
        return DisabledCache({}, None, ttl)
    headers = {"User-Agent": "DeskHUD/1.0"}
    if token:
        headers["Authorization"] = "Bearer " + token

    def fetch():
        data = fetch_json(url, headers=headers)
        result = {}
        for key in ("cpu_pct", "mem_pct", "disk_pct", "mem_used_gb", "mem_total_gb",
                    "disk_free_gb", "load_1m", "uptime_min"):
            value = data[key]
            if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
                raise ValueError(key)
            if key.endswith("_pct") and value > 100:
                raise ValueError(key)
            if key == "uptime_min" and (type(value) is not int or value >= 2**64):
                raise ValueError(key)
            result[key] = value
        if type(data["all_ok"]) is not bool or not isinstance(data["summary"], str):
            raise ValueError("invalid service status")
        return dict(result, summary=data["summary"][:45], all_ok=data["all_ok"], valid=True)

    return RemoteCache({"valid": False}, fetch, ttl)
