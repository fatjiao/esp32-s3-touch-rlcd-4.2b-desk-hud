import json
import sqlite3
import subprocess
import sys
import tempfile
import threading
import unittest
from datetime import date, datetime, timedelta, timezone
from io import BytesIO
from pathlib import Path
from unittest.mock import Mock, patch
from urllib.error import HTTPError
from urllib.parse import parse_qs
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import server
from collectors import ai_status, ai_usage, kline, lyrics, market, pc_stats, quota, remote


def sina_jsonp(data):
    return BytesIO(b"var=(" + json.dumps(data).encode("ascii") + b");")


def antigravity_database(path, *rows):
    connection = sqlite3.connect(path)
    try:
        with connection:
            connection.execute("CREATE TABLE conversation_summaries ("
                               "title TEXT, status TEXT, not_fully_idle INTEGER, last_modified_time TEXT)")
            connection.executemany("INSERT INTO conversation_summaries VALUES (?, ?, ?, ?)", rows)
    finally:
        connection.close()


def sina_fields(symbol, price, *, bid="", ask=""):
    if symbol in ("IF", "IM"):
        fields = [""] * 38
        fields[:4] = ["100", "115", "95", str(price)]
        fields[13:15] = ["90", "100"]
        fields[16], fields[26] = str(bid), str(ask)
        fields[36:38] = ["2026-12-08", "14:05:06"]
    else:
        fields = [""] * 14
        fields[0] = str(price)
        fields[2:4] = [str(bid), str(ask)]
        fields[4:8] = ["115", "95", "14:05:06", "100"]
        fields[12:14] = ["2026-12-08", "期货"]
    return fields


class WeeklyUsageTests(unittest.TestCase):
    def test_calendar_week(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)
            today = date(2026, 12, 2)
            self.assertEqual(ai_usage.collect(path, today)["week_total"], ai_usage.summarize((0, 0), (0, 0)))
            for agent, scale in (("codex", 1), ("ag", 2)):
                rows = [dict(date=day, totalTokens=n * scale, totalCost=n * scale / 10)
                        for day, n in (("2026-11-29", 99), ("2026-11-30", 2),
                                       ("2026-12-02", 3), ("2026-12-03", 99))]
                (path / f"raw_{agent}_daily.json").write_text(json.dumps(rows))
            self.assertEqual(ai_usage.collect(path, today)["week_total"], ai_usage.summarize((5, .5), (10, 1)))


class SinaTests(unittest.TestCase):
    def test_hf_quote_uses_book_midpoint(self):
        self.assertEqual(market.SINA_TTL, 2)
        fields = sina_fields("NQ", "110.607", bid=110.25, ask=110.50)
        result = market.parse_sina_quote("NQ", fields, market.placeholder("NQ"))
        self.assertEqual((result["bid"], result["ask"], result["price"]), (110.25, 110.50, 110.375))
        self.assertEqual(result["change_pct"], 10.38)
        self.assertEqual(result["points"], [100, 95, 115, 110.375])
        self.assertEqual(result["updated_at"],
                         int(datetime(2026, 12, 8, 6, 5, 6, tzinfo=timezone.utc).timestamp()))

    def test_hf_quote_falls_back_to_last_price_with_incomplete_book(self):
        fields = sina_fields("NQ", 110, bid=109.8, ask=0)
        result = market.parse_sina_quote("NQ", fields, market.placeholder("NQ"))
        self.assertEqual((result["bid"], result["ask"], result["price"]), (109.8, None, 110))

    def test_nf_quote_uses_previous_close_when_settlement_is_zero(self):
        fields = sina_fields("IF", 99, bid=98.8, ask=0)
        fields[14] = "0"
        result = market.parse_sina_quote("IF", fields, market.placeholder("IF"))
        self.assertEqual(result["price"], 99)
        self.assertEqual((result["bid"], result["ask"]), (98.8, 99))
        self.assertEqual(result["change_pct"], 10)
        self.assertEqual(result["points"], [90, 95, 115, 99])
        self.assertEqual(result["updated_at"],
                         int(datetime(2026, 12, 8, 6, 5, 6, tzinfo=timezone.utc).timestamp()))

    def test_domestic_quotes_at_close(self):
        for symbol in ("IF", "IM"):
            with self.subTest(symbol=symbol):
                fields = sina_fields(symbol, 104.5)
                fields[37] = "15:00:00"
                result = market.parse_sina_quote(symbol, fields, market.placeholder(symbol))
                self.assertEqual((result["price"], result["change_pct"]), (104.5, 4.5))
                self.assertEqual((result["bid"], result["ask"], result["has_book"]),
                                 (104.5, 104.5, False))
                self.assertEqual(result["updated_at"],
                                 int(datetime(2026, 12, 8, 7, tzinfo=timezone.utc).timestamp()))


class BridgeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)
        config = server.load_config(self.folder / "absent.json")
        config.update(host="127.0.0.1", port=0, watchlist=["NVDA"],
                      ccusage_out_dir=str(self.folder),
                      codex_state_db=str(self.folder / "absent.sqlite"))
        self.quotas = {agent: Mock(**{"read.return_value": quota.empty_quota_windows()})
                       for agent in ai_status.AGENTS}
        cache = patch.object(quota, "quota_cache", return_value=self.quotas)
        cache.start()
        self.addCleanup(cache.stop)
        for collector in ("market", "weather"):
            mock = patch(f"collectors.{collector}.fetch_json", side_effect=TimeoutError)
            mock.start()
            self.addCleanup(mock.stop)
        self.base = self.start_server(config)

    def start_server(self, config):
        httpd = server.make_server(config)
        thread = threading.Thread(target=httpd.serve_forever)
        thread.start()
        self.addCleanup(httpd.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(httpd.shutdown)
        return f"http://127.0.0.1:{httpd.server_port}"

    def get(self, route):
        with urlopen(self.base + route, timeout=3) as response:
            self.assertEqual(response.status, 200)
            self.assertEqual(response.headers.get_content_type(), "application/json")
            return response.read()

    def post(self, state, agent="codex"):
        body = json.dumps({"agent": agent, "state": state, "title": "Integration check"})
        request = Request(self.base + "/api/v1/ai-status", body.encode("utf-8"),
                          {"Content-Type": "application/json"}, method="POST")
        with urlopen(request, timeout=3) as response:
            self.assertEqual(response.status, 200)
            return json.load(response)

    def test_health(self):
        health = json.loads(self.get("/api/v1/health"))
        self.assertEqual(health["status"], "ok")
        self.assertEqual(set(health["collectors"]), {"ai_usage", "ai_status", "weather", "market"})
        self.assertTrue(health["collectors"]["weather"]["stale"])

    def test_snapshot_schema_size_and_offline(self):
        body = self.get("/api/v1/snapshot")
        self.assertLess(len(body), 4096)
        snapshot = json.loads(body.decode("utf-8"))
        self.assertEqual(set(snapshot), {
            "clock", "weather", "indoor", "device", "bridge_online", "ai_status", "ai_usage", "market", "pc",
        })
        self.assertRegex(snapshot["clock"]["time"], r"^\d{2}:\d{2}:\d{2}$")
        self.assertEqual(set(snapshot["pc"]), set(pc_stats.FIELDS))
        self.assertEqual(set(snapshot["ai_status"]), {"codex", "antigravity"})
        self.assertEqual(len(snapshot["ai_usage"]["week"]), 7)
        self.assertEqual(snapshot["ai_usage"]["quota"], {
            agent: dict(h5_pct=None, week_pct=None, h5_reset="", week_reset="") for agent in ai_status.AGENTS
        })
        self.assertIsNone(snapshot["weather"]["temp_c"])
        self.assertEqual(snapshot["market"][0]["symbol"], "NVDA")
        self.assertTrue(snapshot["market"][0]["stale"])
        self.assertEqual(snapshot["market"][0]["points"], [])

    def test_seven_futures_snapshot_size_and_stale_cache(self):
        config = server.load_config(self.folder / "absent.json")
        expected = ["NQ", "ES", "BTC", "GC", "HSI", "IF", "IM"]
        self.assertEqual(config["watchlist"], expected)
        config.update(host="127.0.0.1", port=0, ccusage_out_dir=str(self.folder),
                      codex_state_db=str(self.folder / "absent.sqlite"),
                      watchlist=[*expected[:5], " 沪深300 ", "im0", "IF0", "中证1000"])
        cache = market.sina_cache(expected)
        with patch.object(market, "sina_cache", return_value=cache) as create_cache:
            self.base = self.start_server(config)
        create_cache.assert_called_once_with(expected)
        with patch.object(market, "urlopen") as fetch:
            for i in range(20):
                price = 101234.25 + i / 4
                payload = "\n".join(
                    'var hq_str_' + market.SINA_SYMBOLS[s] + '="' +
                    ",".join(sina_fields(s, price if s in ("IF", "IM") else "101234.607",
                                         bid=price - 0.25, ask=price + 0.25)) + '";'
                    for s in expected)
                fetch.return_value = BytesIO(payload.encode("gbk"))
                cache._refresh()
            fetch.return_value = BytesIO(payload.encode("gbk"))
            cache._refresh()
            self.assertEqual(fetch.call_count, 21)
            request = fetch.call_args.args[0]
            self.assertEqual(request.full_url, "https://hq.sinajs.cn/list="
                             "hf_NQ,hf_ES,hf_BTC,hf_GC,hf_HSI,nf_IF0,nf_IM0")
            self.assertEqual(request.get_header("Referer"), "https://finance.sina.com.cn")
            pc = dict(cpu_pct=42.3, mem_pct=68.2, mem_used_gb=21.8, mem_total_gb=32.0,
                      disk_pct=85.6, disk_free_gb=146.0, uptime_min=123456)
            now = 1796774400
            for agent, percentages in zip(ai_status.AGENTS, ((87, 92), (72, 61))):
                self.quotas[agent].read.return_value = dict(
                    h5_pct=percentages[0], week_pct=percentages[1],
                    h5_reset_at=now + 16200, week_reset_at=now + 406800,
                )
            with (patch.object(pc_stats.PCStats, "read", return_value=pc),
                  patch.object(quota.time, "time", return_value=now)):
                body = self.get("/api/v1/snapshot")
            snapshot = json.loads(body)
            self.assertEqual(snapshot["pc"], pc)
            self.assertEqual(snapshot["ai_usage"]["quota"], {
                "codex": dict(h5_pct=87, week_pct=92, h5_reset="4h30m", week_reset="4d17h"),
                "antigravity": dict(h5_pct=72, week_pct=61, h5_reset="4h30m", week_reset="4d17h"),
            })
            self.assertLess(len(body), 4096)
            print(f"\n7 futures with full rolling history, PC stats and quota resets: {len(body)} bytes", flush=True)
            rows = snapshot["market"]
            self.assertEqual([q["symbol"] for q in rows], expected)
            for q in rows:
                self.assertNotIn("candles", q)
                self.assertEqual(q["source"], "sina")
                self.assertFalse(q["stale"])
                self.assertEqual((q["bid"], q["ask"], q["price"]), (101238.75, 101239.25, 101239))
                self.assertEqual(q["points"], [101235.25 + i / 4 for i in range(16)])

            fetch.return_value = BytesIO(payload.split("\n", 1)[1].encode("gbk"))
            cache._refresh()
            partial = json.loads(self.get("/api/v1/snapshot"))["market"]
            self.assertEqual(partial[0], {**rows[0], "stale": True})
            self.assertEqual(partial[1:], rows[1:])
            fetch.side_effect = TimeoutError
            cache._refresh()
            stale = json.loads(self.get("/api/v1/snapshot"))["market"]
            self.assertEqual(stale, [{**q, "stale": True} for q in rows])

    def test_kline_domestic_jsonp_and_size(self):
        start = datetime(2026, 12, 9, 13)
        rows = [
            dict(d=(start + timedelta(minutes=i * 5)).isoformat(sep=" "),
                 o="101234.25", h="101241.25", l="101229.75", c="101236.50")
            for i in range(31)
        ]
        with patch.object(kline, "urlopen", side_effect=lambda *a, **kw: sina_jsonp(rows)) as fetch:
            for symbol in ("IF", "IM"):
                with self.subTest(symbol=symbol):
                    body = self.get(f"/api/v1/kline?symbol={symbol}&interval=5m&limit=28")
                    self.assertLess(len(body), 2048)
                    self.assertEqual(json.loads(body), dict(
                        symbol=symbol, interval="5m", source="sina", stale=False, candles=[
                            dict(t=row["d"][11:16], o=101234.25, h=101241.25, l=101229.75, c=101236.50)
                            for row in rows[-28:]
                        ],
                    ))
                    print(f"\n{symbol} with 28 OHLC candles: {len(body)} bytes", flush=True)
                    request = fetch.call_args.args[0]
                    self.assertEqual(request.full_url, kline.SINA_URL +
                                     f"InnerFuturesNewService.getFewMinLine?symbol={symbol}0&type=5")
                    self.assertEqual(request.get_header("Referer"), "https://finance.sina.com.cn")
                    self.assertEqual(request.get_header("User-agent"), "Mozilla/5.0")

    def test_kline_international_aggregates_latest_quote(self):
        start = datetime(2026, 12, 9, 17, tzinfo=market.SINA_TIMEZONE)
        samples = [((start + timedelta(minutes=i)).isoformat(), str(price)) for i, price in
                   [(0, 100), (1, 98), (4, 105), (5, 106), (10, 107), (15, 109), (16, 108)]]
        latest = {**market.placeholder("NQ"), "stale": False, "price": 110.25,
                  "updated_at": int((start + timedelta(minutes=16, seconds=20)).timestamp())}
        with patch.object(kline, "urlopen", return_value=sina_jsonp({"minLine_1d": samples})), \
                patch.object(market, "fetch_sina_quotes", return_value={"NQ": latest}):
            chart = json.loads(self.get("/api/v1/kline?symbol=NQ&interval=5m&limit=28"))
        self.assertEqual((chart["symbol"], chart["interval"], chart["source"], chart["stale"]),
                         ("NQ", "5m", "sina", False))
        self.assertEqual(chart["candles"], [
            dict(t="17:00", o=100, h=105, l=98, c=105),
            dict(t="17:05", o=106, h=106, l=106, c=106),
            dict(t="17:10", o=107, h=107, l=107, c=107),
            dict(t="17:15", o=109, h=110.25, l=108, c=110.25),
        ])

    def test_kline_yahoo_fallback_on_sparse_sina_with_stale_cache(self):
        start = datetime(2026, 12, 9, 17, tzinfo=market.SINA_TIMEZONE)
        # Four minute quotes still leave only one five-minute bucket.
        samples = [((start + timedelta(minutes=i)).isoformat(), "20000") for i in range(4)]
        chart = {"chart": {"result": [{
            "timestamp": [int((start + timedelta(minutes=5 * i)).timestamp()) for i in range(3)],
            "indicators": {"quote": [{
                "open": [20000, None, 20010], "high": [20015, None, 20020],
                "low": [19995, None, 20000], "close": [20011, None, 20007],
            }]},
        }]}}
        route = "/api/v1/kline?symbol=HSI&interval=5m&limit=28"
        with patch.object(kline, "monotonic", return_value=100) as clock, \
                patch.object(kline, "urlopen", return_value=sina_jsonp({"minLine_1d": samples})) as sina, \
                patch.object(kline, "fetch_json", return_value=chart) as yahoo:
            initial = json.loads(self.get(route))
            self.assertEqual((initial["source"], initial["stale"]), ("yahoo", False))
            self.assertEqual(initial["candles"], [
                dict(t="17:00", o=20000, h=20015, l=19995, c=20011),
                dict(t="17:10", o=20010, h=20020, l=20000, c=20007),
            ])
            yahoo.assert_called_once_with(kline.YAHOO_URL + "%5EHSI?interval=5m&range=1d")
            clock.return_value = 114
            limited = json.loads(self.get(route.replace("limit=28", "limit=1")))
            self.assertEqual(limited["candles"], initial["candles"][-1:])
            self.assertFalse(limited["stale"])
            sina.assert_called_once()
            clock.return_value = 115
            sina.side_effect = yahoo.side_effect = TimeoutError
            self.assertEqual(json.loads(self.get(route)), {**initial, "stale": True})
            self.assertEqual(sina.call_count, 2)
            self.assertEqual(yahoo.call_count, 2)

    def test_daily_history(self):
        from datetime import date, timedelta
        rows = [[str(date(2026, 1, 1) + timedelta(days=i)), 10, 12, 9, 11] for i in range(90)]
        with patch.object(kline, "urlopen", return_value=sina_jsonp(rows)):
            chart = json.loads(self.get("/api/v1/kline?symbol=IF&interval=1d&limit=84"))
        self.assertEqual(chart["interval"], "1d")
        self.assertEqual(len(chart["candles"]), 84)
        self.assertEqual(chart["candles"][0]["t"], "01-07")

    def test_kline_rejects_invalid_parameters(self):
        for query in ["symbol=NVDA", "symbol=NQ&interval=1m", "symbol=NQ&limit=85",
                      "symbol=NQ&limit=0", "symbol=NQ&symbol=IF", "interval=5m"]:
            with self.subTest(query=query):
                with self.assertRaises(HTTPError) as error:
                    self.get("/api/v1/kline?" + query)
                self.assertEqual(error.exception.code, 400)
                error.exception.close()

    def test_status_override_and_clear(self):
        self.assertEqual(self.post("WAIT_INPUT")["status"]["state"], "WAIT_INPUT")
        agent = json.loads(self.get("/api/v1/snapshot"))["ai_status"]["codex"]
        self.assertEqual((agent["state"], agent["title"], agent["source"]),
                         ("WAIT_INPUT", "Integration check", "override"))
        with self.assertRaises(HTTPError) as error:
            self.post("UNKNOWN")
        self.assertEqual(error.exception.code, 400)
        error.exception.close()
        self.assertIsNone(self.post(None)["status"])
        self.assertEqual(json.loads(self.get("/api/v1/snapshot"))["ai_status"]["codex"]["state"], "IDLE")

    def test_antigravity_sqlite_status_and_override(self):
        path = self.folder / "antigravity.db"
        antigravity_database(path, ("Current task", "WAITING", 0, "2026-12-09T00:00:00Z"))
        collect = ai_status.collect_antigravity
        with patch.object(ai_status, "collect_antigravity", side_effect=lambda: collect(path)):
            def status():
                return json.loads(self.get("/api/v1/snapshot"))["ai_status"]["antigravity"]

            auto = status()
            self.assertEqual((auto["state"], auto["source"]), ("WAIT_INPUT", "sqlite"))
            self.post("DONE", "antigravity")
            self.assertEqual(status()["source"], "override")
            self.assertEqual(status()["state"], "DONE")
            self.post(None, "antigravity")
            self.assertEqual(status(), auto)

    def test_usage_missing_files_and_partial_month(self):
        today = date(2026, 12, 8)
        usage = ai_usage.collect(self.folder, today)
        self.assertEqual(usage["today"]["tokens"], 0)
        self.assertEqual(usage["month"]["tokens"], 0)
        self.assertEqual(usage["source"]["codex"]["daily"], "missing")
        (self.folder / "raw_codex_daily.json").write_text(json.dumps({"daily": [
            {"date": today.isoformat(), "totalTokens": 100, "costUSD": 0.25},
        ]}), encoding="utf-8")
        usage = ai_usage.collect(self.folder, today)
        self.assertEqual(usage["today"]["tokens"], 100)
        self.assertEqual(usage["month"]["cost_usd"], 0.25)
        self.assertEqual(usage["source"]["codex"]["monthly"], "daily")
        self.assertEqual(usage["source"]["antigravity"]["daily"], "missing")


class CollectorTests(unittest.TestCase):
    @unittest.skipUnless(sys.platform == "win32", "需要 Windows 简繁转换")
    def test_traditional_song_title(self):
        self.assertEqual(lyrics.normalized("當冬夜漸暖"), lyrics.normalized("当冬夜渐暖"))
        songs = [{"id": 1, "name": "当冬夜渐暖"}]
        self.assertEqual(lyrics.rank_songs(songs, "當冬夜漸暖", "孙燕姿"), [1])

    def test_lyrics_line_limit(self):
        lines = [{"ms": i, "text": "a"} for i in range(170)]
        self.assertEqual(json.loads(lyrics.encode_lyrics("t", "a", lines))["lines"], lines[:160])

    def test_antigravity_latest_read_only_status(self):
        updated = int(datetime(2026, 12, 9, 6, 10, tzinfo=timezone.utc).timestamp())
        cases = [("STATE_RUNNING", 0, "RUNNING"), ("WAITING", 1, "RUNNING"),
                 ("WAITING_FOR_INPUT", 0, "WAIT_INPUT"), ("DONE", 0, "IDLE")]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            default_path = root / ".gemini" / "antigravity" / "conversation_summaries.db"
            with patch.object(Path, "home", return_value=root):
                self.assertEqual(ai_status.collect_antigravity(), ai_status.entry())
                self.assertFalse(default_path.exists())
                default_path.parent.mkdir(parents=True)
                for status, busy, expected in cases:
                    with self.subTest(status=status, busy=busy):
                        antigravity_database(
                            default_path,
                            ("**`Newest\n title`**", status, busy, "2026-12-09T06:10:00.123Z"),
                            ("Older", "RUNNING", 1, "2026-12-09T06:09:00Z"),
                        )
                        self.assertEqual(ai_status.collect_antigravity(),
                                         ai_status.entry(expected, "Newest title", updated, "sqlite"))
                        default_path.unlink()
                default_path.write_bytes(b"not a database")
                self.assertEqual(ai_status.collect_antigravity(), ai_status.entry())

    def test_parse_lrc_skips_empty_timestamp_rows(self):
        lrc = ("[offset:100]\n[00:07.321]First line\n[00:07.321]\n"
               "[00:45.12]\n[00:50.00][00:55.00] \t\n[01:02.40][01:05.4]Second line")
        self.assertEqual(lyrics.parse_lrc(lrc), [
            dict(ms=7421, text="First line"),
            dict(ms=62500, text="Second line"),
            dict(ms=65500, text="Second line"),
        ])

    def test_netease_cloudsearch_posts_form_and_fetches_timed_lyrics(self):
        title, artist = "\u96e8\u5929", "\u5b59\u71d5\u59ff"
        searches = {"result": {"songs": [{"id": 123, "name": title, "ar": [{"name": artist}]}]}}
        song = {"lrc": {"lyric": "[00:07.321]First line\n[01:02.40]Second line"}}
        with patch.object(remote, "urlopen", side_effect=[BytesIO(json.dumps(doc).encode("utf-8"))
                                                          for doc in (searches, song)]) as fetch:
            self.assertEqual(lyrics.fetch_lines(title, artist),
                             [dict(ms=7321, text="First line"), dict(ms=62400, text="Second line")])
        search, lyric = (call.args[0] for call in fetch.call_args_list)
        self.assertEqual(search.full_url, lyrics.BASE_URL + "cloudsearch/pc")
        self.assertEqual(search.get_method(), "POST")
        self.assertEqual(search.get_header("Content-type"), "application/x-www-form-urlencoded")
        self.assertEqual(search.get_header("Referer"), "https://music.163.com/")
        self.assertEqual(parse_qs(search.data.decode("ascii")),
                         {"s": [f"{title} {artist}"], "type": ["1"], "limit": ["5"]})
        self.assertEqual(lyric.get_method(), "GET")
        self.assertEqual(lyric.full_url, lyrics.BASE_URL + "song/lyric?id=123&lv=1&kv=1&tv=-1")

    def test_lrclib_after_empty_netease_lyrics(self):
        songs = {"result": {"songs": [{"id": 1, "name": "晴天"}]}}
        entries = [{"trackName": "晴天", "artistName": "周杰伦", "syncedLyrics": "[00:02]测试"}]
        with patch.object(lyrics, "fetch_json", side_effect=[songs, {}, entries]) as fetch:
            self.assertEqual(lyrics.fetch_lines("晴天", "周杰伦"), [dict(ms=2000, text="测试")])
        self.assertTrue(fetch.call_args.args[0].startswith("https://lrclib.net/api/search?"))

    def test_empty_and_nonempty_lyrics_cache_lifetimes(self):
        cache = lyrics.LyricsCache()
        lines = [dict(ms=1000, text="测试")]
        with patch.object(lyrics, "monotonic") as clock, patch.object(
                lyrics, "fetch_lines", side_effect=[[], lines, []]) as fetch:
            for now, expected, calls in [(0, [], 1), (29, [], 1), (30, lines, 2),
                                         (1829, lines, 2), (1830, [], 3)]:
                clock.return_value = now
                self.assertEqual(json.loads(cache.read("晴天", "周杰伦"))["lines"], expected)
                self.assertEqual(fetch.call_count, calls)

    def test_netease_falls_back_to_legacy_post(self):
        with patch.object(remote, "urlopen", side_effect=[
            TimeoutError, BytesIO(b'{"result":{"songs":[{"id":456}]} }'),
            BytesIO(b'{"lrc":{"lyric":"[00:01.00]Fallback"}}'),
        ]) as fetch:
            self.assertEqual(lyrics.fetch_lines("Title", "Artist"), [dict(ms=1000, text="Fallback")])
        primary, fallback, lyric = (call.args[0] for call in fetch.call_args_list)
        self.assertEqual(fallback.full_url, lyrics.BASE_URL + "search/get")
        self.assertEqual(fallback.get_method(), "POST")
        self.assertEqual(fallback.data, primary.data)
        self.assertEqual(lyric.full_url, lyrics.BASE_URL + "song/lyric?id=456&lv=1&kv=1&tv=-1")

    def test_netease_retries_with_track_from_bluetooth_lyrics_artist(self):
        title, artist = "想你的夜", "关喆"
        live_lyric, combined_artist = "我看着你走远", f"{artist}/{title}"
        empty = {"result": {"songs": []}}
        searches = {"result": {"songs": [{"id": 123, "name": title, "ar": [{"name": artist}]}]}}
        song = {"lrc": {"lyric": f"[00:07.321]{live_lyric}"}}
        with patch.object(remote, "urlopen", side_effect=[BytesIO(json.dumps(doc).encode("utf-8"))
                                                          for doc in (empty, empty, searches, song)]) as fetch:
            response = json.loads(lyrics.LyricsCache().read(live_lyric, combined_artist))
        self.assertEqual(response["lines"], [dict(ms=7321, text=live_lyric)])
        self.assertEqual((response["title"], response["artist"]), (live_lyric, combined_artist))
        primary, legacy, retry, lyric = (call.args[0] for call in fetch.call_args_list)
        self.assertEqual(parse_qs(primary.data.decode("ascii"))["s"], [f"{live_lyric} {combined_artist}"])
        self.assertEqual(legacy.data, primary.data)
        self.assertEqual(retry.full_url, lyrics.BASE_URL + "cloudsearch/pc")
        self.assertEqual(parse_qs(retry.data.decode("ascii"))["s"], [f"{title} {artist}"])
        self.assertEqual(lyric.full_url, lyrics.BASE_URL + "song/lyric?id=123&lv=1&kv=1&tv=-1")

    def test_codex_index_and_clean_sqlite_fallback(self):
        now = int(datetime(2026, 12, 8, 0, 0, tzinfo=timezone.utc).timestamp())
        with tempfile.TemporaryDirectory() as folder:
            db = Path(folder) / "state_5.sqlite"
            with sqlite3.connect(db) as connection:
                connection.execute("CREATE TABLE threads (title TEXT, updated_at INTEGER)")
                connection.execute("INSERT INTO threads VALUES (?, ?)", ("## **SQLite\n title**", now))
            connection.close()
            index = db.with_name("session_index.jsonl")
            rows = [
                dict(thread_name="**`Indexed\n title`**", updated_at="2026-12-08T00:00:00Z"),
                dict(thread_name="Older", updated_at="2026-12-07T23:00:00Z"),
            ]
            index.write_text("\n".join(map(json.dumps, rows)) + "\nbroken", encoding="utf-8")
            actual = ai_status.collect_codex(db, True, now)
            self.assertEqual((actual["title"], actual["source"], actual["state"]),
                             ("Indexed title", "index", "RUNNING"))
            index.unlink()
            self.assertEqual(ai_status.collect_codex(db, True, now)["title"], "SQLite title")
        self.assertLessEqual(len(ai_status.clean_title("# " + "\u4e2d" * 80).encode("utf-8")), 120)

    def test_ccusage_live_refresh_and_export_fallback(self):
        today = date(2026, 12, 8)
        caches = ai_usage.usage_cache("ccusage.exe")
        daily = caches["codex", "daily"]
        self.assertEqual(daily._ttl, 60)
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            (directory / "raw_codex_daily.json").write_text(
                '{"daily":[{"date":"2026-12-08","totalTokens":3}]}', encoding="utf-8")
            with patch("collectors.ai_usage.subprocess.run") as run:
                run.return_value.stdout = b'{"daily":[{"date":"2026-12-08","totalTokens":42}]}'
                for cache in caches.values():
                    cache._refresh()
                self.assertEqual(ai_usage.collect(directory, today, caches)["today"]["tokens"], 84)
                commands = [call.args[0] for call in run.call_args_list]
                self.assertEqual(commands, [
                    ["ccusage.exe", agent, period, "--json", "-z", "Asia/Shanghai"] +
                    (["--speed", "auto"] if agent == "codex" else [])
                    for agent in ("codex", "antigravity") for period in ("daily", "monthly")
                ])
                run.side_effect = subprocess.TimeoutExpired("ccusage.exe", 45)
                daily._refresh()
                caches["antigravity", "daily"]._refresh()
                self.assertEqual(ai_usage.collect(directory, today, caches)["today"]["tokens"], 3)

    def test_windows_pc_counters(self):
        class FakeAPI:
            count = 0

            def GetSystemTimes(self, idle, kernel, user):
                self.count += 1
                for ptr, ticks in [(idle, 125), (kernel, 150), (user, 50)]:
                    ptr._obj.dwLowDateTime = ticks * self.count
                return 1

            def GlobalMemoryStatusEx(self, status):
                status._obj.total_phys = 32 * pc_stats.GB
                status._obj.avail_phys = 12 * pc_stats.GB
                return 1

            def GetTickCount64(self):
                return 3_660_999

        pc = pc_stats.PCStats()
        pc._api = FakeAPI()
        with patch.object(pc_stats.time, "monotonic", side_effect=[1, 1.5, 2]), \
                patch.object(pc_stats.shutil, "disk_usage",
                             return_value=pc_stats.shutil._ntuple_diskusage(
                                 100 * pc_stats.GB, 25 * pc_stats.GB, 75 * pc_stats.GB)) as disk:
            first = pc.read()
            self.assertIsNone(first["cpu_pct"])
            self.assertEqual(pc.read(), first)
            self.assertEqual(pc.read(), dict(cpu_pct=37.5, mem_pct=62.5, mem_used_gb=20.0,
                                            mem_total_gb=32.0, disk_pct=25.0, disk_free_gb=75.0,
                                            uptime_min=61))
            self.assertEqual(disk.call_count, 2)
