# 新浪主力合约报价按批次缓存 2 秒，其他自选标的使用 Yahoo 的 60 秒缓存，失败时保留旧值。
import re
from datetime import datetime, timedelta, timezone
from urllib.parse import quote
from urllib.request import Request, urlopen

from .remote import RemoteCache, fetch_json, number


PROVIDER_SYMBOLS = {"NDX": "^NDX", "000300": "000300.SS"}
SINA_SYMBOLS = {
    # 七个 HUD 代码映射为新浪批量接口键，hf 系列与境内 nf 系列的盘口列布局不同。
    "NQ": "hf_NQ", "ES": "hf_ES", "BTC": "hf_BTC", "GC": "hf_GC",
    "HSI": "hf_HSI", "IF": "nf_IF0", "IM": "nf_IM0",
}
ALIASES = {"IF0": "IF", "沪深300": "IF", "IM0": "IM", "中证1000": "IM"}
MAX_QUOTES = 8
MAX_POINTS = 20
SINA_MAX_POINTS = 16
SINA_TTL = 2
SINA_TIMEZONE = timezone(timedelta(hours=8))
SINA_LINE = re.compile(r'var hq_str_(\w+)\s*=\s*"([^"]*)"')
SINA_HEADERS = {"Referer": "https://finance.sina.com.cn", "User-Agent": "Mozilla/5.0"}


def normalize_symbol(symbol):
    # 统一大小写并折叠中文和连续合约别名，使缓存共用同一个键。
    symbol = symbol.strip().upper()
    return ALIASES.get(symbol, symbol)


def placeholder(symbol):
    # 首帧保留标的，价格未知、走势为空，便于后续逐行替换。
    return dict(symbol=symbol, price=None, change_pct=None, points=[], updated_at=0,
                source="placeholder", stale=True)


def sina_book_price(fields, index):
    try:
        # 盘口缺列或价格越界时只舍弃该档报价。
        return number(fields[index], 0.01, 1e9)
    except (IndexError, ValueError):
        return None


def parse_sina_quote(symbol, fields, previous):
    international = SINA_SYMBOLS[symbol].startswith("hf_")
    if international:
        price, high, low, day, clock = (fields[i] for i in (0, 4, 5, 12, 6))
        settle = float(fields[7])
        bid_index, ask_index = 2, 3
    else:
        price, high, low, day, clock = (fields[i] for i in (3, 1, 2, 36, 37))
        settle = float(fields[14]) or float(fields[13])
        bid_index, ask_index = 16, 26

    bid = sina_book_price(fields, bid_index)
    ask = sina_book_price(fields, ask_index)
    # 外盘双边报价齐全时取中点，否则使用成交价；涨跌幅以结算参考价为基准。
    if international and bid is not None and ask is not None:
        price = round((bid + ask) / 2, 3)
    else:
        price = number(price, 0.01, 1e9)
    change = number(100 * (price / number(settle, 0.0001, 1e9, 4) - 1), -100, 1e6)
    updated_at = int(datetime.fromisoformat(f"{day}T{clock}").replace(
        tzinfo=SINA_TIMEZONE).timestamp())
    points = previous["points"]
    # 首次用结算、低、高和现价建立走势，以后仅追加变价点并保留最近一段。
    if not points:
        points = [number(v, 0, 1e9) for v in (settle, low, high)] + [price]
    elif price != previous["price"]:
        points = (points + [price])[-SINA_MAX_POINTS:]
    row = dict(symbol=symbol, price=price, bid=bid, ask=ask, change_pct=change,
               points=points, updated_at=updated_at, source="sina", stale=False)
    if not international:
        row.update(bid=bid if bid is not None else price, ask=ask if ask is not None else price)
        if bid is None and ask is None:
            row["has_book"] = False
    return row


# 批量请求新浪报价，单个标的解析失败时仅将该行旧报价标为过期。
def fetch_sina_quotes(previous_rows):
    url = "https://hq.sinajs.cn/list=" + ",".join(SINA_SYMBOLS[symbol] for symbol in previous_rows)
    with urlopen(Request(url, headers=SINA_HEADERS), timeout=4) as response:
        # GBK 文本中的每条变量赋值由正则拆成行情键与引号内的逗号分隔载荷。
        payloads = dict(SINA_LINE.findall(response.read(32 * 1024).decode("gbk")))
    refreshed = {}
    for symbol, previous in previous_rows.items():
        try:
            fields = payloads[SINA_SYMBOLS[symbol]].split(",")
            refreshed[symbol] = parse_sina_quote(symbol, fields, previous)
        except (KeyError, IndexError, ValueError, OverflowError):
            refreshed[symbol] = {**previous, "stale": True}
    return refreshed


def sina_cache(symbols):
    rows = {symbol: placeholder(symbol) for symbol in symbols}

    def fetch():
        # 跨刷新保存逐行结果，供下一轮延续走势或在单行失败时复用。
        nonlocal rows
        rows = fetch_sina_quotes(rows)
        return {"rows": rows}

    return RemoteCache({"rows": rows}, fetch, SINA_TTL)


# 从 Yahoo 日内五分钟收盘价生成走势，点数过多时等距抽样。
def quote_cache(symbol):
    # 其他自选标的使用 Yahoo，先将本地显示代码转换成服务端代码。
    provider = PROVIDER_SYMBOLS.get(symbol, symbol)

    def fetch():
        url = "https://query1.finance.yahoo.com/v8/finance/chart/" + quote(provider, safe="")
        chart = fetch_json(url + "?range=1d&interval=5m")["chart"]["result"][0]
        meta = chart["meta"]
        price = number(meta["regularMarketPrice"], 0, 1e9)
        previous = number(meta["chartPreviousClose"], 0.0001, 1e9, 4)
        change = number(100 * (price / previous - 1), -100, 1e6)
        points = [number(v, 0, 1e9) for v in chart["indicators"]["quote"][0]["close"] if v is not None]
        # 超过显示点数时按索引等距抽取，首尾收盘价都保留。
        if len(points) > MAX_POINTS:
            points = [points[i * (len(points) - 1) // (MAX_POINTS - 1)] for i in range(MAX_POINTS)]
        return dict(symbol=symbol, price=price, change_pct=change, points=points,
                    updated_at=int(number(meta["regularMarketTime"], 0, 4102444800, 0)),
                    source="yahoo")

    return RemoteCache(placeholder(symbol), fetch, 60)
