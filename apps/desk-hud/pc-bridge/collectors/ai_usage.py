import json
from datetime import timedelta

MAX_TOKENS = 10**15


def metric(value, cap, convert):
    try:
        value = convert(value)
        return min(value, cap) if 0 <= value < float("inf") else None
    except (OverflowError, TypeError, ValueError):
        return None


def read_rows(path, period):
    try:
        with path.open(encoding="utf-8-sig") as file:
            doc = json.load(file)
        rows = doc.get(period) if isinstance(doc, dict) else doc
        if not isinstance(rows, list):
            return None
    except (OSError, ValueError):
        return None
    parsed = {}
    for row in rows:
        if not isinstance(row, dict):
            continue
        key = row.get("date") or row.get("month")
        if not isinstance(key, str):
            continue
        tokens = metric(row.get("totalTokens", row.get("total_tokens")), MAX_TOKENS, int)
        cost = metric(row.get("totalCost", row.get("total_cost", row.get("costUSD", row.get("cost")))), 1e9, float)
        if tokens is not None or cost is not None:
            parsed[key[:7] if period == "monthly" else key[:10]] = (tokens or 0, cost or 0)
    return parsed if parsed or not rows else None


def summarize(codex, ag):
    tokens = codex[0] + ag[0]
    share = round(100 * codex[0] / tokens) if tokens else 0
    return dict(tokens=tokens, cost_usd=round(codex[1] + ag[1], 4),
                codex_tokens=codex[0], antigravity_tokens=ag[0],
                codex_pct=share, antigravity_pct=100 - share if tokens else 0)


def collect(folder, today):
    daily, monthly, source = {}, {}, {}
    month_key = today.isoformat()[:7]
    for short, name in (("codex", "codex"), ("ag", "antigravity")):
        day_rows = read_rows(folder / f"raw_{short}_daily.json", "daily")
        month_rows = read_rows(folder / f"raw_{short}_monthly.json", "monthly")
        daily[name] = day_rows or {}
        source[name] = {"daily": "ccusage" if day_rows is not None else "missing",
                        "monthly": "ccusage" if month_rows is not None else "missing"}
        monthly[name] = (month_rows or {}).get(month_key)
        if monthly[name] is None:
            current = [v for k, v in daily[name].items() if k.startswith(month_key)]
            monthly[name] = (min(sum(v[0] for v in current), MAX_TOKENS),
                             min(sum(v[1] for v in current), 1e9))
            if current:
                source[name]["monthly"] = "daily"
    week = []
    for offset in range(6, -1, -1):
        date = (today - timedelta(days=offset)).isoformat()
        week.append(dict(date=date, tokens=sum(
            rows.get(date, (0, 0))[0] for rows in daily.values())))
    return dict(today=summarize(*(v.get(today.isoformat(), (0, 0)) for v in daily.values())),
                month=summarize(*monthly.values()), week=week, source=source)
