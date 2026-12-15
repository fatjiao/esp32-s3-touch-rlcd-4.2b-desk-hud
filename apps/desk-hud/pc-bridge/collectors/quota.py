# 每 20 秒刷新 Codex 和 Antigravity 的额度缓存，读取失败时沿用上次结果，初始额度未知。
from __future__ import annotations

import json
import math
import os
import queue
import shutil
import subprocess
import tempfile
import threading
import time
from datetime import datetime, timezone
from pathlib import Path

from .remote import RemoteCache

AGY_QUOTA_TTL = 20
CODEX_QUOTA_TTL = 20


def empty_quota_windows() -> dict[str, int | float | None]:
    # 短窗与周窗各有剩余百分比及重置时间，未知值保留为空。
    return {"h5_pct": None, "week_pct": None, "h5_reset_at": None, "week_reset_at": None}


def _number(value: object) -> int | float | None:
    # 只接受整数或有限浮点数，避免布尔值被当作额度。
    if type(value) is int or (type(value) is float and math.isfinite(value)):
        return value
    return None


def _percent(value: int | float) -> int:
    # 统一将比例限制在 0 至 100，再取整供 HUD 显示。
    return round(max(0, min(100, value)))


def _reset_time(value: object) -> float | None:
    if isinstance(value, str):
        try:
            # 解析 ISO 时间；无时区时按 UTC 解释，非法值回退为空。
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
    # 剩余时间向下取整到分钟，过大的天数不在屏幕上显示。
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


# 将缓存窗口转换为展示值，按当前时间计算倒计时并处理已到期的重置窗口。
def snapshot_windows(cached: dict) -> dict[str, int | str | None]:
    now = time.time()
    result = {}
    for key in ("h5", "week"):
        reset = cached.get(f"{key}_reset_at")
        # 每次生成快照都检查到期时间，到期即显示 100% 并清空倒计时，缓存本身不变。
        expired = reset is not None and now >= reset
        result[f"{key}_pct"] = 100 if expired else cached.get(f"{key}_pct")
        result[f"{key}_reset"] = "" if expired else _countdown(reset, now)
    return result


def parse_codex_quota(limits: dict) -> dict[str, int | float | None]:
    result = empty_quota_windows()
    for name in ("primary", "secondary"):
        window = limits.get(name)
        if not isinstance(window, dict):
            continue
        # 兼容 RPC 驼峰键与日志下划线键，按时长归类，不依赖窗口排列顺序。
        minutes = _number(window.get("window_minutes", window.get("windowDurationMins")))
        used = _number(window.get("used_percent", window.get("usedPercent")))
        if minutes is None:
            continue
        if 0 < minutes <= 360:
            key = "h5"
        elif minutes >= 1440:
            key = "week"
        else:
            continue
        if used is not None:
            # Codex 报告已使用百分比，展示字段是剩余百分比。
            result[f"{key}_pct"] = _percent(100 - used)
        reset_at = _number(window.get("resets_at", window.get("resetsAt")))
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
            # 从文件尾每次向前最多 64 KiB，块首残行留待与前一块拼接。
            partial = lines.pop(0) if position else b""
            for line in reversed(lines):
                # 先按字段名筛掉无关行，再验证 JSON 结构，逆序命中的首条即最近记录。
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


def _codex_cli() -> str | None:
    # 优先环境变量和 PATH，Windows 还尝试扩展目录及用户安装目录。
    configured = os.environ.get("CODEX_CLI")
    if configured and Path(configured).is_file():
        return configured
    executable = shutil.which("codex")
    if executable or os.name != "nt":
        return executable
    home = Path.home()
    extensions = home / ".vscode" / "extensions"
    candidates = extensions.glob("openai.chatgpt-*/bin/windows-x86_64/codex.exe")
    newest = max((p for p in candidates if p.is_file()),
                 key=lambda p: p.stat().st_mtime_ns, default=None)
    installed = newest or home / ".codex" / "bin" / "codex.exe"
    return str(installed) if installed.is_file() else None


