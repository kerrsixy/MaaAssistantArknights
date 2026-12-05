import gzip
import json
import os
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

from blackflow_evidence_rotation import (
    COMPLETED_RUN_MARKER,
    MANAGED_RUN_MARKER,
    ROTATION_RECORD,
    managed_bytes,
    prune_run,
    rotate_completed,
)


class EvidenceRotationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.now = time.time()

    def write(self, root, name, size=50, *, age=500):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x" * size)
        os.utime(path, (self.now - age, self.now - age))
        return path

    def make_run(self, name, complete=None):
        run = self.root / name
        self.write(run, MANAGED_RUN_MARKER, 0)
        if complete is not None:
            self.write(run, COMPLETED_RUN_MARKER, 0, age=complete)
        return run

    def add_frames(self, run, count=8, *, age=500):
        return [
            self.write(
                run, f"debug/blackflow/recruitment/{i}.png", size=8192, age=age - i
            )
            for i in range(count)
        ]

    def test_rotation_is_oldest_first_and_keeps_proof(self):
        older = self.make_run("older", 600)
        recent = self.make_run("recent", 500)
        older_frames, recent_frames = self.add_frames(older), self.add_frames(recent)
        proof = [
            self.write(older, "outcome.json"),
            self.write(older, "callbacks.jsonl"),
            self.write(older, "final_screen.png"),
            self.write(older, "terminal_observations/terminal_0002_frame_001.png"),
            self.write(older, "battle_observations/battle_0003_frame_003.png"),
            self.write(older, "debug/blackflow/complete-banner/key.png"),
            self.write(older, "debug/blackflow/recruitment/observation.json"),
            self.write(older, "BlackFlowEvidence/soul_retreat/verified.png"),
            self.write(older, "cache/binding.json"),
        ]
        before = managed_bytes(self.root)
        after = rotate_completed(self.root, before - 15_872)
        self.assertLessEqual(after, before - 15_872)
        self.assertTrue(all(path.exists() for path in proof + recent_frames))
        self.assertTrue(all(older_frames[i].exists() for i in (0, 6, 7)))
        self.assertFalse(older_frames[1].exists())
        self.assertGreaterEqual(
            json.loads((older / ROTATION_RECORD).read_text())[
                "diagnostic_images_removed"
            ],
            2,
        )

    def test_sustained_pressure_samples_only_old_routine_battle_frames(self):
        old = self.make_run("old", 600)
        recent = self.make_run("recent", 500)
        self.make_run("newest", 400)
        ledger = []
        proofs = [self.write(old, "terminal_observations/settlement.png")]
        ordinary = []
        for battle, stage in ((1, "铁腕迷思"), (2, "光荣远征"), (3, "永无安宁")):
            for frame in range(1, 13):
                name = f"battle_{battle:04}_frame_{frame:03}.png"
                path = self.write(old, f"battle_observations/{name}", size=8192)
                ledger.append(
                    {
                        "path": f"battle_observations\\{name}",
                        "stage": stage,
                        "classification": "unknown",
                        "final_idle_poll": frame == 5,
                        "battle_attribution_confirmed": True,
                        "independent_fresh_capture_confirmed": frame == 8,
                    }
                )
                (ordinary if battle == 1 else proofs).append(path)
        receipt = self.write(old, "battle_observations/observations.jsonl")
        receipt.write_text("\n".join(map(json.dumps, ledger)), encoding="utf-8")
        recent_images = [
            self.write(recent, entry["path"].replace("\\", "/"), size=8192)
            for entry in ledger
        ]
        recent_receipt = self.write(recent, "battle_observations/observations.jsonl")
        recent_receipt.write_bytes(receipt.read_bytes())
        originals = {path: path.read_bytes() for path in (*proofs, *recent_images, receipt)}

        rotate_completed(self.root, 1)
        self.assertEqual(
            [index for index, path in enumerate(ordinary, start=1) if path.exists()],
            [1, 2, 5, 7, 8, 10, 11, 12],
        )
        self.assertEqual({path: path.read_bytes() for path in originals}, originals)
        before = managed_bytes(self.root)
        self.assertEqual(rotate_completed(self.root, 1), before)

        result = self.write(old, "outcome.json")
        result.write_text(
            json.dumps(
                {
                    "native_game_pass": False,
                    "fresh_exploration_starts": 0,
                    "assisted_roster_restorations": 1,
                }
            ),
            encoding="utf-8",
        )
        rotate_completed(self.root, 1)
        final_frames = [path for path in proofs if path.name.startswith("battle_0003_")]
        self.assertEqual(
            [index for index, path in enumerate(final_frames, start=1) if path.exists()],
            [1, 2, 5, 7, 8, 10, 11, 12],
        )
        preserved = [path for path in proofs if path not in final_frames]
        self.assertEqual(
            {path: path.read_bytes() for path in preserved},
            {path: originals[path] for path in preserved},
        )

    def test_unfinished_unmanaged_current_and_pinned_runs_are_skipped(self):
        live = self.make_run("live")
        saving = self.make_run("saving")
        current = self.make_run("current", 500)
        pinned = self.make_run("pinned", 500)
        other = self.root / "unmanaged"
        for run in (live, saving, current, pinned, other):
            self.add_frames(run)
        self.write(live, "outcome.json")
        self.write(saving, "outcome.json", age=0)
        self.write(saving, "callbacks.jsonl", age=0)
        self.write(pinned, ".keep-evidence", 0)
        before = managed_bytes(self.root)
        self.assertEqual(rotate_completed(self.root, 0, exclude=current), before)
        for run in (live, saving, current, pinned, other):
            self.assertEqual(len(list(run.rglob("*.png"))), 8)

    def test_legacy_completion_allows_archived_callbacks(self):
        run = self.make_run("legacy")
        frames = self.add_frames(run)
        self.write(run, "outcome.json")
        self.write(run, "callbacks.jsonl.gz")
        rotate_completed(self.root, 0)
        self.assertTrue(frames[0].exists())
        self.assertFalse(frames[1].exists())
        self.assertTrue((run / "callbacks.jsonl.gz").exists())

    def test_completed_native_trace_is_losslessly_archived(self):
        run = self.make_run("legacy", 500)
        raw = self.write(run, "debug/asst.log", size=2 * 1024 * 1024)
        evidence = raw.read_bytes()
        raw_bak = self.write(run, "debug/asst.bak.log", size=2 * 1024 * 1024)
        current = self.make_run("current")
        active_log = self.write(current, "debug/asst.log", size=2 * 1024 * 1024)
        self.write(run, "callbacks.jsonl")
        rotate_completed(self.root, 0)
        self.assertFalse(raw.exists())
        self.assertFalse(raw_bak.exists())
        with gzip.open(raw.with_name("asst.log.gz"), "rb") as archived:
            self.assertEqual(archived.read(), evidence)
        with gzip.open(raw_bak.with_name("asst.bak.log.gz"), "rb") as archived:
            self.assertEqual(archived.read(), evidence)
        self.assertTrue(active_log.exists())
        self.assertTrue((run / "callbacks.jsonl").exists())
        self.assertEqual(list(run.rglob(".asst-compress-*")), [])

    def test_large_callback_receipts_are_archived_only_after_completion(self):
        completed = self.make_run("completed", 500)
        raw = self.write(completed, "callbacks.jsonl", size=2 * 1024 * 1024)
        evidence = raw.read_bytes()
        source_timestamp = raw.stat().st_mtime_ns
        screenshot = self.write(completed, "terminal_observations/result.png")
        active = self.make_run("active")
        active_callbacks = self.write(active, "callbacks.jsonl", size=2 * 1024 * 1024)
        rotate_completed(self.root, 0)
        archive = raw.with_name("callbacks.jsonl.gz")
        self.assertFalse(raw.exists())
        self.assertEqual(archive.stat().st_mtime_ns, source_timestamp)
        with gzip.open(archive, "rb") as decoded:
            self.assertEqual(decoded.read(), evidence)
        self.assertTrue(screenshot.exists())
        self.assertTrue(active_callbacks.exists())

    def test_active_rotation_leaves_recent_writes_intact(self):
        run = self.make_run("current")
        old = self.add_frames(run, count=6)
        new = [
            self.write(run, f"debug/blackflow/recruitment/new{i}.png", age=1)
            for i in range(4)
        ]
        self.assertGreater(prune_run(run, 1000, cutoff=self.now - 90), 0)
        self.assertTrue(old[0].exists())
        self.assertTrue(all(path.exists() for path in new))

    def test_sustained_pressure_compacts_only_old_completed_routine_families(self):
        old = self.make_run("old", 900)
        recent = [self.make_run("recent1", 700), self.make_run("recent2", 500)]
        pinned = self.make_run("pinned", 800)
        active = self.make_run("active")
        self.write(pinned, ".keep-evidence")
        compactable = (
            "debug/map_raw",
            "debug/blackflow/preparation",
            "debug/blackflow/recruitment",
            "BlackFlowEvidence/soul_guard_diagnostics",
        )
        for run in [old, *recent, pinned, active]:
            for family in compactable:
                for i in range(6):
                    self.write(run, f"{family}/{i}.png", age=450 - i)
        proof = [
            self.write(
                old, "BlackFlowEvidence/round-X/floor-2/recognition_overlay.png"
            ),
            self.write(old, "BlackFlowEvidence/soul_guard_diagnostics/record.json"),
            self.write(old, "BlackFlowEvidence/soul_retreat/action.png"),
            self.write(old, "debug/blackflow/complete-banner/verified.png"),
            self.write(old, "battle_observations/important.png"),
            self.write(old, "terminal_observations/settlement.png"),
            self.write(old, "outcome.json"),
            self.write(old, "final_screen.png"),
        ]
        self.assertEqual(
            prune_run(active, 999, cutoff=self.now, compact_completed=True), 0
        )
        rotate_completed(self.root, 0)
        for family in compactable:
            self.assertEqual([p.name for p in (old / family).glob("*.png")], ["5.png"])
            for run in recent:
                self.assertEqual(len(list((run / family).glob("*.png"))), 3)
            for run in (pinned, active):
                self.assertEqual(len(list((run / family).glob("*.png"))), 6)
        self.assertTrue(all(path.exists() for path in proof))

    def test_historical_duplicate_evidence_shares_bytes_and_keeps_every_path(self):
        completed = self.make_run("completed", 500)
        frames = [
            self.write(completed, f"terminal_observations/frame_{index}.png", size=8192)
            for index in range(3)
        ]
        distinct = b"y" * 8192
        frames[-1].write_bytes(distinct)
        active = self.make_run("active")
        active_frames = [
            self.write(active, f"battle_observations/frame_{index}.png", size=8192)
            for index in range(2)
        ]
        pinned = self.make_run("pinned", 500)
        self.write(pinned, ".keep-evidence", 0)
        pinned_frames = [
            self.write(pinned, f"terminal_observations/frame_{index}.png", size=8192)
            for index in range(2)
        ]
        before = managed_bytes(self.root)
        self.assertEqual(rotate_completed(self.root, 0), before - 8192)
        self.assertTrue(os.path.samefile(*frames[:2]))
        self.assertEqual(frames[1].read_bytes(), b"x" * 8192)
        self.assertEqual(frames[-1].read_bytes(), distinct)
        self.assertFalse(os.path.samefile(frames[-1], frames[0]))
        self.assertFalse(os.path.samefile(*active_frames))
        self.assertFalse(os.path.samefile(*pinned_frames))

    def test_shared_files_free_space_only_after_last_managed_link(self):
        earlier = self.make_run("earlier", 600)
        later = self.make_run("later", 500)
        first_frames, second_frames = self.add_frames(earlier), self.add_frames(later)
        second_frames[1].unlink()
        os.link(first_frames[1], second_frames[1])
        before = managed_bytes(self.root)
        after = rotate_completed(self.root, before - 48_640)
        self.assertLessEqual(after, before - 48_640)
        self.assertFalse(first_frames[1].exists())
        self.assertTrue(first_frames[0].exists())

    def test_linked_directory_is_not_followed(self):
        run = self.make_run("managed", 500)
        external = self.root / "outside"
        files = [self.write(external, f"{i}.png") for i in range(8)]
        link = run / "debug"
        try:
            if os.name == "nt":
                subprocess.run(
                    ["cmd", "/d", "/c", "mklink", "/J", str(link), str(external)],
                    capture_output=True,
                    check=True,
                )
                self.addCleanup(link.rmdir)
            else:
                link.symlink_to(external, target_is_directory=True)
                self.addCleanup(link.unlink)
        except OSError as error:
            self.skipTest(f"Directory symlinks unavailable: {error}")
        self.assertEqual(rotate_completed(self.root, 0), 0)
        self.assertTrue(all(path.exists() for path in files))
