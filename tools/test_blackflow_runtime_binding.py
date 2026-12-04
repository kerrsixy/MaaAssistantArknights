"""Regression checks for device routing, account isolation, and startup rejection."""

import contextlib
import io
import json
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import cv2
import numpy as np

import blackflow_auto_rounds as rounds
import blackflow_live_run as live
import blackflow_pick as pick
import blackflow_state_check as state
from test_blackflow_terminal_batch import terminal_outcome


class RuntimeBindingTests(unittest.TestCase):
    def test_connection_extras_uses_the_void_c_api_contract(self):
        driver = object.__new__(live.LiveDriver)
        driver._lib = Mock()
        driver._declare_functions()
        self.assertIsNone(driver._lib.AsstSetConnectionExtras.restype)

    def test_void_connection_extras_does_not_abort_official_device_binding(self):
        driver = object.__new__(live.LiveDriver)
        driver._handle = object()
        driver._lib = Mock()
        driver._lib.AsstSetConnectionExtras.return_value = None
        driver._lib.AsstSetInstanceOption.return_value = True
        driver._lib.AsstConnect.return_value = True
        self.assertTrue(driver.connect("Official", "127.0.0.1:16416", mumu_extras=True))
        name, raw = driver._lib.AsstSetConnectionExtras.call_args.args
        self.assertEqual(name, live.ADB_CONFIG.encode("utf-8"))
        extras = json.loads(raw)
        self.assertEqual(extras["client_type"], "Official")
        self.assertNotIn("index", extras)
        driver._lib.AsstConnect.assert_called_once_with(
            driver._handle,
            live.ADB_PATH.encode("utf-8"),
            b"127.0.0.1:16416",
            live.ADB_CONFIG.encode("utf-8"),
        )

    def test_failed_touch_mode_still_stops_after_void_extras(self):
        driver = object.__new__(live.LiveDriver)
        driver._handle = object()
        driver._lib = Mock()
        driver._lib.AsstSetConnectionExtras.return_value = None
        driver._lib.AsstSetInstanceOption.return_value = False
        with self.assertRaisesRegex(RuntimeError, "touch mode unavailable"):
            driver.connect("Official", "127.0.0.1:16416", mumu_extras=True)
        driver._lib.AsstConnect.assert_not_called()

    def test_requested_live_stop_exits_wait_without_destroying_driver(self):
        driver = object.__new__(live.LiveDriver)
        driver.out_dir = self.root
        driver._callback_bytes = 0
        driver._budget_exceeded = False
        driver._done = threading.Event()
        driver.running = Mock(return_value=True)
        driver.stop = Mock(return_value=True)
        (self.root / "stop.request").touch()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertFalse(driver.wait(60))
        driver.stop.assert_called_once()
        self.assertFalse(driver._done.is_set())

    def test_squad_selection_is_not_overridden_by_fixed_candidates(self):
        tasks = json.loads(
            (live.REPO_ROOT / "resource/tasks/Roguelike/BlackFlow.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual(
            tasks["BlackFlow@Roguelike@Squad-EnterPoint"]["next"],
            ["BlackFlow@Roguelike@SquadConfirm"],
        )
        self.assertEqual(
            tasks["BlackFlow@Roguelike@SquadConfirm"]["next"],
            ["BlackFlow@Roguelike@SquadConfirmLeave#next"],
        )
        self.assertIn(
            "BlackFlow@Roguelike@LastReward-EnterPoint",
            tasks["BlackFlow@Roguelike@SquadConfirmLeave"]["next"],
        )

    def test_profile_recovery_handles_the_remembered_card_tab(self):
        tasks = json.loads(
            (live.REPO_ROOT / "resource/tasks/Roguelike/BlackFlow.json").read_text(
                encoding="utf-8"
            )
        )
        identity = "BlackFlowAccountIdentity@"
        self.assertEqual(
            tasks[identity + "OpenSelfProfile"]["next"],
            [identity + "SelfProfilePage", identity + "SelectSelfProfile"],
        )
        back = tasks[identity + "ReturnFromSelfProfile"]
        guard = tasks[back["requiredPage"]]
        self.assertEqual(guard["action"], "DoNothing")
        self.assertFalse(guard.get("requiredPage") or guard.get("excludedPages"))
        self.assertEqual(
            tasks["BlackFlow@Roguelike@AccountProfileReturn"]["template"],
            back["template"],
        )

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.accounts = patch.object(pick, "ACCOUNT_DIR", str(self.root))
        self.accounts.start()
        self.addCleanup(self.temp.cleanup)
        self.addCleanup(self.accounts.stop)

    def roster(self, filename, uid, package="com.hypergryph.arknights"):
        (self.root / filename).write_text(
            json.dumps(
                {
                    "account": {"uid": uid},
                    "package": package,
                    "operators": {"test": {"level": 90}},
                }
            ),
            encoding="utf-8",
        )

    def test_identity_uses_content_even_with_legacy_filename(self):
        self.roster("bilibili_90000002.json", "90000002")
        self.assertEqual(
            pick.load_account("90000002", "Official")[0]["account"]["uid"], "90000002"
        )
        with self.assertRaises(SystemExit):
            pick.load_account("90000002", "Bilibili")

    def test_uid_must_match_exactly(self):
        self.roster("123.json", "123")
        with self.assertRaises(SystemExit):
            pick.load_account("12", "Official")

    def test_unbound_snapshot_is_not_an_account(self):
        self.roster("123.json", "")
        with self.assertRaises(SystemExit):
            pick.load_account("123", "Official")

    def test_multiple_accounts_require_selection(self):
        self.roster("1.json", "1")
        self.roster("2.json", "2")
        with self.assertRaises(SystemExit):
            pick.load_account(client="Official")

    def test_module_database_is_not_a_roster(self):
        (self.root / "modules_1.json").write_text(
            json.dumps({"account": {"uid": "1"}}), encoding="utf-8"
        )
        with self.assertRaises(SystemExit):
            pick.load_account("1", "Official")

    def test_round_precheck_and_runner_share_target(self):
        def write_outcome(command, **kwargs):
            out = Path(command[command.index("--out") + 1])
            out.mkdir()
            (out / "outcome.json").write_text(
                json.dumps(terminal_outcome()), encoding="utf-8"
            )
            return 0

        with (
            patch.object(rounds, "LOG_ROOT", self.root),
            patch(
                "sys.argv",
                [
                    "rounds",
                    "--rounds",
                    "1",
                    "--address",
                    "device-1",
                    "--client",
                    "Official",
                ],
            ),
            patch.object(
                rounds,
                "check_state",
                return_value={
                    "ok": True,
                    "best": {
                        "template": "BlackFlow@Roguelike@StartExplore.png",
                        "score": 1,
                    },
                },
            ) as precheck,
            patch.object(rounds.subprocess, "call", side_effect=write_outcome) as run,
            contextlib.redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(rounds.main(), 0)
        precheck.assert_called_once_with(address="device-1")
        command = run.call_args.args[0]
        self.assertEqual(command[command.index("--address") + 1], "device-1")
        self.assertEqual(command[command.index("--client") + 1], "Official")

    def test_unsupported_page_never_appends_or_starts(self):
        out = self.root / "run"
        out.mkdir()
        image = self.root / "blank.png"
        cv2.imencode(".png", np.zeros((720, 1280, 3), dtype=np.uint8))[1].tofile(image)
        driver = Mock()
        driver.result_summary.return_value = {}
        driver.fresh_snapshot.return_value = image
        driver.save.return_value = (self.root / "callbacks.jsonl", 0)
        with (
            patch("sys.argv", ["live", "--out", str(out), "--address", "device-1"]),
            patch.object(live, "LiveDriver", return_value=driver),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(live.main(), 4)
        driver.connect.assert_called_once_with("Official", "device-1")
        driver.append_task.assert_not_called()
        driver.start.assert_not_called()
        self.assertFalse(json.loads((out / "preflight.json").read_text())["ok"])

    def test_state_capture_routes_to_requested_device(self):
        with patch.object(
            state,
            "adb_screencap",
            return_value=np.zeros((720, 1280, 3), dtype=np.uint8),
        ) as capture:
            result = state.check(address="device-1")
        capture.assert_called_once_with("device-1")
        self.assertEqual(result["address"], "device-1")
        self.assertFalse(result["ok"])

    def test_verified_cache_choice_reaches_native_task(self):
        image = self.root / "screen.png"
        cv2.imencode(".png", np.zeros((720, 1280, 3), dtype=np.uint8))[1].tofile(image)
        for scan in (True, False):
            with self.subTest(scan=scan):
                out = self.root / f"run-{scan}"
                out.mkdir()
                driver = Mock()
                driver._budget_exceeded = False
                driver.result_summary.return_value = {}
                driver.fresh_snapshot.return_value = image
                driver.save.return_value = (self.root / "callbacks.jsonl", 0)
                driver.wait.return_value = True
                driver.completion_exit_code.return_value = 0
                args = [
                    "live",
                    "--out",
                    str(out),
                    "--account-cache-file",
                    "same-uid.json",
                ]
                if not scan:
                    args.append("--no-scan-account-modules")
                with (
                    patch("sys.argv", args),
                    patch.object(live, "LiveDriver", return_value=driver),
                    patch.object(
                        state,
                        "check",
                        return_value={
                            "ok": True,
                            "best": {
                                "template": "BlackFlow@Roguelike@StartExplore.png"
                            },
                        },
                    ),
                    contextlib.redirect_stdout(io.StringIO()),
                ):
                    self.assertEqual(live.main(), 0)
                task, params = driver.append_task.call_args.args
                self.assertEqual(task, "Roguelike")
                self.assertEqual(params["scan_account_modules"], scan)
                self.assertEqual(params["account_cache_file"], "same-uid.json")
                driver.wait.assert_called_once_with(
                    None,
                    artifact_limit=live.RUN_ARTIFACT_LIMIT,
                    update_managed_budget=True,
                )
                driver.completion_exit_code.assert_called_once_with(
                    True, require_settlement=True, lobby_verified=True
                )


if __name__ == "__main__":
    unittest.main()
