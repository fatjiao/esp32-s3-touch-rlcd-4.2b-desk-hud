from urllib.parse import quote

from .remote import RemoteCache, fetch_json, number


PROVIDER_SYMBOLS = {"NDX": "^NDX", "000300": "000300.SS", "BTC": "BTC-USD"}
MAX_QUOTES = 6
MAX_POINTS = 20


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

    return RemoteCache(dict(symbol=symbol, price=None, change_pct=None, points=[], updated_at=0),
                       fetch, 60)
