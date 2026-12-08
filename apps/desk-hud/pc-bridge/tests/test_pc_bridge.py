import json
import sqlite3
import subprocess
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
from collectors import ai_status, ai_usage, market, pc_stats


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
            "clock", "weather", "indoor", "device", "bridge_online", "ai_status", "ai_usage", "market", "pc",
        })
        self.assertRegex(snapshot["clock"]["time"], r"^\d{2}:\d{2}:\d{2}$")
        self.assertEqual(set(snapshot["pc"]), set(pc_stats.FIELDS))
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
            pc = dict(cpu_pct=42.3, mem_pct=68.2, mem_used_gb=21.8, mem_total_gb=32.0,
                      disk_pct=85.6, disk_free_gb=146.0, uptime_min=123456)
            with patch.object(pc_stats.PCStats, "read", return_value=pc):
                body = self.get("/api/v1/snapshot")
            self.assertEqual(json.loads(body)["pc"], pc)
            self.assertLess(len(body), 4096)
            print(f"\n7 futures with full rolling history + PC stats: {len(body)} bytes", flush=True)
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


class CollectorTests(unittest.TestCase):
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