def collect_codex_quota_rpc(executable: str | None = None) -> dict | None:
    try:
        executable = executable or _codex_cli()
        if not executable:
            return None
        with subprocess.Popen(
            [executable, "app-server"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, encoding="utf-8",
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        ) as process:
            # 读取管道可能阻塞，后台线程拆行解析，调用线程只在队列上限时等待。
            replies = queue.Queue()

            def read_replies():
                try:
                    for line in process.stdout:
                        try:
                            reply = json.loads(line)
                        except ValueError:
                            continue
                        if isinstance(reply, dict) and reply.get("id") in (1, 2):
                            replies.put(reply)
                finally:
                    # 管道关闭时放入哨兵，使等待者能立即结束此次查询。
                    replies.put({})

            reader = threading.Thread(target=read_replies, daemon=True)
            reader.start()
            deadline = time.monotonic() + 8

            def receive():
                # 握手和实际读取共享八秒截止时间，每次只等待剩余时长。
                return replies.get(timeout=max(0, deadline - time.monotonic()))

            def send(method, params, **fields):
                # 每条 JSON-RPC 消息独占一行并立即刷新管道；通知省略 id。
                message = dict(jsonrpc="2.0", method=method, params=params, **fields)
                process.stdin.write(json.dumps(message) + "\n")
                process.stdin.flush()

            try:
                # 先发 id=1 的初始化请求，收到结果后发送 initialized 通知。
                send("initialize", {"clientInfo": {"name": "desk-hud", "version": "1.0"}}, id=1)
                if "result" not in receive():
                    return None
                send("initialized", {})
                # 用 id=2 请求账户额度，核对响应编号，再兼容两种结果布局。
                send("account/rateLimits/read", {}, id=2)
                reply = receive()
                if reply.get("id") != 2:
                    return None
                result = reply["result"]
                limits = result.get("rateLimits")
                if limits is None:
                    limits = result["rateLimitsByLimitId"]["codex"]
                quota = parse_codex_quota(limits)
                if quota["h5_pct"] is not None or quota["week_pct"] is not None:
                    return quota
            finally:
                # 即使提前返回或队列超时也终止子进程，一秒后仍存活则强杀并回收。
                process.terminate()
                try:
                    process.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                reader.join(timeout=1)
    except Exception:
        return None
    return None


# 优先通过 codex app-server 的实时 RPC 读取额度，失败时从会话 JSONL 恢复最近的限额记录。
def collect_codex_quota(sessions_dir: Path) -> dict[str, int | float | None] | None:
    live = collect_codex_quota_rpc()
    if live and (live.get("h5_pct") is not None or live.get("week_pct") is not None):
        return live
    try:
        # 实时结果无可用百分比时，按修改时间从新到旧尝试会话日志。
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
    # 优先 Gemini Models 组，缺失时取第一个有效组；未知窗口跳过。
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
        # CLI 给出剩余比例，乘百后与 RPC 的展示单位对齐。
        remaining = _number(bucket.get("remaining_fraction"))
        if remaining is not None:
            result[f"{key}_pct"] = _percent(remaining * 100)
        reset_at = _reset_time(bucket.get("reset_time"))
        if reset_at is not None:
            result[f"{key}_reset_at"] = reset_at
    return result


def _antigravity_cli() -> str | None:
    # 先检查用户安装路径，再在 PATH 中查找 agy。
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
        # 输出夹有提示文字时，从每个左花括号尝试解析首个完整对象。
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
    # 每次调用最多等 25 秒；异常或无有效字段时隔半秒再试一次。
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


# 为两个代理分别建立缓存，Antigravity 只用已取得的字段更新历史额度。
def quota_cache(cache_file: Path | None = None) -> dict[str, RemoteCache]:
    previous = {agent: empty_quota_windows() for agent in ("codex", "antigravity")}
    lock = threading.Lock()

    def valid_fields(windows):
        if not isinstance(windows, dict):
            return {}
        fields = {}
        for key in empty_quota_windows():
            value = _number(windows.get(key))
            if value is not None and (0 <= value <= 100 if key.endswith("_pct") else value > 0):
                fields[key] = value
        return fields

    if cache_file is not None:
        try:
            saved = json.loads(cache_file.read_text(encoding="utf-8"))
            if isinstance(saved, dict):
                for agent in previous:
                    previous[agent].update(valid_fields(saved.get(agent)))
        except (OSError, ValueError, RecursionError):
            pass

    def refresh(agent, latest):
        fields = valid_fields(latest)
        if not fields:
            return None
        if cache_file is None and agent == "codex":
            return latest
        with lock:
            previous[agent].update(fields)
            if cache_file is not None:
                # 两个后台刷新线程共用一份文件，先写同目录临时文件再替换。
                temporary = None
                try:
                    cache_file.parent.mkdir(parents=True, exist_ok=True)
                    with tempfile.NamedTemporaryFile(dir=cache_file.parent, delete=False,
                                                     mode="w", encoding="utf-8") as stream:
                        temporary = Path(stream.name)
                        json.dump(previous, stream)
                    temporary.replace(cache_file)
                except OSError:
                    if temporary is not None:
                        try:
                            temporary.unlink(missing_ok=True)
                        except OSError:
                            pass
            return previous[agent].copy()

    return {
        "codex": RemoteCache(previous["codex"], lambda: refresh(
            "codex", collect_codex_quota(Path.home() / ".codex" / "sessions")), CODEX_QUOTA_TTL),
        "antigravity": RemoteCache(previous["antigravity"], lambda: refresh(
            "antigravity", collect_antigravity_quota()), AGY_QUOTA_TTL),
    }
