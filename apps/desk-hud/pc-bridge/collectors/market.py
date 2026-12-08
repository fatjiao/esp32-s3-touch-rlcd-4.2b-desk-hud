import re
from datetime import datetime, timedelta, timezone
from urllib.parse import quote
from urllib.request import Request, urlopen

from .remote import RemoteCache, fetch_json, number


PROVIDER_SYMBOLS = {"NDX": "^NDX", "000300": "000300.SS"}
SINA_SYMBOLS = {
    "NQ": "hf_NQ", "ES": "hf_ES", "BTC": "hf_BTC", "GC": "hf_GC",
    "HSI": "hf_HSI", "IF": "nf_IF0", "IM": "nf_IM0",
}
ALIASES = {"IF0": "IF", "沪深300": "IF", "IM0": "IM", "中证1000": "IM"}
MAX_QUOTES = 8
MAX_POINTS = 20
SINA_MAX_POINTS = 16
SINA_TTL = 5
SINA_TIMEZONE = timezone(timedelta(hours=8))
SINA_LINE = re.compile(r'var hq_str_(\w+)\s*=\s*"([^"]*)"')


def normalize_symbol(symbol):
    symbol = symbol.strip().upper()
    return ALIASES.get(symbol, symbol)


def placeholder(symbol):
    return dict(symbol=symbol, price=None, change_pct=None, points=[], updated_at=0,
                source="placeholder", stale=True)


def parse_sina_quote(symbol, fields, previous):
    if SINA_SYMBOLS[symbol].startswith("hf_"):
        price, high, low, day, clock = (fields[i] for i in (0, 4, 5, 12, 6))
        settle = float(fields[7])
    else:
        price, high, low, day, clock = (fields[i] for i in (3, 1, 2, 36, 37))
        settle = float(fields[14]) or float(fields[13])

    price = number(price, 0.01, 1e9)
    change = number(100 * (price / number(settle, 0.0001, 1e9, 4) - 1), -100, 1e6)
    updated_at = int(datetime.fromisoformat(f"{day}T{clock}").replace(
        tzinfo=SINA_TIMEZONE).timestamp())
    points = previous["points"]
    if not points:
        points = [number(v, 0, 1e9) for v in (settle, low, high, price)]
    elif price != previous["price"]:
        points = (points + [price])[-SINA_MAX_POINTS:]
    return dict(symbol=symbol, price=price, change_pct=change, points=points,
                updated_at=updated_at, source="sina", stale=False)


def sina_cache(symbols):
    rows = {symbol: placeholder(symbol) for symbol in symbols}
    url = "https://hq.sinajs.cn/list=" + ",".join(SINA_SYMBOLS[symbol] for symbol in symbols)

    def fetch():
        nonlocal rows
        request = Request(url, headers={
            "Referer": "https://finance.sina.com.cn", "User-Agent": "Mozilla/5.0",
        })
        with urlopen(request, timeout=4) as response:
            payloads = dict(SINA_LINE.findall(response.read(32 * 1024).decode("gbk")))
        refreshed = {}
        for symbol in symbols:
            previous = rows[symbol]
            try:
                fields = payloads[SINA_SYMBOLS[symbol]].split(",")
                refreshed[symbol] = parse_sina_quote(symbol, fields, previous)
            except (KeyError, IndexError, ValueError, OverflowError):
                refreshed[symbol] = {**previous, "stale": True}
        rows = refreshed
        return {"rows": rows}

    return RemoteCache({"rows": rows}, fetch, SINA_TTL)


def quote_cache(symbol):
    provider = PROVIDER_SYMBOLS.get(symbol, symbol)

    def fetch():
        url = "https://query1.finance.yahoo.com/v8/finance/chart/" + quote(provider, safe="")
        chart = fetch_json(url + "?range=1d&interval=5m")["chart"]["result"][0]
        meta = chart["meta"]
        price = number(meta["regularMarketPrice"], 0, 1e9)
        previous = number(meta["chartPreviousClose"], 0.0001, 1e9, 4)
        change = number(100 * (price / previous - 1), -100, 1e6)
        points = [number(v, 0, 1e9) for v in chart["indicators"]["quote"][0]["close"] if v is not None]
        if len(points) > MAX_POINTS:
            points = [points[i * (len(points) - 1) // (MAX_POINTS - 1)] for i in range(MAX_POINTS)]
        return dict(symbol=symbol, price=price, change_pct=change, points=points,
                    updated_at=int(number(meta["regularMarketTime"], 0, 4102444800, 0)),
                    source="yahoo")

    return RemoteCache(placeholder(symbol), fetch, 60)
