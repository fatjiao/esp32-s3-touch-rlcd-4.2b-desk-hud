# 按标的和周期缓存 15 秒的行情 K 线，刷新失败时保留已有图表。
"""On-demand five-minute futures candles."""
import json
import threading
from datetime import datetime, time as clock_time, timedelta
from time import monotonic
from urllib.parse import quote
from urllib.request import Request, urlopen

from . import market
from .remote import fetch_json, number


TTL = 15
MAX_CANDLES = 84
MAX_BYTES = 6144
SINA_URL = "https://stock2.finance.sina.com.cn/futures/api/jsonp.php/var/"
YAHOO_URL = "https://query1.finance.yahoo.com/v8/finance/chart/"
YAHOO_SYMBOLS = {"NQ": "NQ=F", "ES": "ES=F", "BTC": "BTC=F", "GC": "GC=F", "HSI": "^HSI"}
FEED_ERRORS = (OSError, ValueError, KeyError, IndexError, TypeError, AttributeError, OverflowError)


def fetch_sina(path):
    request = Request(SINA_URL + path, headers=market.SINA_HEADERS)
    with urlopen(request, timeout=4) as response:
        body = response.read(512 * 1024)
    try:
        payload = body.decode("utf-8-sig").strip()
    except UnicodeDecodeError:
        payload = body.decode("gb18030").strip()
    if payload.startswith(("[", "{")):
        return json.loads(payload)
    # 纯 JSON 可直接解析；JSONP 只取最外层括号间的载荷，缺括号视为坏响应。
    start, end = payload.find("("), payload.rfind(")")
    if not 0 <= start < end:
        raise ValueError("invalid Sina JSONP response")
    return json.loads(payload[start + 1:end])


def local_datetime(value):
    stamp = datetime.fromisoformat(value)
    # 无时区的行情按东八区解释，已有时区则换算到同一时间基准。
    if stamp.tzinfo is None:
        # 向下对齐到五分钟整点，同一桶内的成交用于合成一根蜡烛。
        return stamp.replace(tzinfo=market.SINA_TIMEZONE)
    return stamp.astimezone(market.SINA_TIMEZONE)


def candle_price(value):
    value = number(value, 0.01, 1e9)
    # 整数价省去小数部分以缩短响应，非整数保留已校验精度。
    return int(value) if value.is_integer() else value


def candle(values):
    o, h, l, c = map(candle_price, values)
    # 开收盘必须落在高低区间内，坏记录由上层按行跳过。
    if l > min(o, c) or h < max(o, c):
        raise ValueError("invalid candle range")
    return {"o": o, "h": h, "l": l, "c": c}


def domestic_bars(symbol):
    # IF 和 IM 的连续合约加后缀 0，直接取五分钟线。
    rows = fetch_sina(f"InnerFuturesNewService.getFewMinLine?symbol={symbol}0&type=5")
    result = {}
    for row in rows:
        try:
            stamp = local_datetime(row["d"])
            result[stamp] = candle(row[k] for k in "ohlc")
        except (ValueError, KeyError, TypeError):
            continue
    return result


def minute_values(row):
    # 兼容按键命名的行情行和按固定位置排列的数组行。
    if isinstance(row, dict):
        stamp = row.get("d") or row.get("t") or row.get("time") or row.get("datetime")
        if row.get("date") and stamp is not None and len(stamp) <= 8:
            stamp = f'{row["date"]} {stamp}'
        return stamp, row.get("p") or row.get("price") or row.get("c")

    stamp, price = row[:2]
    if isinstance(stamp, str) and len(stamp) == 10 and stamp[4] == "-":
        return f"{stamp} {price}", row[2]
    return stamp, price


