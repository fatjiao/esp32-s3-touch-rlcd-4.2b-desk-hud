import io
import json
import sys
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch
from urllib.request import urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from collectors import server_monitor
from server import Bridge, encode_json, make_server

SAMPLE = dict(cpu_pct=12, mem_pct=50, disk_pct=60, mem_used_gb=1, mem_total_gb=2,
              disk_free_gb=4, load_1m=0.24, uptime_min=10, summary="异常: Caddy", all_ok=False)


class MonitorTests(unittest.TestCase):
    def test_disabled(self):
        with patch.object(server_monitor, "fetch_json") as fetch:
            self.assertEqual(server_monitor.server_cache("").read(), {"valid": False, "stale": True})
            fetch.assert_not_called()

    def test_cache_and_payload(self):
        cache = server_monitor.server_cache("https://probe.example/metrics", "secret")
        with patch("collectors.remote.urlopen", return_value=io.BytesIO(json.dumps(SAMPLE).encode())) as get:
            cache._refresh()
            request = get.call_args.args[0]
            self.assertEqual(request.get_header("Authorization"), "Bearer secret")
            self.assertEqual(request.get_header("User-agent"), "DeskHUD/1.0")
            self.assertEqual(get.call_args.kwargs["timeout"], 4)
        self.assertEqual(cache.read(), dict(SAMPLE, stale=False, valid=True))
        bridge = Mock(server=cache)
        bridge._status.return_value = {"codex": {"title": "监" * 80}}
        bridge.pc.read.return_value = {"cpu_pct": 15}
        bridge._usage.return_value = {}
        payload = Bridge.ble_payload(bridge)
        self.assertEqual(payload["server"], cache.read())
        self.assertLess(len(encode_json(payload)), 1800)
        with patch.object(server_monitor, "fetch_json", side_effect=OSError):
            cache._refresh()
        self.assertEqual(cache.read(), dict(SAMPLE, stale=True, valid=True))

    def test_configured_http_snapshot(self):
        config = dict(host="127.0.0.1", port=0, server_url="https://probe.example/metrics")
        reading = dict(SAMPLE, valid=True, stale=False)
        with patch("server.Bridge") as bridge:
            bridge.return_value.snapshot.return_value = dict(server=reading)
            with make_server(config) as httpd:
                thread = threading.Thread(target=httpd.serve_forever)
                thread.start()
                try:
                    with urlopen(f"http://127.0.0.1:{httpd.server_port}/api/v1/snapshot") as response:
                        self.assertEqual(json.load(response)["server"], reading)
                finally:
                    httpd.shutdown()
                    thread.join()

    def test_invalid_fields(self):
        for field, invalid in (("cpu_pct", 101), ("disk_pct", -1), ("load_1m", float("nan")),
                               ("uptime_min", 1.5), ("summary", None), ("all_ok", 1)):
            cache = server_monitor.server_cache("https://probe.example")
            with patch.object(server_monitor, "fetch_json", return_value={**SAMPLE, field: invalid}):
                cache._refresh()
            self.assertFalse(cache.read()["valid"])
