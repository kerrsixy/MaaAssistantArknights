# -*- coding: utf-8 -*-
"""实机驱动 MaaCore 跑黑流树海（BlackFlow），收集导航/移动/战斗闭环的实机证据。

与 tools/maa_core_eval.py 互补：那个只对离线图片做识别评估，这个连模拟器跑真任务链，
把 BlackFlow 的观测/决策/事务回调按 jsonl 落盘，方便事后核对行动力、代步、落点。

仅 Debug 构建的 MaaCore.dll 可用，且仅限 Windows。

用法::

    # 只连接并截一张当前画面，确认 adb / 资源 / 分辨率都对
    python tools/blackflow_live_run.py --probe

    # 连上后追加 Roguelike 任务跑黑流树海，最长 --seconds 秒
    python tools/blackflow_live_run.py --seconds 900

    # 指定输出目录（默认 D:\\dsh\\明日方舟\\日志\\blackflow_live_<时间戳>）
    python tools/blackflow_live_run.py --out D:\\dsh\\明日方舟\\日志\\bf_live_1
"""

import argparse
import ctypes
import datetime
import json
import os
import pathlib
import shutil
import sys
import threading
import time

from blackflow_evidence_rotation import (
    ACTIVE_QUIET_SECONDS,
    COMPLETED_RUN_MARKER,
    MANAGED_RUN_MARKER,
    artifact_bytes,
    managed_bytes,
    prune_run,
    rotate_completed,
)

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DLL_DIR = REPO_ROOT / "build" / "bin" / "Debug"
LOG_ROOT = pathlib.Path(r"D:\dsh\明日方舟\日志")

ADB_PATH = r"D:\app\tool\mumu模拟器\MuMuPlayer-12.0\nx_main\adb.exe"
ADB_ADDRESS = "127.0.0.1:16416"
ADB_CONFIG = "MuMuEmulator12"

MSG_CONNECTION_INFO = 2
MSG_ALL_TASKS_COMPLETED = 3
MSG_ASYNC_CALL_INFO = 4
# Keep verification artifacts bounded even when the native task runs indefinitely.
RUN_ARTIFACT_LIMIT = 384 * 1024 * 1024
MANAGED_ARTIFACT_LIMIT = 2 * 1024 * 1024 * 1024
ROTATION_HEADROOM = 32 * 1024 * 1024
MIN_RUN_ARTIFACT_LIMIT = 64 * 1024 * 1024
CALLBACK_LIMIT = 32 * 1024 * 1024
MIN_DISK_FREE = 1024 * 1024 * 1024

MSG_INTERNAL_ERROR = 0
MSG_TASK_CHAIN_ERROR = 10_000
MSG_TASK_CHAIN_COMPLETED = 10_002
MSG_SUBTASK_ERROR = 20_000
MSG_SUBTASK_COMPLETED = 20_002
MSG_SUBTASK_EXTRA_INFO = 20_003

# 回调里值得落盘的消息：BlackFlow 遥测 + 一切报错 + 任务链起止
KEEP_MSGS = {
    MSG_CONNECTION_INFO,
    MSG_ALL_TASKS_COMPLETED,
    MSG_INTERNAL_ERROR,
    MSG_TASK_CHAIN_ERROR,
    MSG_TASK_CHAIN_COMPLETED,
    MSG_SUBTASK_ERROR,
    MSG_SUBTASK_EXTRA_INFO,
}


def default_out_dir():
    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    return LOG_ROOT / f"blackflow_live_{stamp}"


def is_fresh_lobby(state):
    """A saved exploration is not a permitted fresh-sample entry point."""
    if not isinstance(state, dict) or state.get("ok") is not True:
        return False
    best = state.get("best")
    return (
        isinstance(best, dict)
        and best.get("template") == "BlackFlow@Roguelike@StartExplore.png"
    )


PAUSE_CLASSIFICATION_VERSION = 1