def bucket(stamp):
    # 向下对齐到五分钟整点，同一桶内的成交用于合成一根蜡烛。
    return stamp.replace(minute=stamp.minute // 5 * 5, second=0, microsecond=0)


def global_minutes(payload, latest):
    # Sina may nest its data in the standard result envelope.
    data = payload.get("result", payload)
    data = data.get("data", data)
    rows = data["minLine_1d"]
    anchor = datetime.now(market.SINA_TIMEZONE)
    if latest and latest["updated_at"]:
        anchor = datetime.fromtimestamp(latest["updated_at"], market.SINA_TIMEZONE)
    if isinstance(data.get("date"), str):
        anchor = local_datetime(data["date"]) + timedelta(days=1, microseconds=-1)

    # Some minute series carry only local clock times. Walk backward from the
    # latest session minute to disambiguate the midnight boundary.
    samples = {}
    # 从最新分钟反推日期；只有时分且晚于锚点时，归入前一日。
    for row in reversed(rows):
        try:
            raw_stamp, raw_price = minute_values(row)
            price = candle_price(raw_price)
            try:
                stamp = local_datetime(raw_stamp)
            except ValueError:
                stamp = datetime.combine(anchor.date(), clock_time.fromisoformat(raw_stamp),
                                         market.SINA_TIMEZONE)
                if stamp > anchor:
                    stamp -= timedelta(days=1)
            anchor = stamp
            samples.setdefault(stamp, price)
        except (ValueError, KeyError, IndexError, TypeError, AttributeError):
            continue
    return samples


# 按时间先后聚合分钟价格，第一笔定开盘，最后一笔定收盘，中途更新高低点。
def aggregate_minutes(samples):
    result = {}
    for stamp, price in sorted(samples.items()):
        current = result.setdefault(bucket(stamp), {"o": price, "h": price, "l": price, "c": price})
        current.update(h=max(current["h"], price), l=min(current["l"], price), c=price)
    return result


def update_last_bar(result, last_minute, latest):
    if not latest or latest["stale"] or latest["price"] is None:
        return
    stamp = datetime.fromtimestamp(latest["updated_at"], market.SINA_TIMEZONE)
    last_bucket = bucket(last_minute)
    # 仅让同桶且更新的盘口修正高低与收盘，防止旧价覆盖尾柱。
    if stamp >= last_minute and bucket(stamp) == last_bucket:
        price = candle_price(latest["price"])
        last = result[last_bucket]
        last.update(h=max(last["h"], price), l=min(last["l"], price), c=price)


def yahoo_bars(symbol, interval="5m"):
    url = YAHOO_URL + quote(YAHOO_SYMBOLS[symbol], safe="") + ("?interval=1d&range=6mo" if interval == "1d" else "?interval=5m&range=1d")
    result = fetch_json(url)["chart"]["result"][0]
    prices = result["indicators"]["quote"][0]
    bars = {}
    # 时间戳与四个价格数组逐项配对，缺价或非法范围仅跳过该根。
    series = (prices[key] for key in ("open", "high", "low", "close"))
    for stamp, *values in zip(result["timestamp"], *series):
        try:
            time_in_china = datetime.fromtimestamp(stamp, market.SINA_TIMEZONE)
            bars[time_in_china] = candle(values)
        except (ValueError, TypeError, OverflowError, OSError):
            continue
    return bars


def daily_bars(symbol):
    domestic = symbol not in YAHOO_SYMBOLS
    # 按境内外选择日线接口，统一将交易日期映射到对应 OHLC。
    path = (f"InnerFuturesNewService.getDailyKLine?symbol={symbol}0" if domestic else
            f"GlobalFuturesNewService.getGlobalFuturesDailyKLine?symbol={symbol}")
    rows = fetch_sina(path)
    bars = {}
    for row in rows:
        try:
            # 兼容按键命名的行情行和按固定位置排列的数组行。
            if isinstance(row, dict):
                stamp = row.get("d") or row["date"]
                values = [row[k] if k in row else row[name]
                          for k, name in zip("ohlc", ("open", "high", "low", "close"))]
            else:
                stamp, *values = row[:5]
            bars[local_datetime(stamp)] = candle(values)
        except FEED_ERRORS:
            continue
    return bars


# 按 5m 或 1d 返回来源和蜡烛数据；支持 Yahoo 的标的在新浪数据不足时尝试备用源。
def fetch_bars(symbol, latest_quote, interval="5m"):
    if interval == "1d":
        if symbol not in YAHOO_SYMBOLS:
            return "sina", daily_bars(symbol)
        try:
            bars = daily_bars(symbol)
            # 外盘日线足够长就采用新浪；不足时尝试 Yahoo，备用源无数据可沿用已有日线。
            if len(bars) >= MAX_CANDLES:
                return "sina", bars
        except FEED_ERRORS:
            bars = {}
        try:
            fallback = yahoo_bars(symbol, interval)
            if fallback:
                return "yahoo", fallback
        except FEED_ERRORS:
            if not bars:
                raise
        return "sina", bars
    if symbol not in YAHOO_SYMBOLS:
        return "sina", domestic_bars(symbol)

    try:
        payload = fetch_sina(f"GlobalFuturesService.getGlobalFuturesMinLine?symbol={symbol}")
        samples = global_minutes(payload, None)
        bars = aggregate_minutes(samples)
        # 外盘五分钟线至少需要四个桶，否则改读 Yahoo 的同周期序列。
        if len(bars) >= 4:
            latest = latest_quote(symbol)
            if latest and latest["updated_at"]:
                samples = global_minutes(payload, latest)
                bars = aggregate_minutes(samples)
            update_last_bar(bars, max(samples), latest)
            return "sina", bars
    except FEED_ERRORS:
        pass
    return "yahoo", yahoo_bars(symbol)


# 串行刷新同一标的和周期的图表，首次取数前提供空蜡烛列表。
class KlineCache:
    """Serialize concurrent refreshes for one symbol and keep its last good chart."""

    def __init__(self, symbol, latest_quote, interval="5m"):
        self.symbol = symbol
        self.latest_quote = latest_quote
        self.lock = threading.Lock()
        # 每个标的和周期独立计时，首次读取立即尝试刷新。
        self.expires = 0
        self.data = {"symbol": symbol, "interval": interval, "source": "placeholder",
                     "stale": True, "candles": []}

    def read(self, limit):
        with self.lock:
            # 持锁串行取数，失败保留上次蜡烛并标旧；返回最近 limit 根的切片。
            if monotonic() >= self.expires:
                try:
                    source, bars = fetch_bars(self.symbol, self.latest_quote, self.data["interval"])
                    if not bars:
                        raise ValueError("no usable candles")
                    candles = [{"t": stamp.strftime("%m-%d" if self.data["interval"] == "1d" else "%H:%M"), **bars[stamp]}
                               for stamp in sorted(bars)[-MAX_CANDLES:]]
                    self.data = {**self.data, "source": source, "stale": False, "candles": candles}
                except FEED_ERRORS:
                    self.data = {**self.data, "stale": True}
                self.expires = monotonic() + TTL
            return {**self.data, "candles": self.data["candles"][-limit:]}

