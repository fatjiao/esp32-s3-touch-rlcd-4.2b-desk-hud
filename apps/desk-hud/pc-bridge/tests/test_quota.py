import json
import os
import subprocess
import sys
import tempfile
import unittest
from datetime import date, datetime, timezone
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from collectors import ai_usage, quota


def codex_event(**windows):
    return json.dumps({"payload": {"rate_limits": windows}}) + "\n"


def agy_document(*groups):
    return {"command": {"data": {"groups": list(groups)}}}


def agy_group(name, **windows):
    return {"name": name, "buckets": [
        {"window": window, "remaining_fraction": remaining}
        for window, remaining in windows.items()
    ]}


def quota_windows(h5_pct=None, week_pct=None, h5_reset_at=None, week_reset_at=None):
    return dict(h5_pct=h5_pct, week_pct=week_pct, h5_reset_at=h5_reset_at, week_reset_at=week_reset_at)


class CodexQuotaTests(unittest.TestCase):
    def test_latest_rate_limits_in_most_recent_rollout(self):
        with tempfile.TemporaryDirectory() as directory:
            sessions = Path(directory)
            nested = sessions / "2026" / "12" / "09"
            nested.mkdir(parents=True)
            older = sessions / "rollout-z.jsonl"
            newer = nested / "rollout-a.jsonl"
            older.write_text(codex_event(primary={"window_minutes": 300, "used_percent": 1}),
                             encoding="utf-8")
            newer.write_text(
                codex_event(primary={"window_minutes": 300, "used_percent": 12}) +
                codex_event(primary={"window_minutes": 10080, "used_percent": 8, "resets_at": 1797166800},
                            secondary=None) +
                json.dumps({"payload": {"text": "x" * 70000}}) + "\n" +
                '{"payload":{"rate_limits":',
                encoding="utf-8",
            )
            os.utime(older, (1000, 1000))
            os.utime(newer, (1010, 1010))
            self.assertEqual(quota.collect_codex_quota(sessions),
                             quota_windows(week_pct=92, week_reset_at=1797166800))

    def test_window_duration_rounding_and_clamping(self):
        self.assertEqual(quota.parse_codex_quota({
            "primary": {"window_minutes": 10080, "used_percent": 120},
            "secondary": {"window_minutes": 300, "used_percent": 12.5},
        }), quota_windows(h5_pct=88, week_pct=0))
        self.assertEqual(quota.parse_codex_quota({
            "primary": {"window_minutes": 300, "used_percent": -20},
            "secondary": {"window_minutes": 10080, "used_percent": float("nan")},
        }), quota_windows(h5_pct=100))

    def test_unix_reset_countdowns(self):
        now = 1796774400
        windows = quota.parse_codex_quota({
            "primary": {"window_minutes": 300, "used_percent": 13, "resets_at": now + 16200},
            "secondary": {"window_minutes": 10080, "used_percent": 8, "resets_at": now + 406800},
        })
        with patch.object(quota.time, "time", return_value=now) as clock:
            self.assertEqual(quota.snapshot_windows(windows), dict(
                h5_pct=87, week_pct=92, h5_reset="4h30m", week_reset="4d17h",
            ))
            clock.return_value += 16200
            self.assertEqual(quota.snapshot_windows(windows)["h5_reset"], "0m")


