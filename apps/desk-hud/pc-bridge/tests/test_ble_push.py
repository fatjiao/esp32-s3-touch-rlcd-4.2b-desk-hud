import json
import sys
import threading
import unittest
from pathlib import Path
from unittest.mock import patch
from urllib.request import urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import server
from collectors import ai_usage
from datetime import date
from ble_push import chunk_payload


class BleTests(unittest.TestCase):
    def test_frames(self):
        self.assertEqual(chunk_payload(b"x", seq=257), [bytes((1, 3, 1, 0)) + b"x"])
        payload = bytes(range(251)) * 2
        frames = chunk_payload(payload)
        self.assertEqual([frame[:4] for frame in frames],
                         [bytes((1, flags, 0, i)) for i, flags in enumerate((1, 0, 2))])
        self.assertEqual(b"".join(frame[4:] for frame in frames), payload)

    def test_invalid(self):
        for payload, size in ((b"", 1), (b"x", 0), (bytes(257), 1)):
            with self.assertRaises(ValueError):
                chunk_payload(payload, size)

    def test_pc_snapshot(self):
        config = server.load_config(Path("missing-config.json"))
        config.update(host="127.0.0.1", port=0)
        with server.make_server(config) as http, patch.object(
            http.bridge, "_status", return_value={"codex": {"title": "测" * 2000}}
        ), patch.object(http.bridge, "_usage", return_value=ai_usage.collect(Path("missing-usage"), date.today())), patch.object(
            http.bridge.pc, "read", return_value={"uptime_min": 10}
        ):
            data = http.bridge.ble_payload()
            self.assertLess(len(server.encode_json(data)), 1800)
            thread = threading.Thread(target=http.handle_request, daemon=True)
            thread.start()
            with urlopen(f"http://127.0.0.1:{http.server_port}/api/v1/pc-snapshot", timeout=3) as response:
                self.assertEqual(response.status, 200)
                self.assertEqual(json.load(response)["pc"], data["pc"])
            thread.join(3)
