import json
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
from urllib.error import HTTPError
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import probe


class ProbeTests(unittest.TestCase):
    def test_parsers(self):
        self.assertEqual(probe.parse_proc_stat("cpu  2 0 1 5 2 0 0 0 2 0\ncpu0 1"), (3, 10))
        fallback = "MemTotal: 1048576 kB\nMemFree: 100 kB\nBuffers: 20 kB\nCached: 30 kB"
        self.assertEqual(probe.parse_meminfo(fallback)["mem_used_gb"], 1.0)
        self.assertEqual(probe.parse_meminfo(fallback + "\nMemAvailable: 524288 kB")["mem_pct"], 50)
        self.assertEqual(probe.parse_uptime("123.45 312.45"), 2)

    def test_sample_and_services(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stat = root / "stat"
            stat.write_text("cpu 2 0 0 8")
            (root / "uptime").write_text("180.0 500")
            (root / "meminfo").write_text("MemTotal: 1048576 kB\nMemAvailable: 524288 kB")
            (root / "123").mkdir()
            (root / "123/cmdline").write_bytes(b"hermes\0gateway")
            disk = SimpleNamespace(f_blocks=100, f_bfree=40, f_bavail=30, f_frsize=2**30)
            with patch.object(probe, "PROC", root), patch.object(probe.time, "sleep",
                    side_effect=lambda _: stat.write_text("cpu 3 0 0 11")), patch.object(
                    probe.os, "statvfs", create=True, return_value=disk), patch.object(
                    probe.os, "getloadavg", create=True, return_value=(0.24, 0, 0)), patch.dict(
                    probe.os.environ, HUD_PROBE_SERVICES="H=proc:hermes gateway,C=caddy"), patch.object(
                    probe.subprocess, "run", side_effect=FileNotFoundError):
                sample = probe.Probe().metrics()
                self.assertEqual(sample["cpu_pct"], 25)
                self.assertEqual((sample["disk_pct"], sample["disk_free_gb"]), (60, 30))
                self.assertFalse(sample["all_ok"])
                self.assertEqual(sample["summary"], "异常: C")

    def test_url_status(self):
        for status in (404, 503):
            with patch.object(probe, "urlopen", side_effect=HTTPError("http://x", status, "", {}, None)):
                self.assertEqual(probe.service_ok("url:http://x"), status < 500)

    def test_http(self):
        with probe.make_server("127.0.0.1", 0, "secret") as server, patch.object(
                probe.Probe, "metrics", return_value={"cpu_pct": 12.3}):
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            base = "http://127.0.0.1:" + str(server.server_port)
            try:
                with urlopen(base + "/healthz") as response:
                    self.assertEqual(json.load(response), {"ok": True})
                for path in ("/", "/metrics"):
                    with self.assertRaises(HTTPError) as failure:
                        urlopen(base + path)
                    with failure.exception as response:
                        self.assertEqual(response.code, 401)
                        self.assertEqual(json.load(response), {"error": "unauthorized"})
                    request = Request(base + path, headers={"Authorization": "Bearer secret"})
                    with urlopen(request) as response:
                        self.assertEqual(json.load(response), {"cpu_pct": 12.3})
            finally:
                server.shutdown()
                thread.join()
