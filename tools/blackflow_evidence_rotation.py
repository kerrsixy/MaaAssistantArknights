"""Size-based rotation for BlackFlow validation artifacts owned by the live runner."""

import gzip
import hashlib
import json
import os
import re
import shutil
import stat
import tempfile
import time
from collections import defaultdict
from pathlib import Path

MANAGED_RUN_MARKER = ".blackflow-live-run"
COMPLETED_RUN_MARKER = ".blackflow-live-run-complete"
ROTATION_RECORD = "evidence-rotation.json"
LEGACY_QUIET_SECONDS = 120
ACTIVE_QUIET_SECONDS = 90
MIN_LOG_ARCHIVE_SIZE = 1024 * 1024
# Only repeated diagnostic images are eligible for deletion. Logs and receipts can be archived losslessly.
ROUTINE_IMAGE_DIRS = (
    "debug/battle",
    "debug/blackflow/recruitment",
    "debug/blackflow/preparation",
    "debug/blackflow/preview",
    "debug/blackflow/pause-ui",
    "debug/blackflow/life_game",
    "debug/blackflow_deployment_drag",
    "debug/blackflow_shop",
    "debug/map",
    "debug/map_raw",
    "debug/oper",
    "debug/roguelike",
    "debug/skill_ready",
    "BlackFlowEvidence/predeploy_variant",
    "BlackFlowEvidence/soul_guard_diagnostics",
    "BlackFlowEvidence/account_refresh",
)
# Second pass under sustained pressure. Keep recent rounds, dedicated battle and
# settlement evidence, map dossiers, account proofs and actual soul actions.
COMPACT_COMPLETED_IMAGE_DIRS = (
    "debug/battle",
    "debug/blackflow/life_game",
    "debug/blackflow/preparation",
    "debug/blackflow/recruitment",
    "debug/map",
    "debug/map_raw",
    "debug/roguelike",
    "debug/skill_ready",
    "BlackFlowEvidence/soul_guard_diagnostics",
)
FULL_CONTEXT_RECENT_RUNS = 2
IMAGE_EXTENSIONS = frozenset({".png", ".jpg", ".jpeg"})
FULL_CONTEXT_BATTLE_STAGES = frozenset({"光荣远征", "永无安宁"})
BATTLE_SAMPLE_NAME = re.compile(r"battle_(\d+)_frame_(\d+)\.png")


def _ordinary_stat(path):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return None
    if stat.S_ISLNK(info.st_mode) or (
        getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    ):
        return None
    return info


def _regular_file(path):
    info = _ordinary_stat(path)
    return info if info and stat.S_ISREG(info.st_mode) else None


def _plain_directory(path):
    info = _ordinary_stat(path)
    return bool(info and stat.S_ISDIR(info.st_mode))


def _file_signature(info):
    return (
        None
        if info is None
        else (info.st_dev, info.st_ino, info.st_mtime_ns, info.st_size)
    )


def _files(directory):
    if not _plain_directory(directory):
        return
    for root, dirs, names in os.walk(directory):
        root = Path(root)
        dirs[:] = [name for name in dirs if _plain_directory(root / name)]
        for name in names:
            path = root / name
            info = _regular_file(path)
            if info is not None:
                yield path, info


def artifact_bytes(directory, *, seen_links=None):
    if seen_links is None:
        seen_links = set()
    size = 0
    for _, info in _files(directory):
        if info.st_nlink > 1 and info.st_ino:
            identity = info.st_dev, info.st_ino
            if identity in seen_links:
                continue
            seen_links.add(identity)
        size += info.st_size
    return size


def managed_runs(root):
    return [
        path
        for path in root.iterdir()
        if _plain_directory(path) and _regular_file(path / MANAGED_RUN_MARKER)
    ]


def managed_bytes(root, *, exclude=None):
    seen_links = set()
    return sum(
        artifact_bytes(run, seen_links=seen_links)
        for run in managed_runs(root)
        if run != exclude
    )


def _completion_time(run, now):
    complete = _regular_file(run / COMPLETED_RUN_MARKER)
    if complete:
        return complete.st_mtime
    # Old runs did not mark cleanup completion. Require both final writes and
    # allow a quiet period so a legacy writer can finish saving its callbacks.
    outcome = _regular_file(run / "outcome.json")
    callbacks = _regular_file(run / "callbacks.jsonl") or _regular_file(
        run / "callbacks.jsonl.gz"
    )
    if not outcome or not callbacks:
        return None
    latest = max(outcome.st_mtime, callbacks.st_mtime)
    return latest if now - latest >= LEGACY_QUIET_SECONDS else None


def _within_plain_run(run, path):
    parent = path.parent
    while parent != run and run in parent.parents:
        if not _plain_directory(parent):
            return False
        parent = parent.parent
    return parent == run and _plain_directory(run)


