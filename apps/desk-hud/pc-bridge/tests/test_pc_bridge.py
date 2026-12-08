import json
import sys
import tempfile
import threading
import unittest
from datetime import date, datetime, timezone
from io import BytesIO
from pathlib import Path
from unittest.mock import patch
from urllib.error import HTTPError
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import server
from collectors import ai_usage, market


def sina_fields(symbol, price):
    if symbol in ("IF", "IM"):
        fields = [""] * 38
        fields[:4] = ["100", "115", "95", str(price)]
        fields[13:15] = ["90", "100"]
        fields[36:38] = ["2026-12-08", "14:05:06"]
    else:
        fields = [""] * 14
        fields[0] = str(price)
        fields[4:8] = ["115", "95", "14:05:06", "100"]
        fields[12:14] = ["2026-12-08", "期货"]
    return fields


class SinaTests(unittest.TestCase):
    def test_hf_quote(self):
        result = market.parse_sina_quote("NQ", sina_fields("NQ", 110), market.placeholder("NQ"))
        self.assertEqual(result["price"], 110)
        self.assertEqual(result["change_pct"], 10)
        self.assertEqual(result["points"], [100, 95, 115, 110])
        self.assertEqual(result["updated_at"],
                         int(datetime(2026, 12, 8, 6, 5, 6, tzinfo=timezone.utc).timestamp()))

    def test_nf_quote_uses_previous_close_when_settlement_is_zero(self):
        fields = sina_fields("IF", 99)
        fields[14] = "0"
        result = market.parse_sina_quote("IF", fields, market.placeholder("IF"))
        self.assertEqual(result["price"], 99)
        self.assertEqual(result["change_pct"], 10)
        self.assertEqual(result["points"], [90, 95, 115, 99])
        self.assertEqual(result["updated_at"],
                         int(datetime(2026, 12, 8, 6, 5, 6, tzinfo=timezone.utc).timestamp()))


class BridgeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)
        config = server.load_config(self.folder / "absent.json")
        config.update(host="127.0.0.1", port=0, watchlist=["NVDA"],
                      ccusage_out_dir=str(self.folder),
                      codex_state_db=str(self.folder / "absent.sqlite"))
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

    def post(self, state):
        body = json.dumps({"agent": "codex", "state": state, "title": "Integration check"})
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
            "clock", "weather", "indoor", "device", "bridge_online", "ai_status", "ai_usage", "market",
        })
        self.assertRegex(snapshot["clock"]["time"], r"^\d{2}:\d{2}:\d{2}$")
        self.assertEqual(set(snapshot["ai_status"]), {"codex", "antigravity"})
        self.assertEqual(len(snapshot["ai_usage"]["week"]), 7)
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
                payload = "\n".join(
                    'var hq_str_' + market.SINA_SYMBOLS[s] + '="' +
                    ",".join(sina_fields(s, 101234.25 + i / 4)) + '";' for s in expected)
                fetch.return_value = BytesIO(payload.encode("gbk"))
                cache._refresh()
            fetch.return_value = BytesIO(payload.encode("gbk"))
            cache._refresh()
            self.assertEqual(fetch.call_count, 21)
            request = fetch.call_args.args[0]
            self.assertEqual(request.full_url, "https://hq.sinajs.cn/list="
                             "hf_NQ,hf_ES,hf_BTC,hf_GC,hf_HSI,nf_IF0,nf_IM0")
            self.assertEqual(request.get_header("Referer"), "https://finance.sina.com.cn")
            body = self.get("/api/v1/snapshot")
            self.assertLess(len(body), 4096)
            print(f"\n7 futures with full rolling history: {len(body)} bytes", flush=True)
            rows = json.loads(body)["market"]
            self.assertEqual([q["symbol"] for q in rows], expected)
            for q in rows:
                self.assertEqual(q["source"], "sina")
                self.assertFalse(q["stale"])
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
