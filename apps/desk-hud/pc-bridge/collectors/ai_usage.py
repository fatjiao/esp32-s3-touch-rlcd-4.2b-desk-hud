# 从按分钟刷新的 ccusage 缓存读取用量，日表或月表缺失时分别回读本地 JSON。
import json
import os
import shutil
import subprocess
from datetime import timedelta
from pathlib import Path

from . import quota
from .remote import RemoteCache

MAX_TOKENS = 10**15


def metric(value, cap, convert):
    try:
        # 先按指标类型转换，再限制非负有限值的上界；不可用字段返回 None。
        value = convert(value)
        return min(value, cap) if 0 <= value < float("inf") else None
    except (OverflowError, TypeError, ValueError):
        return None


def read_rows(path, period):
    try:
        # 兼容带 BOM 的导出文件，读取或解析失败交给聚合层处理。
        with path.open(encoding="utf-8-sig") as file:
            doc = json.load(file)
        return parse_rows(doc, period)
    except (OSError, ValueError):
        return None


def parse_rows(doc, period):
    rows = doc.get(period) if isinstance(doc, dict) else doc
    if not isinstance(rows, list):
        return None
    parsed = {}
    for row in rows:
        if not isinstance(row, dict):
            continue
        key = row.get("date") or row.get("month")
        if not isinstance(key, str):
            continue
        # 兼容不同导出版本的字段名，单行上限分别为十万亿的百倍 token 和十亿美元。
        tokens = metric(row.get("totalTokens", row.get("total_tokens")), MAX_TOKENS, int)
        cost = metric(row.get("totalCost", row.get("total_cost", row.get("costUSD", row.get("cost")))), 1e9, float)
        # 任一指标有效就保留该日期，另一项缺失按零参与汇总。
        if tokens is not None or cost is not None:
            parsed[key[:7] if period == "monthly" else key[:10]] = (tokens or 0, cost or 0)
    return parsed if parsed or not rows else None


def summarize(codex, ag):
    tokens = codex[0] + ag[0]
    # 按两代理 token 总数求占比，零用量时两方都返回零。
    share = round(100 * codex[0] / tokens) if tokens else 0
    return dict(tokens=tokens, cost_usd=round(codex[1] + ag[1], 4),
                codex_tokens=codex[0], antigravity_tokens=ag[0],
                codex_pct=share, antigravity_pct=100 - share if tokens else 0)


def usage_cache(configured=None):
    def fetch(agent, period):
        exe = configured and os.path.expandvars(os.path.expanduser(configured))
        if not exe:
            local = Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData" / "Local"))
            candidate = local / "Programs" / "ccusage" / "ccusage.exe"
            try:
                exe = str(candidate) if candidate.is_file() else None
            except OSError:
                pass
            exe = exe or shutil.which("ccusage.exe")
        if not exe:
            return {"rows": None}
        # 日表和月表均指定上海时区，保证 CLI 的日期键和快照聚合日期一致。
        args = [exe, agent, period, "--json", "-z", "Asia/Shanghai"]
        if agent == "codex":
            args += ["--speed", "auto"]
        try:
            result = subprocess.run(args, check=True, capture_output=True, timeout=45,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            rows = parse_rows(json.loads(result.stdout.decode("utf-8-sig")), period)
        except (OSError, ValueError, subprocess.SubprocessError):
            rows = None
        return {"rows": rows}

    # 为代理与周期分别缓存，默认参数固定本次循环对应的 CLI 参数。
    return {(agent, period): RemoteCache({"rows": None}, lambda a=agent, p=period: fetch(a, p), 60)
            for agent in ("codex", "antigravity") for period in ("daily", "monthly")}


# 按给定日期汇总用量。周总计从周一算起，趋势覆盖最近七天，缺少当月汇总时累加当月日记录。
def collect(folder, today, live=None, *, quota_live=None):
    daily, monthly, source = {}, {}, {}
    remaining = {}
    month_key = today.isoformat()[:7]
    for short, name in (("codex", "codex"), ("ag", "antigravity")):
        day_rows = live[name, "daily"].read()["rows"] if live else None
        month_rows = live[name, "monthly"].read()["rows"] if live else None
        # 日表与月表分别回退到本地文件，实时返回的有效空表仍然有效。
        if day_rows is None:
            day_rows = read_rows(folder / f"raw_{short}_daily.json", "daily")
        if month_rows is None:
            month_rows = read_rows(folder / f"raw_{short}_monthly.json", "monthly")
        daily[name] = day_rows or {}
        quota_cache = quota_live.get(name) if quota_live is not None else None
        cached = quota_cache.read() if quota_cache is not None else {}
        remaining[name] = quota.snapshot_windows(cached)
        source[name] = {"daily": "ccusage" if day_rows is not None else "missing",
                        "monthly": "ccusage" if month_rows is not None else "missing"}
        monthly[name] = (month_rows or {}).get(month_key)
        # 先取自然月汇总行；缺失时按年月前缀累加日表并限制单代理总量。
        if monthly[name] is None:
            current = [v for k, v in daily[name].items() if k.startswith(month_key)]
            monthly[name] = (min(sum(v[0] for v in current), MAX_TOKENS),
                             min(sum(v[1] for v in current), 1e9))
            if current:
                source[name]["monthly"] = "daily"
    # weekday 从周一的零开始，闭区间覆盖本周一至今天。
    week_start = (today - timedelta(days=today.weekday())).isoformat()
    weekly = []
    for rows in daily.values():
        current = [v for day, v in rows.items() if week_start <= day <= today.isoformat()]
        weekly.append((min(sum(v[0] for v in current), MAX_TOKENS),
                       min(sum(v[1] for v in current), 1e9)))
    week = []
    # 图表另取连续七个日期，跨周也保留，缺少记录的日期补零。
    for offset in range(6, -1, -1):
        date = (today - timedelta(days=offset)).isoformat()
        week.append(dict(date=date, tokens=sum(
            rows.get(date, (0, 0))[0] for rows in daily.values())))
    return dict(today=summarize(*(v.get(today.isoformat(), (0, 0)) for v in daily.values())),
                week_total=summarize(*weekly), month=summarize(*monthly.values()), week=week, source=source, quota=remaining)
