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
    def setUp(self):
        self.rpc = self.enter_rpc_patch()

    def enter_rpc_patch(self):
        rpc = patch.object(quota, "collect_codex_quota_rpc", return_value=None)
        self.addCleanup(rpc.stop)
        return rpc.start()

    def test_rpc_precedes_session_scan(self):
        self.rpc.return_value = quota_windows(week_pct=0)
        with patch.object(Path, "rglob") as scan:
            self.assertEqual(quota.collect_codex_quota(Path(".")), quota_windows(week_pct=0))
            scan.assert_not_called()

    def test_camel_case_weekly_primary(self):
        self.assertEqual(quota.parse_codex_quota({
            "primary": {"windowDurationMins": 10080, "usedPercent": 0, "resetsAt": 1797501675},
            "secondary": None,
        }), quota_windows(week_pct=100, week_reset_at=1797501675))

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

    def test_falls_back_when_newest_rollout_has_no_rate_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            sessions = Path(directory)
            older = sessions / "rollout-a.jsonl"
            previous = sessions / "rollout-b.jsonl"
            newest = sessions / "rollout-c.jsonl"
            older.write_text(codex_event(primary={"window_minutes": 10080, "used_percent": 8}),
                             encoding="utf-8")
            previous.write_text(codex_event(primary={"window_minutes": 300, "used_percent": 100}),
                                encoding="utf-8")
            newest.write_text(json.dumps({"payload": {"text": "new conversation"}}) + "\n",
                              encoding="utf-8")
            os.utime(older, ns=(1000000000000, 1000000000000))
            os.utime(previous, ns=(1000000000100, 1000000000100))
            os.utime(newest, ns=(1000000000200, 1000000000200))

            self.assertEqual(quota.collect_codex_quota(sessions), quota_windows(h5_pct=0))

    def test_background_refresh_keeps_last_result_when_empty_or_unreadable(self):
        with (tempfile.TemporaryDirectory() as directory,
              patch.object(Path, "home", return_value=Path(directory)),
              patch("collectors.remote.threading.Thread") as worker,
              patch("collectors.remote.time.monotonic", return_value=10) as now):
            sessions = Path(directory) / ".codex" / "sessions"
            sessions.mkdir(parents=True)
            self.assertIsNone(quota.collect_codex_quota(sessions))
            rollout = sessions / "rollout.jsonl"
            rollout.write_text(codex_event(primary={"window_minutes": 300, "used_percent": 12}),
                               encoding="utf-8")
            cache = quota.quota_cache()["codex"]
            self.assertIsNone(cache.read()["h5_pct"])
            worker.call_args.kwargs["target"]()
            last = {**quota_windows(h5_pct=88), "stale": False}
            self.assertEqual(cache.read(), last)

            rollout.write_text(codex_event(primary={"window_minutes": 300, "resets_at": 1797166800}),
                               encoding="utf-8")
            self.assertIsNone(quota.collect_codex_quota(sessions))
            now.return_value = 29
            self.assertEqual(cache.read(), last)
            self.assertEqual(worker.call_count, 1)
            now.return_value = 30
            self.assertEqual(cache.read(), last)
            self.assertEqual(worker.call_count, 2)
            worker.call_args.kwargs["target"]()
            stale = {**last, "stale": True}
            self.assertEqual(cache.read(), stale)

            with patch.object(Path, "open", side_effect=OSError("unreadable session")):
                self.assertIsNone(quota.collect_codex_quota(sessions))
                now.return_value = 50
                self.assertEqual(cache.read(), stale)
                self.assertEqual(worker.call_count, 3)
                worker.call_args.kwargs["target"]()
                self.assertEqual(cache.read(), stale)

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
            self.assertEqual(quota.snapshot_windows(windows), dict(
                h5_pct=100, week_pct=92, h5_reset="", week_reset="4d12h",
            ))
            clock.return_value = now + 406801
            self.assertEqual(quota.snapshot_windows(windows), dict(
                h5_pct=100, week_pct=100, h5_reset="", week_reset="",
            ))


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
                self.assertEqual(run.call_args.kwargs["timeout"], 25)
                self.assertEqual(run.call_args.kwargs["creationflags"],
                                 getattr(subprocess, "CREATE_NO_WINDOW", 0))
                which.assert_not_called()
                installed.unlink()
                which.return_value = "agy"
                run.side_effect = subprocess.TimeoutExpired("agy", 25)
                self.assertIsNone(quota.collect_antigravity_quota())
                self.assertEqual(run.call_count, 3)
                which.assert_called_once_with("agy")

    def test_prefixed_stdout_and_retry(self):
        document = json.dumps(agy_document(agy_group("Gemini Models", weekly=0.61)))
        success = Mock(stdout="warning {invalid}\n" + document)
        for failure in (subprocess.CalledProcessError(1, "agy"), Mock(stdout="{}"),
                        Mock(stdout="invalid"), OSError("unavailable")):
            with (self.subTest(failure=failure),
                  patch.object(quota, "_antigravity_cli", return_value="agy"),
                  patch.object(quota.subprocess, "run", side_effect=[failure, success]) as run,
                  patch.object(quota.time, "sleep") as sleep):
                self.assertEqual(quota.collect_antigravity_quota(), quota_windows(week_pct=61))
                self.assertEqual(run.call_count, 2)
                sleep.assert_called_once()

    def test_background_refresh_keeps_last_result_after_failure(self):
        last = {"h5_pct": None, "week_pct": 61}
        with (patch.object(quota, "collect_antigravity_quota", side_effect=(last, quota_windows(h5_pct=0), None)) as fetch,
              patch("collectors.remote.threading.Thread") as worker,
              patch("collectors.remote.time.monotonic", return_value=10) as now):
            cache = quota.quota_cache()["antigravity"]
            self.assertIsNone(cache.read()["week_pct"])
            fetch.assert_not_called()
            worker.call_args.kwargs["target"]()
            self.assertEqual(cache.read()["week_pct"], 61)
            now.return_value = 29
            cache.read()
            self.assertEqual(worker.call_count, 1)
            now.return_value = 30
            self.assertEqual(cache.read()["week_pct"], 61)
            self.assertEqual(worker.call_count, 2)
            worker.call_args.kwargs["target"]()
            self.assertEqual(cache.read()["week_pct"], 61)
            self.assertEqual(cache.read()["h5_pct"], 0)
            now.return_value = 50
            cache.read()
            worker.call_args.kwargs["target"]()
            self.assertEqual(cache.read(), {**quota_windows(h5_pct=0, week_pct=61), "stale": True})


class UsageQuotaTests(unittest.TestCase):
    def test_persist_and_restore_windows(self):
        with (tempfile.TemporaryDirectory() as directory,
              patch("collectors.remote.threading.Thread") as worker,
              patch.object(quota, "collect_codex_quota", return_value=quota_windows(7, 21, 1000)),
              patch.object(quota, "collect_antigravity_quota", return_value=quota_windows(9, 42, 1000)),
              patch.object(quota.time, "time", return_value=1001)):
            path = Path(directory) / "nested" / "quota.json"
            for cache in quota.quota_cache(cache_file=path).values():
                cache.read()
                worker.call_args.kwargs["target"]()
            restored = quota.quota_cache(cache_file=path)
            for agent, short, week in (("codex", 7, 21), ("antigravity", 9, 42)):
                windows = restored[agent].read()
                self.assertEqual(windows["h5_pct"], short)
                self.assertEqual(windows["week_pct"], week)
                self.assertEqual(quota.snapshot_windows(windows)["h5_pct"], 100)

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
