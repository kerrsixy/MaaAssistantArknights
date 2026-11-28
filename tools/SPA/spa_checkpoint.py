"""Merge committed receipts without discarding previously observed geometry."""

import math
from pathlib import Path


def setup_pact_receipt(details: dict) -> dict:
    verified = details.get("selection_verified") is True
    availability_verified = (
        verified and details.get("availability_after_selection_verified") is True
    )
    return {
        "requested_core_pact": details.get(
            "requested_core_pact", details.get("core_pact", "")
        ),
        "core_pact": details.get("core_pact", "") if verified else "",
        "core_selection_verified": verified,
        "core_selection_mode": details.get("core_selection_mode", "explicit"),
        "provisional_core": not verified or details.get("provisional_core", False),
        "support_pacts": details.get("support_pacts", []) if verified else [],
        "disabled_pacts": details.get("disabled_pacts", [])
        if availability_verified
        else [],
        "pact_availability_verified": availability_verified,
        "setup_stage": details.get("stage", ""),
    }


def merge_receipt(previous: dict, receipt: dict) -> dict:
    if previous.get("run_id") != receipt.get("run_id"):
        return dict(receipt)
    merged = {**previous, **receipt}
    if "occupied_strategy_ids" in previous or "occupied_strategy_ids" in receipt:
        merged["occupied_strategy_ids"] = list(
            dict.fromkeys(
                previous.get("occupied_strategy_ids", [])
                + receipt.get("occupied_strategy_ids", [])
            )
        )
    return merged


def verified_boss_context(receipt: dict) -> dict:
    family = receipt.get("boss_family_name")
    if (
        receipt.get("boss_advertisement_verified") is not True
        or not isinstance(family, str)
        or not family.strip()
    ):
        return {}
    return {"boss_family_name": family, "boss_advertisement_verified": True}


def setup_context_receipt(event_name: str, details: dict) -> dict:
    """Retain verified bans/strategy independently of physical unit receipts."""
    if (
        event_name == "SPAPactAvailabilityScanned"
        and details.get("complete") is True
        and details.get("availability_after_selection_verified") is True
        and isinstance(details.get("disabled_pacts"), list)
    ):
        return {"disabled_pacts": list(details["disabled_pacts"])}
    if (
        event_name == "SPAStrategyCardSelected"
        and details.get("strategy_id")
        and (
            details.get("stage_three_verified") is True
            or details.get("joint_selection_committed") is True
        )
    ):
        return {
            "selected_strategy_id": details["strategy_id"],
            "active_instruction_id": "",
            "active_instruction_round": -1,
        }
    if (
        event_name == "SPAStrategyInstructionReconciled"
        and details.get("preparation_verified") is True
        and isinstance(details.get("active_instruction_id"), str)
        and details["active_instruction_id"]
        and type(details.get("round")) is int
        and 1 <= details["round"] <= 20
    ):
        return {
            "active_instruction_id": details["active_instruction_id"],
            "active_instruction_round": details["round"],
        }
    if (
        event_name == "SPAStrategyOccupiedObserved"
        and details.get("occupied_label_verified") is True
        and isinstance(details.get("occupied_strategy_ids"), list)
        and all(
            isinstance(value, str) and value
            for value in details["occupied_strategy_ids"]
        )
    ):
        return {
            "occupied_strategy_ids": list(
                dict.fromkeys(details["occupied_strategy_ids"])
            )
        }
    return {}


def committed_shop_level(event_name: str, details: dict) -> int | None:
    """Retain the book level from the committed upgrade, scoped to its run."""
    if event_name != "SPAShopUpgradeReconciled":
        return None
    after = details.get("shop_level_after")
    before = details.get("shop_level_before")
    if type(after) is not int or not 2 <= after <= 6:
        return None
    if before is not None:
        return after if type(before) is int and before + 1 == after else None
    return after if details.get("schedule") == "phase1_fixed" else None


def checkpoint_roster(
    state: dict, previous_pending: str = ""
) -> tuple[list[dict], str]:
    """Keep physical form counts intact, including copies awaiting synthesis."""
    roster = [
        dict(entry) for entry in state.get("roster", []) if isinstance(entry, dict)
    ]
    pending = state.get("promotion_pending", previous_pending)
    if not isinstance(pending, str):
        pending = previous_pending
    if "promotion_pending" not in state and not pending:
        # Old native purchase receipts could precede their pending marker.
        # Recover a unique ordinary three-copy source without erasing a copy.
        sources = [
            entry.get("name")
            for entry in roster
            if type(entry.get("initial_copies")) is int
            and entry["initial_copies"] > 2
            and not entry.get("elite")
            and isinstance(entry.get("name"), str)
        ]
        if len(sources) == 1:
            pending = sources[0]
    return roster, pending


def checkpoint_boss_grid(state: dict) -> dict:
    """Recover a same-round native Boss registration for live reprojection."""
    grid = state.get("registered_grid")
    round_number = state.get("round", state.get("resume_after_round"))
    map_id = state.get("resume_verified_map_id")
    if (
        not isinstance(grid, dict)
        or type(round_number) is not int
        or not 2 <= round_number <= 20
        or grid.get("round") != round_number
        or not isinstance(map_id, str)
        or not map_id
        or grid.get("map_id") != map_id
    ):
        return {}
    file = grid.get("reference_file")
    projection = grid.get("projection")
    if (
        not isinstance(file, str)
        or not Path(file).is_absolute()
        or not Path(file).is_file()
        or not isinstance(projection, list)
        or len(projection) != 9
        or any(type(value) not in (int, float) or not math.isfinite(value) for value in projection)
    ):
        return {}
    return {"resume_verified_map_id": map_id, "registered_grid": grid}


