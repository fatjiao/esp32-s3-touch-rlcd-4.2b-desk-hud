import json
import sys
import tempfile
import threading
import unittest
from datetime import date
from pathlib import Path
from unittest.mock import patch
from urllib.error import HTTPError
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import server
from collectors import ai_usage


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
        self.httpd = server.make_server(config)
        thread = threading.Thread(target=self.httpd.serve_forever)
        thread.start()
        self.addCleanup(self.httpd.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.httpd.shutdown)
        self.base = f"http://127.0.0.1:{self.httpd.server_port}"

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