def pause_classification_summary(records):
    """Pair native pending/final receipts in order; unknown evidence stays closed.

    This validates callback structure and pairing, not image truth or native
    provenance. It performs no capture, input, clock wait or cleanup operation.
    """
    pending_tag = "BlackFlowBattlePausePending"
    end_tag = "BlackFlowBattleEndTransition"
    pause_tag = "BlackFlowBattlePaused"
    rows = {}
    binding = (
        "stage",
        "captured_ms",
        "received_ms",
        "current_kills",
        "current_total",
        "banner_captured_ms",
        "classification_deadline_ms",
        "banner_frame",
        "image_file",
    )

    def row_for(key, identity):
        return rows.setdefault(
            key,
            {
                "pause_observation_id": identity,
                "pending_callbacks": 0,
                "final_callbacks": 0,
                "status": "unresolved",
                "reason": "missing_final",
                "pending": None,
                "invalid": False,
            },
        )

    def invalidate(row, reason):
        row.update(invalid=True, status="invalid", reason=reason)

    for index, record in enumerate(records):
        raw = record.get("details", "")
        try:
            payload = json.loads(raw)
        except (TypeError, ValueError):
            if isinstance(raw, str) and any(
                tag in raw for tag in (pending_tag, end_tag, pause_tag)
            ):
                invalidate(row_for(("invalid", index), None), "malformed_json")
            continue
        if not isinstance(payload, dict) or payload.get("what") not in (
            pending_tag,
            end_tag,
            pause_tag,
        ):
            continue
        tag, details = payload["what"], payload.get("details")
        identity = (
            details.get("pause_observation_id") if isinstance(details, dict) else None
        )
        valid_id = (
            isinstance(identity, str)
            and bool(identity.strip())
            and not any(ord(c) < 32 for c in identity)
        )
        # Pre-classification manual pause callbacks have no ID; the original
        # pause_callbacks counter remains an independent acceptance veto.
        if tag == pause_tag and isinstance(details, dict) and identity is None:
            continue
        row = row_for(
            ("id", identity) if valid_id else ("invalid", index),
            identity if valid_id else None,
        )
        row["pending_callbacks" if tag == pending_tag else "final_callbacks"] += 1
        if (
            record.get("msg") != MSG_SUBTASK_EXTRA_INFO
            or not valid_id
            or not isinstance(details, dict)
        ):
            invalidate(row, "invalid_message_or_identity")
            continue
        if tag == pending_tag:
            if row["pending_callbacks"] != 1 or row["final_callbacks"]:
                invalidate(row, "duplicate_or_out_of_order_pending")
                continue
            integer_keys = (
                "captured_ms",
                "received_ms",
                "current_kills",
                "current_total",
                "banner_captured_ms",
                "classification_deadline_ms",
            )
            valid = all(type(details.get(key)) is int for key in integer_keys)
            valid = valid and all(
                isinstance(details.get(key), str) and details[key].strip()
                for key in ("stage", "banner_frame", "image_file")
            )
            if valid:
                valid = (
                    details.get("classification_pending") is True
                    and details.get("current_hud_known") is True
                    and details.get("selected_ui_owned") is False
                    and details["current_kills"] == details["current_total"] > 0
                    and 0
                    < details["banner_captured_ms"]
                    < details["captured_ms"]
                    <= details["received_ms"]
                    and details["received_ms"] - details["banner_captured_ms"] <= 2000
                    and details["classification_deadline_ms"]
                    == details["captured_ms"] + 30000
                )
            if not valid:
                invalidate(row, "malformed_pending_evidence")
                continue
            row["pending"] = {key: details[key] for key in binding}
            continue
        if row["invalid"]:
            continue
        if row["final_callbacks"] != 1:
            invalidate(row, "duplicate_final")
            continue
        if row["pending"] is None:
            if tag == pause_tag and row["pending_callbacks"] == 0:
                row.update(status="direct_paused", reason="original_pause_veto")
            else:
                invalidate(row, "final_without_valid_pending")
            continue
        valid = all(
            type(details.get(key)) is type(value) and details[key] == value
            for key, value in row["pending"].items()
        )
        valid = valid and (
            details.get("classification_pending") is False
            and details.get("classified_as_end_transition") is (tag == end_tag)
            and details.get("automation_resumed_pause") is False
            and isinstance(details.get("classification_reason"), str)
            and bool(details["classification_reason"])
            and type(details.get("classification_recorded_ms")) is int
            and details["classification_recorded_ms"] >= details["received_ms"]
        )
        if valid and tag == end_tag:
            valid = (
                details["classification_reason"]
                == "local_banner_then_nonbattle_then_positive_result_ack"
                and details.get("positive_successor_task")
                in (
                    "BlackFlow@Roguelike@MissionCompletedFlag",
                    "BlackFlow@Roguelike@MissionFailedFlag",
                    "BlackFlow@Roguelike@MissionFailedFlag2",
                )
                and type(details.get("successor_received_ms")) is int
                and details["captured_ms"]
                <= details["successor_received_ms"]
                <= details["classification_deadline_ms"]
                and details["classification_recorded_ms"]
                >= details["successor_received_ms"]
            )
        if not valid:
            invalidate(row, "mismatched_or_malformed_final")
            continue
        row.update(
            status="resolved_end_transition" if tag == end_tag else "resolved_paused",
            reason=details["classification_reason"],
        )

    ledger = [
        {key: value for key, value in row.items() if key not in ("pending", "invalid")}
        for row in rows.values()
    ]
    return {
        "pause_classification_version": PAUSE_CLASSIFICATION_VERSION,
        "pause_pending_callbacks": sum(row["pending_callbacks"] for row in ledger),
        "pause_unresolved_observations": sum(
            row["status"] in ("unresolved", "invalid") for row in ledger
        ),
        "pause_classification_errors": sum(
            row["status"] == "invalid" for row in ledger
        ),
        "pause_classification_ledger": ledger,
    }