class AntigravityQuotaTests(unittest.TestCase):
    def test_gemini_group_is_preferred_and_first_group_is_fallback(self):
        other = agy_group("Other Models", weekly=0, **{"5h": 0.1})
        gemini = agy_group("Gemini Models", weekly=0.61, **{"5h": 0.87})
        self.assertEqual(quota.parse_antigravity_quota(agy_document(other, gemini)),
                         quota_windows(h5_pct=87, week_pct=61))
        self.assertEqual(quota.parse_antigravity_quota(agy_document(other)),
                         quota_windows(h5_pct=10, week_pct=0))
        self.assertEqual(quota.parse_antigravity_quota(agy_document()),
                         quota_windows())

    def test_iso_reset_countdown_and_invalid_time(self):
        group = agy_group("Gemini Models", weekly=0.61, **{"5h": 0.87})
        group["buckets"][0]["reset_time"] = "unavailable"
        group["buckets"][1]["reset_time"] = "2026-12-09T04:30:00.000Z"
        windows = quota.parse_antigravity_quota(agy_document(group))
        now = datetime(2026, 12, 9, tzinfo=timezone.utc).timestamp()
        with patch.object(quota.time, "time", return_value=now):
            self.assertEqual(quota.snapshot_windows(windows), dict(
                h5_pct=87, week_pct=61, h5_reset="4h30m", week_reset="",
            ))

    def test_local_cli_priority_options_and_timeout(self):
        with tempfile.TemporaryDirectory() as directory:
            installed = Path(directory) / "agy" / "bin" / "agy.exe"
            installed.parent.mkdir(parents=True)
            installed.touch()
            with (patch.dict(os.environ, {"LOCALAPPDATA": directory}),
                  patch.object(quota.shutil, "which") as which,
                  patch.object(quota.subprocess, "run") as run):
                run.return_value.stdout = json.dumps(agy_document(
                    agy_group("Gemini Models", weekly=0.613, **{"5h": 1.05})
                ))
                self.assertEqual(quota.collect_antigravity_quota(), quota_windows(h5_pct=100, week_pct=61))
                self.assertEqual(run.call_args.args[0], [str(installed), "usage", "--json"])
                self.assertEqual(run.call_args.kwargs["timeout"], 15)
                self.assertEqual(run.call_args.kwargs["creationflags"],
                                 getattr(subprocess, "CREATE_NO_WINDOW", 0))
                which.assert_not_called()
                installed.unlink()
                which.return_value = "agy"
                run.side_effect = subprocess.TimeoutExpired("agy", 15)
                self.assertIsNone(quota.collect_antigravity_quota())
                which.assert_called_once_with("agy")

    def test_background_refresh_keeps_last_result_after_failure(self):
        last = {"h5_pct": None, "week_pct": 61}
        with (patch.object(quota, "collect_antigravity_quota", side_effect=(last, None)) as fetch,
              patch("collectors.remote.threading.Thread") as worker,
              patch("collectors.remote.time.monotonic", return_value=10) as now):
            cache = quota.quota_cache()["antigravity"]
            self.assertIsNone(cache.read()["week_pct"])
            fetch.assert_not_called()
            worker.call_args.kwargs["target"]()
            self.assertEqual(cache.read()["week_pct"], 61)
            now.return_value = 69
            cache.read()
            self.assertEqual(worker.call_count, 1)
            now.return_value = 70
            self.assertEqual(cache.read()["week_pct"], 61)
            self.assertEqual(worker.call_count, 2)
            worker.call_args.kwargs["target"]()
            self.assertEqual(cache.read()["week_pct"], 61)
            self.assertTrue(cache.read()["stale"])


class UsageQuotaTests(unittest.TestCase):
    def test_usage_quota_schema_preserves_null_and_zero(self):
        now = 1796774400
        cached = {
            "codex": quota_windows(week_pct=92, week_reset_at=now + 406800),
            "antigravity": quota_windows(h5_pct=0, week_pct=61, h5_reset_at=now + 16200),
        }
        expected = {
            "codex": {"h5_pct": None, "week_pct": 92, "h5_reset": "", "week_reset": "4d17h"},
            "antigravity": {"h5_pct": 0, "week_pct": 61, "h5_reset": "4h30m", "week_reset": ""},
        }
        quotas = {
            agent: Mock(**{"read.return_value": {**windows, "stale": False}})
            for agent, windows in cached.items()
        }
        with tempfile.TemporaryDirectory() as directory, patch.object(quota.time, "time", return_value=now):
            usage = ai_usage.collect(Path(directory), date(2026, 12, 9), quota_live=quotas)
        self.assertEqual(usage["quota"], expected)
        self.assertEqual(len(usage["week"]), 7)