def checkpoint_field_context(state: dict, run_id: str) -> dict:
    """Carry the independent-mode map hint and any verified geometry from this round."""
    if (
        not run_id
        or state.get("run_id") != run_id
        or state.get("mode", "independent") != "independent"
    ):
        return {}
    round_number = state.get("round")
    map_id = state.get("resume_verified_map_id")
    if type(round_number) is not int or not 2 <= round_number <= 20 or not isinstance(map_id, str) or not map_id:
        return {}
    return {"resume_verified_map_id": map_id, **checkpoint_boss_grid(state)}


def checkpoint_preparation_transactions(state: dict) -> dict:
    """Carry same-run preparation reservations into an observation-only resume."""
    result = {}
    emotes_sent = state.get("joint_emotes_already_sent")
    if state.get("mode") == "joint" and type(emotes_sent) is int and 0 <= emotes_sent <= 20:
        result["joint_emotes_already_sent"] = emotes_sent
    primary = state.get("resume_primary_pact")
    round_number = state.get("round")
    if (
        state.get("mode") == "independent"
        and type(round_number) is int
        and 2 <= round_number <= 20
        and isinstance(primary, str)
        and primary.strip()
        and primary != "auto"
    ):
        result["resume_primary_pact"] = primary
    if type(state.get("beacon_recount_pending")) is bool:
        result["beacon_recount_pending"] = state["beacon_recount_pending"]
    attempted = state.get("beacon_attempted_round")
    if type(attempted) is int and (attempted == -1 or 1 <= attempted <= 20):
        result["beacon_attempted_round"] = attempted
    if "beacon_use_pending" in state:
        pending_beacon = state["beacon_use_pending"]
        if pending_beacon is None or isinstance(pending_beacon, dict):
            result["beacon_use_pending"] = pending_beacon
    strategy = state.get("selected_strategy_id")
    if isinstance(strategy, str) and strategy:
        result["selected_strategy_id"] = strategy
        instruction = state.get("active_instruction_id")
        instruction_round = state.get("active_instruction_round")
        if (
            isinstance(instruction, str)
            and instruction
            and type(instruction_round) is int
            and 1 <= instruction_round <= 20
        ):
            result["active_instruction_id"] = instruction
            result["active_instruction_round"] = instruction_round

    pact = state.get("tactical_recruitment_pending")
    round_number = state.get("tactical_recruitment_round")
    expected_funds = state.get("strategy_recruitment_expected_funds", -1)
    if (
        isinstance(pact, str)
        and type(round_number) is int
        and type(expected_funds) is int
        and (
            (not pact and round_number == 0 and expected_funds == -1)
            or (
                pact
                and 1 <= round_number <= 20
                and (
                    expected_funds == -1
                    or (
                        strategy == "band_ursus"
                        and state.get("mode") == "independent"
                        and pact == "乌萨斯"
                        and 0 <= expected_funds <= 999
                    )
                )
            )
        )
    ):
        result.update(
            tactical_recruitment_pending=pact,
            tactical_recruitment_round=round_number,
            strategy_recruitment_expected_funds=expected_funds,
        )

    pending_confirmation = state.get("promotion_confirmation_pending")
    if (
        state.get("mode") == "independent"
        and isinstance(pending_confirmation, dict)
        and pending_confirmation.get("source") == state.get("promotion_pending")
        and type(pending_confirmation.get("round")) is int
        and pending_confirmation["round"] == state.get("round")
    ):
        result["promotion_confirmation_pending"] = pending_confirmation.copy()

    if "direct_promotion_pending" in state:
        pending = state["direct_promotion_pending"]
        if pending is None:
            result["direct_promotion_pending"] = None
        elif (
            isinstance(pending, dict)
            and pending.get("equipment") == "博士投影"
            and isinstance(pending.get("operator"), str)
            and pending["operator"]
            and type(pending.get("contact_round")) is int
            and 1 <= pending["contact_round"] <= 20
            and pending.get("effect_timing")
            in ("unknown", "on_equip", "next_round_start")
            and type(pending.get("recipient_initial_form_observed")) is bool
        ):
            result["direct_promotion_pending"] = pending.copy()
    return result


def verified_lifecycle_receipt(
    events: list[dict], chain_completed_message: int = 10002
) -> dict | None:
    receipt = None
    task_id = None
    for event in events:
        envelope = event.get("details", {})
        if envelope.get("what") == "SPALifecycleCompleted":
            details = envelope.get("details", {})
            named_joint_difficulty = details.get(
                "result_joint"
            ) is True and details.get("result_difficulty_name") in (
                "标准模拟",
                "险境模拟",
                "绝境模拟",
                "终极模拟",
            )
            named_quick_mode = (
                details.get("result_joint") is False
                and details.get("result_difficulty_name") == "极速模拟"
                and not details.get("result_difficulty_known")
            )
            if (
                details.get("return_home_verified")
                and details.get("battle_seen")
                and details.get("result_text_verified")
                and details.get("result_completed", False)
                != details.get("result_interrupted", False)
                and details.get("passed_rounds_known")
                and (
                    details.get("result_difficulty_known")
                    or named_joint_difficulty
                    or named_quick_mode
                )
            ):
                receipt = details
                task_id = envelope.get("taskid")
        if (
            receipt is not None
            and event.get("message") == chain_completed_message
            and envelope.get("taskchain") == "StrongholdProtocol"
            and envelope.get("taskid") == task_id
        ):
            return receipt
    return None
