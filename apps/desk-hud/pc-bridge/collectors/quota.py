from __future__ import annotations

import json
import math
import os
import shutil
import subprocess
import time
from datetime import datetime, timezone
from pathlib import Path

from .remote import RemoteCache

AGY_QUOTA_TTL = 20
CODEX_QUOTA_TTL = 20


def empty_quota_windows() -> dict[str, int | float | None]:
    return {"h5_pct": None, "week_pct": None, "h5_reset_at": None, "week_reset_at": None}


def _number(value: object) -> int | float | None:
    if type(value) is int or (type(value) is float and math.isfinite(value)):
        return value
    return None


def _percent(value: int | float) -> int:
    return round(max(0, min(100, value)))


def _reset_time(value: object) -> float | None:
    if isinstance(value, str):
        try:
            reset = datetime.fromisoformat(value.replace("Z", "+00:00"))
            if reset.tzinfo is None:
                reset = reset.replace(tzinfo=timezone.utc)
            return reset.timestamp()
        except (OSError, ValueError, OverflowError):
            pass
    return None


def _countdown(reset_at: int | float | None, now: float) -> str:
    if reset_at is None:
        return ""
    minutes = max(0, int(reset_at) - int(now)) // 60
    days, minutes = divmod(minutes, 24 * 60)
    hours, minutes = divmod(minutes, 60)
    if days > 99:
        return ""
    if days:
        return f"{days}d{hours}h"
    if hours:
        return f"{hours}h{minutes}m"
    return f"{minutes}m"


def snapshot_windows(cached: dict) -> dict[str, int | str | None]:
    now = time.time()
    return {
        "h5_pct": cached.get("h5_pct"),
        "week_pct": cached.get("week_pct"),
        "h5_reset": _countdown(cached.get("h5_reset_at"), now),
        "week_reset": _countdown(cached.get("week_reset_at"), now),
    }


def parse_codex_quota(limits: dict) -> dict[str, int | float | None]:
    result = empty_quota_windows()
    for name in ("primary", "secondary"):
        window = limits.get(name)
        if not isinstance(window, dict):
            continue
        minutes = _number(window.get("window_minutes"))
        used = _number(window.get("used_percent"))
        if minutes is None:
            continue
        if 0 < minutes <= 360:
            key = "h5"
        elif minutes >= 1440:
            key = "week"
        else:
            continue
        if used is not None:
            result[f"{key}_pct"] = _percent(100 - used)
        reset_at = _number(window.get("resets_at"))
        if reset_at is not None:
            result[f"{key}_reset_at"] = reset_at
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


def collect_codex_quota(sessions_dir: Path) -> dict[str, int | float | None] | None:
    try:
        sessions = sorted(sessions_dir.rglob("*.jsonl"),
                          key=lambda path: path.stat().st_mtime_ns, reverse=True)
        for path in sessions:
            quota = parse_codex_quota(_latest_codex_limits(path))
            if quota["h5_pct"] is not None or quota["week_pct"] is not None:
                return quota
    except OSError:
        return None
    return None


def parse_antigravity_quota(doc: object) -> dict[str, int | float | None]:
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
        window = bucket.get("window")
        if window == "5h":
            key = "h5"
        elif window == "weekly":
            key = "week"
        else:
            continue
        remaining = _number(bucket.get("remaining_fraction"))
        if remaining is not None:
            result[f"{key}_pct"] = _percent(remaining * 100)
        reset_at = _reset_time(bucket.get("reset_time"))
        if reset_at is not None:
            result[f"{key}_reset_at"] = reset_at
    return result


def _antigravity_cli() -> str | None:
    local_app_data = os.environ.get("LOCALAPPDATA")
    if local_app_data:
        installed = Path(local_app_data) / "agy" / "bin" / "agy.exe"
        if installed.is_file():
            return str(installed)
    return shutil.which("agy")


def _agy_document(stdout: str) -> object:
    try:
        return json.loads(stdout)
    except json.JSONDecodeError:
        decoder = json.JSONDecoder()
        for index, char in enumerate(stdout):
            if char == "{":
                try:
                    document, _ = decoder.raw_decode(stdout, index)
                    return document
                except json.JSONDecodeError:
                    continue
        raise


def collect_antigravity_quota() -> dict[str, int | float | None] | None:
    executable = _antigravity_cli()
    if not executable:
        return None
    for attempt in range(2):
        try:
            process = subprocess.run(
                [executable, "usage", "--json"],
                capture_output=True,
                check=True,
                text=True,
                encoding="utf-8-sig",
                timeout=25,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            quota = parse_antigravity_quota(_agy_document(process.stdout))
            if any(value is not None for value in quota.values()):
                return quota
        except (OSError, subprocess.SubprocessError, ValueError, OverflowError, RecursionError):
            pass
        if attempt == 0:
            time.sleep(0.5)
    return None


def quota_cache() -> dict[str, RemoteCache]:
    previous = empty_quota_windows()

    def refresh_antigravity():
        latest = collect_antigravity_quota()
        if latest is None:
            return None
        previous.update({key: value for key, value in latest.items() if value is not None})
        return previous.copy()

    return {
        "codex": RemoteCache(
            empty_quota_windows(),
            lambda: collect_codex_quota(Path.home() / ".codex" / "sessions"),
            CODEX_QUOTA_TTL,
        ),
        "antigravity": RemoteCache(empty_quota_windows(), refresh_antigravity, AGY_QUOTA_TTL),
    }
