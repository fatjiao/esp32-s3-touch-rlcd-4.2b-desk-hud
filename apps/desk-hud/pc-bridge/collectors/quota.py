from __future__ import annotations

import json
import math
import os
import shutil
import subprocess
from pathlib import Path

from .remote import RemoteCache

AGY_QUOTA_TTL = 60
CODEX_QUOTA_TTL = 15


def empty_quota_windows() -> dict[str, int | None]:
    return {"h5_pct": None, "week_pct": None}


def _number(value: object) -> int | float | None:
    if type(value) is int or (type(value) is float and math.isfinite(value)):
        return value
    return None


def _percent(value: int | float) -> int:
    return round(max(0, min(100, value)))


def parse_codex_quota(limits: dict) -> dict[str, int | None]:
    result = empty_quota_windows()
    for name in ("primary", "secondary"):
        window = limits.get(name)
        if not isinstance(window, dict):
            continue
        minutes = _number(window.get("window_minutes"))
        used = _number(window.get("used_percent"))
        if minutes is None or used is None:
            continue
        if 0 < minutes <= 360:
            result["h5_pct"] = _percent(100 - used)
        elif minutes >= 1440:
            result["week_pct"] = _percent(100 - used)
    return result


def _latest_codex_limits(path: Path) -> dict:
    with path.open("rb") as stream:
        position = stream.seek(0, os.SEEK_END)
        partial = b""
        while position:
            size = min(position, 65536)
            position -= size
            stream.seek(position)
            lines = (stream.read(size) + partial).split(b"\n")
            partial = lines.pop(0) if position else b""
            for line in reversed(lines):
                if b'"rate_limits"' not in line:
                    continue
                try:
                    entry = json.loads(line)
                except ValueError:
                    continue
                payload = entry.get("payload") if isinstance(entry, dict) else None
                limits = payload.get("rate_limits") if isinstance(payload, dict) else None
                if isinstance(limits, dict):
                    return limits
    return {}


def collect_codex_quota(sessions_dir: Path) -> dict[str, int | None]:
    newest = None
    newest_mtime = None
    for path in sessions_dir.rglob("*.jsonl"):
        try:
            mtime = path.stat().st_mtime_ns
        except OSError:
            continue
        if newest_mtime is None or mtime > newest_mtime:
            newest = path
            newest_mtime = mtime
    if newest is not None:
        try:
            return parse_codex_quota(_latest_codex_limits(newest))
        except OSError:
            pass
    return empty_quota_windows()


def parse_antigravity_quota(doc: object) -> dict[str, int | None]:
    result = empty_quota_windows()
    command = doc.get("command") if isinstance(doc, dict) else None
    data = command.get("data") if isinstance(command, dict) else None
    groups = data.get("groups") if isinstance(data, dict) else None
    if not isinstance(groups, list):
        return result

    groups = [group for group in groups if isinstance(group, dict)]
    if not groups:
        return result
    group = next((group for group in groups if group.get("name") == "Gemini Models"), groups[0])
    buckets = group.get("buckets")
    if not isinstance(buckets, list):
        return result
    for bucket in buckets:
        if not isinstance(bucket, dict):
            continue
        remaining = _number(bucket.get("remaining_fraction"))
        if remaining is None:
            continue
        window = bucket.get("window")
        if window == "5h":
            result["h5_pct"] = _percent(remaining * 100)
        elif window == "weekly":
            result["week_pct"] = _percent(remaining * 100)
    return result


def _antigravity_cli() -> str | None:
    local_app_data = os.environ.get("LOCALAPPDATA")
    if local_app_data:
        installed = Path(local_app_data) / "agy" / "bin" / "agy.exe"
        if installed.is_file():
            return str(installed)
    return shutil.which("agy")


def collect_antigravity_quota() -> dict[str, int | None] | None:
    executable = _antigravity_cli()
    if not executable:
        return None
    try:
        process = subprocess.run(
            [executable, "usage", "--json"],
            capture_output=True,
            check=True,
            text=True,
            encoding="utf-8-sig",
            timeout=15,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        quota = parse_antigravity_quota(json.loads(process.stdout))
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    return quota if any(value is not None for value in quota.values()) else None


def quota_cache() -> dict[str, RemoteCache]:
    return {
        "codex": RemoteCache(
            empty_quota_windows(),
            lambda: collect_codex_quota(Path.home() / ".codex" / "sessions"),
            CODEX_QUOTA_TTL,
        ),
        "antigravity": RemoteCache(empty_quota_windows(), collect_antigravity_quota, AGY_QUOTA_TTL),
    }
