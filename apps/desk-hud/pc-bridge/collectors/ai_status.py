# 按请求读取本地会话记录，结合调用方缓存的进程状态推断活动情况，缺少记录时返回默认状态。
import json
import os
import re
import sqlite3
import time
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path


STATES = ("RUNNING", "WAIT_INPUT", "DONE", "IDLE")
AGENTS = ("codex", "antigravity")


def clip(value, byte_limit):
    clean = "".join(ch if ch.isprintable() else " " for ch in str(value or ""))
    return clean.encode("utf-8", "replace")[:byte_limit].decode("utf-8", "ignore")


def entry(state="IDLE", title="", updated_at=0, source="unavailable"):
    return dict(state=state, title=clip(title, 120), updated_at=updated_at, source=source)


def clean_title(title):
    title = " ".join(str(title or "").split())
    title = re.sub(r"^(?:[\x23*`]+\s*)+", "", title)
    return clip(title.rstrip("*`").rstrip(), 120)


def indexed_thread(path):
    latest = None
    try:
        with path.open(encoding="utf-8-sig", errors="replace") as file:
            for line in file:
                try:
                    row = json.loads(line)
                    updated = datetime.fromisoformat(row["updated_at"].replace("Z", "+00:00")).timestamp()
                    candidate = (updated, clean_title(row.get("thread_name")))
                except (AttributeError, KeyError, OSError, TypeError, ValueError, OverflowError):
                    continue
                if latest is None or updated >= latest[0]:
                    latest = candidate
    except OSError:
        pass
    return latest


# 结合会话标题、更新时间和进程状态生成 Codex 状态条目。
def collect_codex(path, running, now):
    indexed = indexed_thread(path.with_name("session_index.jsonl"))
    if indexed and indexed[1]:
        return codex_entry(indexed[1], indexed[0], running, now, "index")
    try:
        with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=0.1)) as db:
            columns = {row[1] for row in db.execute("PRAGMA table_info(threads)")}
            timestamp = "COALESCE(updated_at_ms, updated_at * 1000) / 1000" if {
                "updated_at", "updated_at_ms"
            } <= columns else "updated_at"
            active = "WHERE archived = 0" if "archived" in columns else ""
            row = db.execute(f"SELECT title, {timestamp} AS recent FROM threads "
                             f"{active} ORDER BY recent DESC LIMIT 1").fetchone()
    except (OSError, sqlite3.Error, ValueError):
        return entry()
    if not row:
        return entry(source="sqlite")
    return codex_entry(row[0], row[1], running, now, "inferred")


def codex_entry(title, timestamp, running, now, source):
    try:
        updated = max(0, min(int(timestamp), now))
    except (TypeError, ValueError, OverflowError):
        updated = 0
    age = now - updated
    state = "IDLE"
    if running and age <= 120:
        state = "RUNNING"
    elif age <= 600:
        state = "DONE"
    return entry(state, clean_title(title), updated, source)


def collect_antigravity(db_path=None):
    try:
        path = (Path(db_path).expanduser() if db_path is not None
                else Path.home() / ".gemini" / "antigravity" / "conversation_summaries.db")
        with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=0.1)) as db:
            row = db.execute(
                "SELECT title, status, not_fully_idle, last_modified_time FROM conversation_summaries "
                "ORDER BY last_modified_time DESC LIMIT 1"
            ).fetchone()
    except (OSError, sqlite3.Error, RuntimeError, ValueError):
        return entry()
    if row is None:
        return entry()

    title, status, not_fully_idle, timestamp = row
    status = str(status or "").upper()
    state = "IDLE"
    if "RUNNING" in status or not_fully_idle == 1:
        state = "RUNNING"
    elif "WAIT" in status:
        state = "WAIT_INPUT"
    try:
        if isinstance(timestamp, str):
            modified = datetime.fromisoformat(timestamp.replace("Z", "+00:00"))
            if modified.tzinfo is None:
                modified = modified.replace(tzinfo=timezone.utc)
            timestamp = modified.timestamp()
        updated_at = max(0, int(timestamp))
    except (OSError, TypeError, ValueError, OverflowError):
        updated_at = 0
    return entry(state, clean_title(title), updated_at, "sqlite")


def codex_running():
    if os.name == "nt":
        import subprocess

        try:
            result = subprocess.run(
                ["tasklist", "/FI", "IMAGENAME eq codex.exe", "/FO", "CSV", "/NH"],
                capture_output=True, timeout=2, creationflags=subprocess.CREATE_NO_WINDOW,
            )
            return b'"codex.exe"' in result.stdout.lower()
        except (OSError, subprocess.SubprocessError):
            return False
    try:
        for pid in Path("/proc").iterdir():
            if pid.name.isdecimal():
                try:
                    if (pid / "comm").read_text().strip() == "codex":
                        return True
                except (OSError, UnicodeError):
                    continue
    except OSError:
        pass
    return False


# 校验手动状态，显式传入空状态时返回清除覆盖项的指令。
def override(payload):
    if not isinstance(payload, dict) or payload.get("agent") not in AGENTS:
        raise ValueError("agent must be codex or antigravity")
    agent = payload["agent"]
    state = payload.get("state")
    if state is None and "state" in payload:
        return agent, None
    if state not in STATES or not isinstance(payload.get("title", ""), str):
        raise ValueError("invalid state or title")
    return agent, entry(state, payload.get("title"), int(time.time()), "override")