def _rotation_candidates(run, cutoff, *, compact_completed):
    groups = defaultdict(list)
    directories = (
        COMPACT_COMPLETED_IMAGE_DIRS if compact_completed else ROUTINE_IMAGE_DIRS
    )
    for name in directories:
        directory = run / name
        if not _within_plain_run(run, directory):
            continue
        for path, info in _files(directory):
            if path.suffix.lower() not in IMAGE_EXTENSIONS:
                continue
            group = name
            if name == "BlackFlowEvidence/account_refresh":
                group = (name, path.relative_to(directory).parts[0])
            groups[group].append((info.st_mtime_ns, path, info))

    candidates = []
    first = 0 if compact_completed else 1
    recent = 1 if compact_completed else 2
    for captures in groups.values():
        captures.sort()
        candidates.extend(
            item for item in captures[first:-recent] if item[2].st_mtime < cutoff
        )
    candidates.sort()
    return candidates


def _record_rotation(run, count, size):
    if not count:
        return
    path = run / ROTATION_RECORD
    previous = {}
    if _regular_file(path):
        try:
            saved = json.loads(path.read_text(encoding="utf-8"))
            if isinstance(saved, dict):
                previous = {
                    key: value for key, value in saved.items() if type(value) is int
                }
        except (OSError, ValueError):
            pass
    updated = {
        "diagnostic_images_removed": previous.get("diagnostic_images_removed", 0)
        + count,
        "diagnostic_bytes_unlinked": previous.get("diagnostic_bytes_unlinked", 0)
        + size,
        "last_rotation_unix": time.time(),
    }
    temporary = run / f".rotation-{os.getpid()}.tmp"
    try:
        with temporary.open("x", encoding="utf-8") as stream:
            json.dump(updated, stream)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def _battle_sample_candidates(run, cutoff):
    folder = run / "battle_observations"
    ledger = folder / "observations.jsonl"
    if not _within_plain_run(run, ledger) or not _regular_file(ledger):
        return []

    protected_stages = FULL_CONTEXT_BATTLE_STAGES
    outcome_path = run / "outcome.json"
    if _regular_file(outcome_path):
        try:
            outcome = json.loads(outcome_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            outcome = None
        if (
            isinstance(outcome, dict)
            and outcome.get("native_game_pass") is False
            and type(outcome.get("fresh_exploration_starts")) is int
            and outcome["fresh_exploration_starts"] == 0
            and type(outcome.get("assisted_roster_restorations")) is int
            and outcome["assisted_roster_restorations"] > 0
        ):
            protected_stages = FULL_CONTEXT_BATTLE_STAGES - {"永无安宁"}

    groups = defaultdict(list)
    seen = set()
    try:
        with ledger.open(encoding="utf-8") as records:
            for line in records:
                record = json.loads(line)
                if not isinstance(record, dict):
                    return []
                relative = record.get("path")
                if not isinstance(relative, str):
                    continue
                parent, _, name = relative.replace("\\", "/").rpartition("/")
                match = BATTLE_SAMPLE_NAME.fullmatch(name)
                if parent != folder.name or match is None:
                    continue
                if name in seen:
                    return []
                seen.add(name)
                stage = record.get("stage")
                protected = (
                    not isinstance(stage, str)
                    or not stage
                    or stage in protected_stages
                    or record.get("classification") not in ("unknown", "battle")
                    or record.get("final_idle_poll") is not False
                    or record.get("independent_fresh_capture_confirmed") is True
                )
                groups[match[1]].append((int(match[2]), name, protected))
    except (OSError, ValueError):
        return []

    candidates = []
    for frames in groups.values():
        frames.sort()
        # Keep the original opening and finish as well as periodic context.
        # The complete ledger makes these positions stable across rotations.
        for index, (_, name, protected) in enumerate(frames[2:-3], start=2):
            if protected or index % 6 == 0:
                continue
            path = folder / name
            info = _regular_file(path)
            if info and info.st_mtime < cutoff:
                candidates.append((info.st_mtime_ns, path, info))
    return sorted(candidates)


def prune_run(run, target_bytes, *, cutoff, compact_completed=False, sample_battles=False):
    """Remove only excess known diagnostic images; retain proof files in place."""
    if not _plain_directory(run) or not _regular_file(run / MANAGED_RUN_MARKER):
        return 0
    if (run / ".keep-evidence").exists():
        return 0
    if (compact_completed or sample_battles) and _completion_time(run, time.time()) is None:
        return 0
    count = 0
    unlinked = 0
    candidates = (
        _battle_sample_candidates(run, cutoff)
        if sample_battles
        else _rotation_candidates(run, cutoff, compact_completed=compact_completed)
    )
    for _, path, before in candidates:
        if unlinked >= target_bytes:
            break
        if not _within_plain_run(run, path):
            continue
        current = _regular_file(path)
        if current is None or (
            current.st_dev,
            current.st_ino,
            current.st_mtime_ns,
            current.st_size,
        ) != (before.st_dev, before.st_ino, before.st_mtime_ns, before.st_size):
            continue
        try:
            path.unlink()
        except FileNotFoundError:
            continue
        except PermissionError:
            continue  # Windows can hold a screenshot open in the viewer.
        count += 1
        unlinked += current.st_size
    _record_rotation(run, count, unlinked)
    return count


def _archive_large_logs(run):
    """Archive completed traces and callback receipts after a lossless check."""
    if (run / ".keep-evidence").exists():
        return False
    changed = False
    for relative in (
        "debug/asst.bak.log",
        "debug/asst.log.bak",
        "debug/asst.log",
        "callbacks.jsonl",
    ):
        source = run / relative
        if not _within_plain_run(run, source):
            continue
        original = _regular_file(source)
        if original is None or original.st_size < MIN_LOG_ARCHIVE_SIZE:
            continue
        archive = source.with_name(f"{source.name}.gz")
        if archive.exists() or shutil.disk_usage(run).free <= original.st_size * 2:
            continue
        temporary = None
        try:
            with tempfile.NamedTemporaryFile(
                dir=source.parent, prefix=".asst-compress-", delete=False
            ) as stream:
                temporary = Path(stream.name)
                with (
                    source.open("rb") as native,
                    gzip.GzipFile(
                        fileobj=stream, mode="wb", compresslevel=3, mtime=0
                    ) as compressed,
                ):
                    shutil.copyfileobj(native, compressed)
            if temporary.stat().st_size >= original.st_size:
                continue
            with source.open("rb") as native, gzip.open(temporary, "rb") as decoded:
                if (
                    hashlib.file_digest(native, "sha256").digest()
                    != hashlib.file_digest(decoded, "sha256").digest()
                ):
                    continue
            if _file_signature(_regular_file(source)) != _file_signature(original):
                continue
            os.utime(temporary, ns=(original.st_atime_ns, original.st_mtime_ns))
            # Link only into a new name. Another rotator may already own it.
            os.link(temporary, archive)
            source.unlink()
            changed = True
        except OSError:
            continue
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    return changed


def _link_identical_observations(run):
    """Keep old receipt paths and preserve each distinct image once on disk."""
    if (run / ".keep-evidence").exists():
        return False
    changed = False
    for name in ("terminal_observations", "battle_observations"):
        folder = run / name
        if not _plain_directory(folder):
            continue
        by_size = defaultdict(list)
        for path in sorted(folder.glob("*.png")):
            original = _regular_file(path)
            if original and original.st_size > 0:
                by_size[original.st_size].append((path, _file_signature(original)))
        for same_size in by_size.values():
            if len(same_size) < 2:
                continue
            first = {}
            for path, signature in same_size:
                try:
                    with path.open("rb") as source:
                        digest = hashlib.file_digest(source, "sha256").digest()
                    if _file_signature(_regular_file(path)) != signature:
                        continue
                    canonical, canonical_signature = first.setdefault(
                        digest, (path, signature)
                    )
                    if signature[:2] == canonical_signature[:2]:
                        continue
                    if _file_signature(_regular_file(canonical)) != canonical_signature:
                        continue
                    with tempfile.TemporaryDirectory(
                        dir=folder, prefix=".evidence-link-"
                    ) as staging:
                        replacement = Path(staging) / path.name
                        os.link(canonical, replacement)
                        if _file_signature(_regular_file(path)) != signature:
                            continue
                        os.replace(replacement, path)
                    changed = True
                except OSError:
                    continue
    return changed


def rotate_completed(root, target_bytes, *, exclude=None):
    """Reclaim space from the oldest completed run with excess diagnostic images."""
    size = managed_bytes(root)
    if size <= target_bytes:
        return size
    now = time.time()
    complete = []
    for run in managed_runs(root):
        if run == exclude:
            continue
        finished = _completion_time(run, now)
        if finished is not None:
            complete.append((finished, run))
    complete.sort()
    for _, run in complete:
        if _archive_large_logs(run):
            size = managed_bytes(root)
        if size > target_bytes and _link_identical_observations(run):
            size = managed_bytes(root)
        if size > target_bytes and prune_run(run, size - target_bytes, cutoff=now):
            # A shared inode may still occupy space through another run's link.
            size = managed_bytes(root)
        if size <= target_bytes:
            break
    for sample_battles in (False, True):
        for _, run in complete[:-FULL_CONTEXT_RECENT_RUNS]:
            if size <= target_bytes:
                return size
            if prune_run(
                run,
                size - target_bytes,
                cutoff=now,
                compact_completed=True,
                sample_battles=sample_battles,
            ):
                size = managed_bytes(root)
    return size