def validate_pause_classification_summary(outcome):
    """Legacy summaries remain supported; versioned summaries must fail closed."""
    fields = (
        "pause_pending_callbacks",
        "pause_unresolved_observations",
        "pause_classification_errors",
        "pause_classification_ledger",
    )
    if "pause_classification_version" not in outcome:
        if any(key in outcome for key in fields):
            raise ValueError("Pause classification version is missing")
        return
    if (
        type(outcome["pause_classification_version"]) is not int
        or outcome["pause_classification_version"] != PAUSE_CLASSIFICATION_VERSION
    ):
        raise ValueError("Unknown pause classification version")
    if any(type(outcome.get(key)) is not int or outcome[key] < 0 for key in fields[:3]):
        raise ValueError(
            "Pause classification counters must be typed nonnegative integers"
        )
    ledger = outcome.get("pause_classification_ledger")
    if not isinstance(ledger, list):
        raise ValueError("Pause classification ledger must be a list")
    identities = set()
    for row in ledger:
        if not isinstance(row, dict) or any(
            type(row.get(key)) is not int or row[key] < 0
            for key in ("pending_callbacks", "final_callbacks")
        ):
            raise ValueError("Malformed pause classification row")
        identity = row.get("pause_observation_id")
        if (
            not isinstance(identity, str)
            or not identity.strip()
            or identity in identities
        ):
            raise ValueError("Invalid or duplicate pause observation identity")
        identities.add(identity)
        status = row.get("status")
        if status not in (
            "resolved_end_transition",
            "resolved_paused",
            "direct_paused",
        ):
            raise ValueError("Unresolved or invalid pause observation")
        if status in ("resolved_paused", "direct_paused"):
            raise ValueError("A classified pause cannot qualify as unattended")
        if row["final_callbacks"] != 1 or row["pending_callbacks"] != (
            0 if status == "direct_paused" else 1
        ):
            raise ValueError("Conflicting pause classification event counts")
    if outcome["pause_pending_callbacks"] != sum(
        row["pending_callbacks"] for row in ledger
    ):
        raise ValueError("Pause classification count disagrees with ledger")
    if (
        outcome["pause_unresolved_observations"]
        or outcome["pause_classification_errors"]
    ):
        raise ValueError("Pause classification is unresolved or malformed")


