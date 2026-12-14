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
    # 替换不可打印字符，按字节切片后忽略尾部不完整的 UTF-8 字符。
    clean = "".join(ch if ch.isprintable() else " " for ch in str(value or ""))
    return clean.encode("utf-8", "replace")[:byte_limit].decode("utf-8", "ignore")


def entry(state="IDLE", title="", updated_at=0, source="unavailable"):
    # 统一输出状态、限长标题、更新时间与推断来源，缺省时间为零。
    return dict(state=state, title=clip(title, 120), updated_at=updated_at, source=source)


def clean_title(title):
    title = " ".join(str(title or "").split())
    # 仅剥离行首连续的 Markdown 标记和随附空白，保留正文内部符号。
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
                    # 逐行比较 ISO 更新时间，跳过损坏记录；时间相同则后读到的标题胜出。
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
            # 索引无可用标题才查只读数据库，按实际列选择毫秒时间及归档过滤条件。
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
    # 时间戳先限制在当前时刻以内；进程存活且两分钟内更新才推断为运行中。
    age = now - updated
    state = "IDLE"
    if running and age <= 120:
        state = "RUNNING"
    # 其余十分钟内的会话显示完成，更早的会话保持空闲。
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

    # 取最近修改的一行；运行标记优先于等待标记，时间解析失败只清零时间。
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
            # Windows 用有超时的进程列表探测，查询失败按未发现进程处理。
            result = subprocess.run(
                ["tasklist", "/FI", "IMAGENAME eq codex.exe", "/FO", "CSV", "/NH"],
                capture_output=True, timeout=2, creationflags=subprocess.CREATE_NO_WINDOW,
            )
            return b'"codex.exe"' in result.stdout.lower()
        except (OSError, subprocess.SubprocessError):
            return False
    try:
        for pid in Path("/proc").iterdir():
            # 逐个检查数字进程目录，进程在读取期间退出时继续扫描。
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
    # 显式 null 表示清除手动覆盖；缺少 state 则走后续校验。
    if state is None and "state" in payload:
        return agent, None
    if state not in STATES or not isinstance(payload.get("title", ""), str):
        raise ValueError("invalid state or title")
    return agent, entry(state, payload.get("title"), int(time.time()), "override")