class LiveDriver:
    """最小 ctypes 封装：连接模拟器、追加任务、收集回调。"""

    def __init__(self, out_dir, dll_dir=DLL_DIR):
        self.out_dir = pathlib.Path(out_dir)
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self._records = []
        self._callback_bytes = 0
        self._budget_exceeded = False
        self._lock = threading.Lock()
        self._done = threading.Event()
        self._observation = None

        dll_dir = pathlib.Path(dll_dir)
        os.environ["PATH"] = str(dll_dir) + os.pathsep + os.environ.get("PATH", "")
        self._lib = ctypes.WinDLL(str(dll_dir / "MaaCore.dll"))
        self._declare_functions()

        def on_callback(msg, details, _arg):
            try:
                text = details.decode("utf-8") if details else ""
            except Exception:
                text = ""
            self._on_callback(int(msg), text)

        self._callback = ctypes.CFUNCTYPE(
            None, ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p
        )(on_callback)

        if not self._lib.AsstSetUserDir(str(self.out_dir).encode("utf-8")):
            raise RuntimeError("AsstSetUserDir failed")
        if not self._lib.AsstLoadResource(str(REPO_ROOT).encode("utf-8")):
            raise RuntimeError("AsstLoadResource failed")
        self._handle = self._lib.AsstCreateEx(self._callback, None)
        if not self._handle:
            raise RuntimeError("AsstCreateEx failed")

    def _declare_functions(self):
        lib = self._lib
        c = ctypes.c_char_p
        handle = ctypes.c_void_p

        lib.AsstSetUserDir.argtypes, lib.AsstSetUserDir.restype = [c], ctypes.c_bool
        lib.AsstLoadResource.argtypes, lib.AsstLoadResource.restype = [c], ctypes.c_bool
        # AsstHandle 是 64 位指针，restype 不声明会被截成 int32 导致后续调用野指针
        lib.AsstCreateEx.restype = ctypes.c_void_p
        lib.AsstDestroy.argtypes, lib.AsstDestroy.restype = [handle], None
        lib.AsstSetInstanceOption.argtypes = [handle, ctypes.c_int, c]
        lib.AsstSetInstanceOption.restype = ctypes.c_bool
        lib.AsstSetConnectionExtras.argtypes = [c, c]
        lib.AsstSetConnectionExtras.restype = None
        lib.AsstConnect.argtypes, lib.AsstConnect.restype = (
            [handle, c, c, c],
            ctypes.c_bool,
        )
        lib.AsstAppendTask.argtypes, lib.AsstAppendTask.restype = (
            [handle, c, c],
            ctypes.c_int,
        )
        lib.AsstStart.argtypes, lib.AsstStart.restype = [handle], ctypes.c_bool
        lib.AsstStop.argtypes, lib.AsstStop.restype = [handle], ctypes.c_bool
        lib.AsstRunning.argtypes, lib.AsstRunning.restype = [handle], ctypes.c_bool
        lib.AsstConnected.argtypes, lib.AsstConnected.restype = [handle], ctypes.c_bool
        lib.AsstAsyncScreencap.argtypes = [handle, ctypes.c_bool]
        lib.AsstAsyncScreencap.restype = ctypes.c_int
        lib.AsstGetImage.argtypes = [handle, ctypes.c_void_p, ctypes.c_size_t]
        lib.AsstGetImage.restype = ctypes.c_size_t

    def _on_callback(self, msg, text):
        record = {"t": time.time(), "msg": msg, "details": text}
        with self._lock:
            record_bytes = (
                len(json.dumps(record, ensure_ascii=False).encode("utf-8")) + 1
            )
            if self._callback_bytes + record_bytes > CALLBACK_LIMIT:
                self._budget_exceeded = True
                return
            self._callback_bytes += record_bytes
            self._records.append(record)
        observer = getattr(self, "_observation", None)
        if observer is not None:
            observer.callback(msg, text)
        if msg == MSG_ALL_TASKS_COMPLETED:
            self._done.set()
        if msg not in KEEP_MSGS:
            return
        try:
            parsed = json.loads(text) if text else {}
        except Exception:
            parsed = {"_raw": text}
        what = parsed.get("what", "")
        subtask = parsed.get("subtask", "")
        cls = parsed.get("class", "")
        interesting = (
            msg != MSG_SUBTASK_EXTRA_INFO
            or what.startswith("BlackFlow")
            or "lackflow" in cls
            or "lackflow" in subtask
        )
        if not interesting:
            return
        line = f"[{msg}] {what or subtask or cls}"
        if msg in (MSG_SUBTASK_ERROR, MSG_TASK_CHAIN_ERROR, MSG_INTERNAL_ERROR):
            line += " " + json.dumps(parsed.get("details", {}), ensure_ascii=False)
        print(line, flush=True)

    # ---------------- 对外操作 ----------------

    def connect(self, client_type, address=ADB_ADDRESS, mumu_extras=False):
        if mumu_extras:
            extras = {
                "path": str(pathlib.Path(ADB_PATH).parent.parent),
                "touch": True,
                "client_type": client_type,
            }
            # Omit index: the controller derives it from the actual address.
            # Never carry another emulator's index into a new connection.
            self._lib.AsstSetConnectionExtras(
                ADB_CONFIG.encode("utf-8"), json.dumps(extras).encode("utf-8")
            )
            if not self._lib.AsstSetInstanceOption(self._handle, 2, b"MumuExtras"):
                raise RuntimeError("MuMu extras touch mode unavailable")
        if not self._lib.AsstSetInstanceOption(
            self._handle, 6, client_type.encode("utf-8")
        ):
            raise RuntimeError(
                f"AsstSetInstanceOption(ClientType) failed: {client_type}"
            )
        if not self._lib.AsstConnect(
            self._handle,
            ADB_PATH.encode("utf-8"),
            address.encode("utf-8"),
            ADB_CONFIG.encode("utf-8"),
        ):
            raise RuntimeError("AsstConnect failed")
        return True

    def append_task(self, task_type, params):
        task_id = self._lib.AsstAppendTask(
            self._handle,
            task_type.encode("utf-8"),
            json.dumps(params, ensure_ascii=False).encode("utf-8"),
        )
        if task_id <= 0:
            raise RuntimeError(f"AsstAppendTask failed: {task_type} {params}")
        return task_id

    def start(self):
        return bool(self._lib.AsstStart(self._handle))

    def stop(self):
        return bool(self._lib.AsstStop(self._handle))

    def running(self):
        return bool(self._lib.AsstRunning(self._handle))

    def completion_exit_code(
        self, finished, *, require_settlement=False, lobby_verified=False
    ):
        """Report task completion separately from a roguelike victory."""
        with self._lock:
            records = list(self._records)
        messages = {record["msg"] for record in records}
        if messages & {MSG_INTERNAL_ERROR, MSG_TASK_CHAIN_ERROR}:
            return 2
        if not finished or MSG_TASK_CHAIN_COMPLETED not in messages:
            return 1
        if require_settlement:
            if not lobby_verified:
                return 1
            settlement_verified = False
            for record in records:
                if record["msg"] not in (MSG_SUBTASK_EXTRA_INFO, MSG_SUBTASK_COMPLETED):
                    continue
                try:
                    payload = json.loads(record.get("details", ""))
                except (ValueError, TypeError):
                    continue
                if not isinstance(payload, dict) or not isinstance(
                    payload.get("details"), dict
                ):
                    continue
                details = payload["details"]
                task_name = details.get("task")
                if (
                    record["msg"] == MSG_SUBTASK_COMPLETED
                    and payload.get("subtask") == "ProcessTask"
                    and isinstance(task_name, str)
                    and task_name.rsplit("@", 1)[-1] == "AbandonConfirm"
                ) or (
                    payload.get("what") == "BlackFlowStrategyResult"
                    and details.get("outcome") == "planning_failed"
                ):
                    return 1
                if (
                    record["msg"] == MSG_SUBTASK_EXTRA_INFO
                    and payload.get("what") == "RoguelikeSettlement"
                    and isinstance(details.get("game_pass"), bool)
                ):
                    settlement_verified = True
            return 0 if settlement_verified else 1
        return 0

    def read_cached_image(self):
        buf = ctypes.create_string_buffer(16 * 1024 * 1024)
        size = self._lib.AsstGetImage(self._handle, buf, len(buf))
        return ctypes.string_at(buf, size) if 0 < size <= len(buf) else None

    def snapshot(self, name="snapshot.png"):
        pixels = self.read_cached_image()
        if not pixels:
            return None
        path = self.out_dir / name
        path.write_bytes(pixels)
        return path

    def fresh_snapshot(self, name="snapshot.png"):
        """Read the cache only after this capture has a positive native receipt."""
        with self._lock:
            start = len(self._records)
        call_id = self._lib.AsstAsyncScreencap(self._handle, True)
        if call_id <= 0:
            return None
        # A positive ID only means the call was queued. Even block=True may
        # finish before the callback thread delivers the actual result.
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            with self._lock:
                records = self._records[start:]
                start = len(self._records)
            for record in records:
                if record.get("msg") != MSG_ASYNC_CALL_INFO:
                    continue
                try:
                    payload = json.loads(record.get("details", ""))
                except (ValueError, TypeError):
                    continue
                if not isinstance(payload, dict):
                    continue
                if (
                    payload.get("what") != "Screencap"
                    or payload.get("async_call_id") != call_id
                ):
                    continue
                details = payload.get("details")
                if isinstance(details, dict) and details.get("ret") is True:
                    return self.snapshot(name)
                return None
            time.sleep(0.01)
        return None

    def result_summary(self):
        """Return native receipts; these do not independently prove an ending."""
        with self._lock:
            records = list(self._records)
        settlements, bindings, stages = [], [], []
        strategy_results = []
        pauses = 0
        exploration_starts = 0
        roster_restorations = 0
        for record in records:
            try:
                payload = json.loads(record.get("details", ""))
            except (ValueError, TypeError):
                continue
            if not isinstance(payload, dict):
                continue
            what = payload.get("what")
            details = payload.get("details")
            pauses += what == "BlackFlowBattlePaused"
            if not isinstance(details, dict):
                continue
            if (
                record.get("msg") == MSG_SUBTASK_COMPLETED
                and payload.get("subtask") == "ProcessTask"
            ):
                task = details.get("task")
                exploration_starts += (
                    isinstance(task, str) and task.rsplit("@", 1)[-1] == "StartExplore"
                )
            if record.get("msg") != MSG_SUBTASK_EXTRA_INFO:
                continue
            if what == "RoguelikeSettlement" and type(details.get("game_pass")) is bool:
                settlements.append(details)
            elif what == "BlackFlowStrategyResult" and type(details.get("succeeded")) is bool:
                strategy_results.append(
                    {
                        key: details.get(key)
                        for key in ("outcome", "succeeded", "next_action", "termination_reason")
                    }
                )
            elif what == "BlackFlowAccountBound":
                bindings.append(
                    {key: details.get(key) for key in ("uid", "client", "cache_file")}
                )
            elif what == "StageInfo":
                stages.append(details.get("name"))
            elif what == "BlackFlowRosterRestored":
                roster_restorations += 1
        return {
            "settlements": settlements,
            "strategy_results": strategy_results,
            "account_bindings": bindings,
            "battle_stages": stages,
            "pause_callbacks": pauses,
            **pause_classification_summary(records),
            "fresh_exploration_starts": exploration_starts,
            "assisted_roster_restorations": roster_restorations,
            "workflow_error_callbacks": sum(
                record.get("msg")
                in {MSG_INTERNAL_ERROR, MSG_TASK_CHAIN_ERROR, MSG_SUBTASK_ERROR}
                for record in records
            ),
            "native_game_pass": settlements[-1]["game_pass"] if settlements else None,
            "unattended_first_ending_proven": False,
        }

    def wait(self, seconds=None, *, artifact_limit=None, update_managed_budget=False):
        if seconds is not None and seconds < 0:
            raise ValueError("Wait limit cannot be negative")
        if artifact_limit is None:
            artifact_limit = RUN_ARTIFACT_LIMIT
        if artifact_limit <= 0:
            raise ValueError("Artifact limit must be positive")
        deadline = None if seconds is None else time.monotonic() + seconds
        observer = getattr(self, "_observation", None)
        next_disk_check = 0.0
        next_managed_check = 0.0
        self._active_artifact_budget = artifact_limit
        while deadline is None or time.monotonic() < deadline:
            if not self.running():
                if observer is not None:
                    observer.poll(self.read_cached_image, final=True)
                return True
            now = time.monotonic()
            if now >= next_disk_check:
                next_disk_check = now + 5
                usage = artifact_bytes(self.out_dir) + self._callback_bytes
                if update_managed_budget and (
                    now >= next_managed_check or usage >= self._active_artifact_budget
                ):
                    next_managed_check = now + 30
                    other_runs = managed_bytes(
                        self.out_dir.parent, exclude=self.out_dir
                    )
                    self._active_artifact_budget = max(
                        0, min(RUN_ARTIFACT_LIMIT, MANAGED_ARTIFACT_LIMIT - other_runs)
                    )
                artifact_limit = self._active_artifact_budget
                if usage >= artifact_limit:
                    prune_run(
                        self.out_dir,
                        usage
                        - artifact_limit
                        + min(ROTATION_HEADROOM, artifact_limit // 4),
                        cutoff=time.time() - ACTIVE_QUIET_SECONDS,
                    )
                    usage = artifact_bytes(self.out_dir) + self._callback_bytes
                self._budget_exceeded |= (
                    usage >= artifact_limit
                    or shutil.disk_usage(self.out_dir).free <= MIN_DISK_FREE
                )
            if self._budget_exceeded:
                print(
                    "Diagnostic storage budget reached; stopping in place", flush=True
                )
                if observer is not None:
                    observer.close()
                self.stop()
                return False
            # Cooperative diagnostic stops retain the normal final screenshot,
            # callback save and handle cleanup instead of killing Python.
            if (self.out_dir / "stop.request").is_file():
                print("Stop requested; stopping native task in place", flush=True)
                if observer is not None:
                    observer.close()
                self.stop()
                return False
            observer = getattr(self, "_observation", None)
            if observer is not None:
                observer.poll(self.read_cached_image)
            # AllTasksCompleted can arrive before the native worker becomes idle.
            # Keep waiting for the authoritative running state without spinning
            # on an already-set event or reporting this short race as a timeout.
            if self._done.is_set():
                time.sleep(0.05)
            elif observer is not None:
                observer.wait_for_due(timeout=2.0)
            else:
                self._done.wait(timeout=2.0)
        if observer is not None:
            observer.close()
        return False

    def save(self):
        with self._lock:
            records = list(self._records)
        path = self.out_dir / "callbacks.jsonl"
        with path.open("w", encoding="utf-8") as f:
            for record in records:
                f.write(json.dumps(record, ensure_ascii=False) + "\n")
        return path, len(records)

    def close(self):
        observer = getattr(self, "_observation", None)
        if observer is not None:
            observer.close()
        try:
            if self.running():
                self.stop()
                time.sleep(2)
        except Exception:
            pass
        try:
            self._lib.AsstDestroy(self._handle)
        except Exception:
            pass
        self._handle = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--out", default=None, help="输出目录，默认在日志根目录下按时间戳新建"
    )
    parser.add_argument("--probe", action="store_true", help="只连接并截图，不跑任务")
    parser.add_argument(
        "--seconds", type=int, default=0, help="单轮时限秒数；默认 0 等待原生任务结束"
    )
    parser.add_argument(
        "--mode", type=int, default=0, help="Roguelike 模式，0=刷经验，默认 0"
    )
    parser.add_argument("--starts", type=int, default=1, help="开局次数上限，默认 1")
    parser.add_argument(
        "--strategy",
        default="ending1",
        choices=["ending1", "ending2", "ending3"],
        help="黑流树海路线，默认 ending1",
    )
    parser.add_argument(
        "--difficulty",
        type=int,
        default=2147483647,
        help="难度，INT_MAX 表示沿用游戏当前难度，默认 2147483647",
    )
    parser.add_argument(
        "--investment",
        action=argparse.BooleanOptionalAction,
        default=True,
        help="购物后投资余钱，默认开启；--no-investment 可关闭",
    )
    parser.add_argument(
        "--client", choices=("Bilibili", "Official"), default="Official"
    )
    parser.add_argument("--address", default=ADB_ADDRESS)
    parser.add_argument("--core-dir", default=str(DLL_DIR))
    parser.add_argument("--mumu-extras", action="store_true")
    parser.add_argument(
        "--battle-observation-interval",
        type=float,
        default=0,
        help="只读缓存帧采样间隔秒数；默认 0 关闭，不做战场分类或输入",
    )
    parser.add_argument(
        "--battle-observation-limit",
        type=int,
        default=40,
        help="每场最多采样次数（含重复帧和失败），默认 40",
    )
    parser.add_argument(
        "--battle-observation-stage",
        action="append",
        default=[],
        help="仅采样指定战斗名称，可重复指定；结算取证独立采集",
    )
    parser.add_argument(
        "--scan-account-modules",
        action=argparse.BooleanOptionalAction,
        default=True,
        help="首次开局刷新账号模组；关闭时使用同账号本地缓存",
    )
    parser.add_argument("--account-cache-file", default=None)
    parser.add_argument(
        "--life-game",
        action=argparse.BooleanOptionalAction,
        default=True,
        help="探索间分配生命游戏点数；--no-life-game 用于独立验证尚未通过时的流程回归",
    )
    parser.add_argument(
        "--diagnostics", choices=("normal", "full", "detailed"), default="normal"
    )
    parser.add_argument(
        "--squad", default="远程战术分队", help="远程分队；黑流资源会按账号可用分队回退"
    )
    parser.add_argument(
        "--roles", default="稳扎稳打", help="开局干员职能，默认沿用 GUI 配置"
    )
    parser.add_argument(
        "--core-char", default="维什戴尔", help="开局招募干员，空串表示不指定"
    )
    args = parser.parse_args()
    if args.seconds < 0:
        parser.error("--seconds must be nonnegative; 0 waits for native completion")
    if args.battle_observation_stage and args.battle_observation_interval == 0:
        parser.error("--battle-observation-stage requires an observation interval")

    out_dir = (pathlib.Path(args.out) if args.out else default_out_dir()).absolute()
    if out_dir.exists() and (not out_dir.is_dir() or any(out_dir.iterdir())):
        print(f"Preserve existing run evidence: {out_dir}", file=sys.stderr)
        return 2
    out_dir.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(out_dir.parent).free <= MIN_DISK_FREE:
        print(
            "Insufficient free space for run evidence; no task was started", flush=True
        )
        return 4
    previous_run_bytes = rotate_completed(
        out_dir.parent, MANAGED_ARTIFACT_LIMIT - RUN_ARTIFACT_LIMIT, exclude=out_dir
    )
    run_artifact_limit = min(
        RUN_ARTIFACT_LIMIT, MANAGED_ARTIFACT_LIMIT - previous_run_bytes
    )
    if run_artifact_limit < MIN_RUN_ARTIFACT_LIMIT:
        print(
            "Insufficient room after rotating ordinary evidence; no task was started",
            flush=True,
        )
        return 4
    observer = None
    if args.battle_observation_interval != 0:
        from blackflow_battle_observation import BattleObservationRecorder

        observer = BattleObservationRecorder(
            out_dir,
            args.battle_observation_interval,
            args.battle_observation_limit,
            stages=args.battle_observation_stage,
        )
    out_dir.mkdir(parents=True, exist_ok=True)
    print(f"out dir: {out_dir}", flush=True)
    (out_dir / MANAGED_RUN_MARKER).touch()
    driver = LiveDriver(out_dir, args.core_dir)
    driver._active_artifact_budget = run_artifact_limit
    driver._observation = observer
    try:
        if args.mumu_extras:
            driver.connect(args.client, args.address, mumu_extras=True)
        else:
            driver.connect(args.client, args.address)
        print("connected", flush=True)
        if args.probe:
            path = driver.fresh_snapshot()
            print(f"snapshot: {path}", flush=True)
            return 0 if path else 4

        # A tiny map control can match an ordinary battle. Require the large,
        # theme-specific lobby anchor before handing control to Begin.
        from blackflow_state_check import check as check_state
        import cv2
        import numpy as np

        initial = driver.fresh_snapshot("initial_screen.png")
        screen = (
            cv2.imdecode(np.fromfile(initial, dtype=np.uint8), cv2.IMREAD_COLOR)
            if initial
            else None
        )
        if screen is None:
            print("Initial screenshot unavailable; no task was started", flush=True)
            return 4
        preflight = check_state(screen)
        preflight.update(address=args.address, client=args.client)
        (out_dir / "preflight.json").write_text(
            json.dumps(preflight, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        if not preflight["ok"] or (
            args.mode == 0 and args.starts > 0 and not is_fresh_lobby(preflight)
        ):
            print(
                "Preflight rejected: fresh samples require StartExplore; saved exploration is preserved",
                flush=True,
            )
            return 4

        params = {
            "theme": "BlackFlow",
            "mode": args.mode,
            "difficulty": args.difficulty,
            "starts_count": args.starts,
            "investment_enabled": args.investment,
            "blackflow_strategy": args.strategy,
            "blackflow_diagnostics": args.diagnostics,
            "stop_at_final_boss": False,
            "stop_at_max_level": False,
            "use_nonfriend_support": False,
            "refresh_trader_with_dice": False,
            "scan_account_modules": args.scan_account_modules,
            "blackflow_life_game_enabled": args.life_game,
        }
        if args.account_cache_file:
            params["account_cache_file"] = args.account_cache_file
        if args.squad:
            params["squad"] = args.squad
        if args.roles:
            params["roles"] = args.roles
        if args.core_char:
            params["core_char_list"] = [{"name": args.core_char, "use_support": False}]
        public_params = {
            key: value for key, value in params.items() if key != "account_cache_file"
        }
        print("params: " + json.dumps(public_params, ensure_ascii=False), flush=True)
        driver.append_task("Roguelike", params)
        if not driver.start():
            print("AsstStart failed", flush=True)
            return 2
        print("task started", flush=True)
        finished = driver.wait(
            None if args.seconds == 0 else args.seconds,
            artifact_limit=run_artifact_limit,
            update_managed_budget=True,
        )
        path = driver.fresh_snapshot("final_screen.png")
        print(f"final snapshot: {path}", flush=True)
        require_settlement = args.mode == 0 and args.starts > 0
        final_lobby = None
        if require_settlement and path:
            final_image = cv2.imdecode(
                np.fromfile(path, dtype=np.uint8), cv2.IMREAD_COLOR
            )
            if final_image is not None:
                final_lobby = check_state(final_image)
        exit_code = driver.completion_exit_code(
            finished,
            require_settlement=require_settlement,
            lobby_verified=is_fresh_lobby(final_lobby),
        )
        outcome = {
            **driver.result_summary(),
            "finished": finished,
            "stop_requested": (out_dir / "stop.request").is_file(),
            "wait_limit_seconds": args.seconds,
            "storage_budget_initial_bytes": run_artifact_limit,
            "storage_budget_bytes": driver._active_artifact_budget,
            "storage_budget_exceeded": driver._budget_exceeded,
            "task_exit_code": exit_code,
            "settlement_required": require_settlement,
            "final_lobby": final_lobby,
            "process_completion_is_not_a_victory_claim": True,
        }
        (out_dir / "outcome.json").write_text(
            json.dumps(outcome, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        print(
            f"finished={finished} running={driver.running()} task_exit_code={exit_code}",
            flush=True,
        )
        return exit_code
    finally:
        driver.close()
        saved, count = driver.save()
        (out_dir / COMPLETED_RUN_MARKER).touch()
        print(f"callbacks: {count} -> {saved}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
