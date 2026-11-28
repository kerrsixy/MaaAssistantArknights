"""Read-only checks for deployment snapshots and Boss replay evidence."""

import argparse
import json
from collections import Counter
from pathlib import Path

from spa_preparation_audit import LAYOUT_INVALIDATORS


def audit_boss_attackers(estimate):
    """Recalculate opening intersections without using the planner's verdicts."""
    target = {
        (cell["col"], cell["row"]) for cell in estimate.get("boss_opening_cells", [])
    }
    waypoints = [
        (cell["col"], cell["row"])
        for cell in estimate.get("boss_movement_waypoints", [])
    ]
    rotations = {
        "E": lambda x, y: (x, -y),
        "S": lambda x, y: (y, x),
        "W": lambda x, y: (-x, y),
        "N": lambda x, y: (-y, -x),
    }
    attackers = []
    for unit in estimate.get("registered_field_basic_coverage", []):
        consumed = unit.get("egir_opening_consumption_risk") is True
        damage_before_marks = unit.get("basic_damage_output_before_egir_marks")
        if damage_before_marks is None and not consumed:
            damage_before_marks = unit.get("basic_damage_output")
        if unit.get("basic_damage_output") is not True and not consumed:
            continue
        col, row = unit["col"], unit["row"]
        facing = unit.get("facing")
        offsets = unit.get("basic_range_local_y_up")
        reported = unit.get("opening_basic_coverage_lower_bound")
        holds_position = unit.get("holds_position")
        reported_waypoints = unit.get("reachable_movement_waypoints_lower_bound")
        intersection = None
        computed = None
        computed_before_marks = None
        computed_waypoints = None
        if offsets is not None and (target or waypoints):
            ranges = [{(col, row)}]
            if unit.get("range_known") is True:
                directions = (facing,) if facing in rotations else rotations
                ranges = []
                for direction in directions:
                    cells = {(col, row)}
                    for offset in offsets:
                        dx, dy = rotations[direction](offset["x"], offset["y"])
                        cells.add((col + dx, row + dy))
                    ranges.append(cells)
            eligible = holds_position is True and not consumed
            if target:
                reachable = all(target & cells for cells in ranges)
                computed = eligible and reachable
                if type(damage_before_marks) is bool:
                    computed_before_marks = damage_before_marks and holds_position is True and reachable
                if len(ranges) == 1:
                    intersection = target & ranges[0]
            computed_waypoints = (
                sum(all(cell in cells for cells in ranges) for cell in waypoints)
                if eligible
                else 0
            )
        attackers.append(
            {
                "unit": unit["unit"],
                "col": col,
                "row": row,
                "facing": facing,
                "holds_position": holds_position,
                "egir_opening_consumption_risk": consumed,
                "modeled_basic_attack_weight": unit.get("modeled_basic_attack_weight"),
                "reported_opening_attack": reported,
                "recomputed_opening_attack": computed,
                "recomputed_opening_attack_before_egir_marks": computed_before_marks,
                "reported_reachable_waypoints": reported_waypoints,
                "recomputed_reachable_waypoints": computed_waypoints,
                "recomputed_overlap": (
                    [{"col": x, "row": y} for x, y in sorted(intersection)]
                    if intersection is not None
                    else None
                ),
                "coverage_disagreement": (
                    computed is not None
                    and type(reported) is bool
                    and computed != reported
                )
                or (
                    computed_waypoints is not None
                    and type(reported_waypoints) is int
                    and computed_waypoints != reported_waypoints
                ),
            }
        )
    return sorted(
        attackers,
        key=lambda unit: unit["modeled_basic_attack_weight"] or 0,
        reverse=True,
    )


def observed_solo_settlement(event, envelope, details, battle):
    """Accept a saved native result for the currently watched solo battle."""
    source = envelope.get("what")
    sources = {
        "SPARoundResultObserved": "asst::spa::RoundTaskPlugin",
        "SPALifecycleCompleted": "asst::spa::LifecycleTaskPlugin",
    }
    passed = details.get("passed_rounds")
    completed = details.get("result_completed")
    interrupted = details.get("result_interrupted")
    if (
        source not in sources
        or envelope.get("class") != sources[source]
        or envelope.get("taskchain") != "StrongholdProtocol"
        or event.get("message") != 20003
        or details.get("page") != "result"
        or details.get("round")
        != (battle["round"] if source == "SPARoundResultObserved" else 0)
        or details.get("contradictory") is not False
        or details.get("result_joint") is not False
        or details.get("battle_seen") is not True
        or details.get("result_text_verified") is not True
        or details.get("result_frame_saved") is not True
        or details.get("passed_rounds_known") is not True
        or type(passed) is not int
        or passed not in (battle["round"] - 1, battle["round"])
        or not (
            (completed is True and interrupted is False and passed == battle["round"])
            or (completed is False and interrupted is True)
        )
    ):
        return None
    return passed, completed, interrupted


def audit_boss_replays(events: list[dict]) -> list[dict]:
    """Pair final coverage, saved HUD readings and settlement within one battle."""

    def opening_cells(rows):
        if not isinstance(rows, list) or not rows:
            return None
        if any(
            not isinstance(row, dict)
            or type(row.get("col")) is not int
            or type(row.get("row")) is not int
            for row in rows
        ):
            return None
        return {(row["col"], row["row"]) for row in rows}

    advertised = {}
    reviews = {}
    egir_boss_plans = {}
    boss_preparations = set()
    active = {}
    battles = []
    for index, event in enumerate(events):
        envelope = event.get("details", {})
        execution = envelope.get("run_execution_id")
        if not isinstance(execution, str) or not execution:
            continue
        what = envelope.get("what")
        details = envelope.get("details", {})
        if (
            what == "SPABossAdvertised"
            and details.get("boss_advertisement_verified") is True
        ):
            advertised[execution] = details.get("boss_family_name")
        round_number = details.get("round")
        battle = active.get(execution)
        if what in ("SPARoundResultObserved", "SPALifecycleCompleted") and battle:
            settlement = observed_solo_settlement(event, envelope, details, battle)
            if settlement:
                passed, completed, interrupted = settlement
                battle["settlement_observations"].append(
                    {
                        "event_index": index,
                        "source": what,
                        "passed_rounds": passed,
                        "result_completed": completed,
                        "result_interrupted": interrupted,
                    }
                )
            continue
        if type(round_number) is not int or round_number < 1:
            continue
        review_key = execution, round_number
        if what == "SPABossPreparationObjectiveReviewed":
            reviews[review_key] = (index, details)
            if type(details.get("registered_board_known")) is bool:
                boss_preparations.add(review_key)
        elif what == "SPAEgirFormationPlanned" and details.get("found") is True:
            cells = opening_cells(details.get("possible_boss_cells"))
            if cells:
                egir_boss_plans[review_key] = (index, cells)
        elif what in LAYOUT_INVALIDATORS:
            reviews.pop(review_key, None)
        elif what == "SPARoundStarted":
            review = reviews.pop(review_key, None)
            plan = egir_boss_plans.pop(review_key, None)
            final_cells = (
                opening_cells(review[1].get("boss_opening_cells")) if review else None
            )
            battle = {
                "run_execution_id": execution,
                "round": round_number,
                "battle_start_event_index": index,
                "advertised_normal_boss_family": advertised.get(execution),
                "hidden_core_preparation_verified": details.get(
                    "hidden_core_preparation_verified"
                )
                is True,
                "preparation_event_index": review[0] if review else None,
                "preparation_estimate": review[1] if review else None,
                "egir_boss_plan_event_index": plan[0] if plan else None,
                "egir_boss_plan_region_mismatch": (
                    plan[1] != final_cells if plan and final_cells else None
                ),
                "boss_preparation_observed": review_key in boss_preparations,
                "saved_battle_frames": 0,
                "boss_hp_samples": [],
                "settlement_observations": [],
            }
            active[execution] = battle
            battles.append(battle)
        elif what == "SPABattleSample" and details.get("battle_frame_saved") is True:
            if (
                not battle
                or battle["round"] != round_number
                or battle["settlement_observations"]
            ):
                continue
            battle["saved_battle_frames"] += 1
            percent = details.get("boss_hp_bar_fill_percent")
            if type(percent) is int and 0 <= percent <= 100:
                battle["boss_hp_samples"].append(
                    {
                        "event_index": index,
                        "timestamp": event.get("timestamp"),
                        "percent": percent,
                    }
                )
    replays = [
        battle
        for battle in battles
        if battle["boss_hp_samples"]
        or battle["hidden_core_preparation_verified"]
        or battle["boss_preparation_observed"]
        or (battle["preparation_estimate"] or {}).get("boss_target_source")
        not in (None, "", "unknown")
    ]
    for battle in replays:
        estimate = battle["preparation_estimate"] or {}
        attackers = audit_boss_attackers(estimate)
        battle["opening_attackers_by_modeled_weight"] = attackers
        battle["opening_coverage_without_egir_marks"] = (
            sum(unit["recomputed_opening_attack_before_egir_marks"] is True for unit in attackers)
            if attackers and all(unit["recomputed_opening_attack_before_egir_marks"] is not None for unit in attackers)
            else None
        )
        battle["boss_started_without_confirmed_attack_geometry"] = (
            estimate.get("attack_geometry_confirmed") is False
            or estimate.get("registered_board_known") is False
            or (battle["boss_preparation_observed"] and not estimate)
        )
        hp = battle["boss_hp_samples"]
        battle["observed_hp_decrease_percentage_points"] = (
            hp[0]["percent"] - hp[-1]["percent"] if len(hp) >= 2 else None
        )
        outcomes = {
            (row["passed_rounds"], row["result_completed"], row["result_interrupted"])
            for row in battle["settlement_observations"]
        }
        battle["settlement_conflicting"] = len(outcomes) > 1
        battle["round_passed_at_settlement"] = (
            next(iter(outcomes))[0] == battle["round"] if len(outcomes) == 1 else None
        )
    return replays


def audit_same_round_placement_moves(events: list[dict]) -> list[dict]:
    """Pair a unique newly placed unit with its first verified planned move."""

    def verified_position(details, name):
        matches = [
            point
            for point in details.get("field_positions", [])
            if isinstance(point, dict) and point.get("name") == name
        ]
        if len(matches) != 1:
            return None
        (point,) = matches
        return point if point.get("field_pose_verified") is True else None

    deployments = {}
    planned_moves = {}
    findings = []
    for index, event in enumerate(events):
        envelope = event.get("details", {})
        what = envelope.get("what")
        details = envelope.get("details", {})
        execution = envelope.get("run_execution_id")
        round_number = details.get("round")
        if not execution or type(round_number) is not int or round_number < 1:
            continue
        key = (execution, round_number)
        if what in {"SPARoundStarted", "SPAPromotionReconciled"}:
            deployments.pop(key, None)
            planned_moves.pop(key, None)
            continue
        if what == "SPAReplacementReconciled":
            # A full-board exchange changes who occupies the receiver without
            # consuming a slot. Adopt the verified incoming identity only.
            deployments.pop(key, None)
            planned_moves.pop(key, None)
            name = details.get("incoming")
            if (
                name
                and details.get("outgoing")
                and name != details["outgoing"]
                and not details.get("pending_replacement")
            ):
                if (position := verified_position(details, name)) is not None:
                    deployments[key] = {name: (index, position, what)}
            continue
        name = details.get("name")
        if not name:
            continue
        if what == "SPAAutomationDeploymentReconciled":
            placed = deployments.setdefault(key, {})
            placed.pop(name, None)
            if (
                details.get("deployed") is True
                and details.get("population_consumed") is True
            ):
                if (position := verified_position(details, name)) is not None:
                    placed[name] = (index, position, what)
        elif what == "SPADynamicLayoutStep":
            planned_moves[key] = (index, details)
        elif what == "SPASpatialOrientationReconciled":
            planned = planned_moves.pop(key, None)
            placed = deployments.get(key, {})
            if displaced := details.get("displaced"):
                placed.pop(displaced, None)
            if (
                name not in placed
                or details.get("relocation_applied") is not True
                or details.get("population_preserved") is not True
            ):
                continue
            deployment_index, origin, source = placed.pop(name)
            destination = verified_position(details, name)
            if not planned or not destination:
                continue
            plan_index, plan = planned
            if plan.get("name") != name or plan.get("relocation") is not True:
                continue
            findings.append(
                {
                    "run_execution_id": execution,
                    "round": round_number,
                    "name": name,
                    "first_placement_source": source,
                    "deployment_event_index": deployment_index,
                    "move_plan_event_index": plan_index,
                    "move_reconciled_event_index": index,
                    "first_position": origin,
                    "moved_position": destination,
                    "planned_from_cell": [plan.get("col"), plan.get("row")],
                    "planned_to_cell": [plan.get("target_col"), plan.get("target_row")],
                    "transaction_ms": details.get("transaction_ms"),
                }
            )
    return findings


def audit_deployment_ledger(events: list[dict]) -> dict:
    contradictions = []
    uncertain_drops = []
    verified_full_fields = []
    boss_reviews = {}
    boss_preparation_failures = []
    checked_snapshots = 0
    missing_snapshots = 0
    pending_replacement = None
    for index, event in enumerate(events):
        envelope = event.get("details", {})
        what = envelope.get("what")
        details = envelope.get("details", {})
        review_key = (envelope.get("run_execution_id"), details.get("round"))
        if what == "SPABossPreparationObjectiveReviewed" and review_key[0]:
            boss_reviews[review_key] = (index, details)
        elif what in LAYOUT_INVALIDATORS or what == "SPARoundStarted":
            boss_reviews.pop(review_key, None)
        elif what == "SPABossFormationReconciliationRequired" and details.get("battle_authorized") is False:
            review_index, review = boss_reviews.pop(review_key, (None, {}))
            boss_preparation_failures.append(
                {
                    "event_index": index,
                    "run_execution_id": review_key[0],
                    "round": review_key[1],
                    "review_event_index": review_index,
                    "boss_target_source": review.get("boss_target_source"),
                    "opening_cell_count": len(review.get("boss_opening_cells", [])),
                    "registered_board_known": review.get("registered_board_known"),
                    "registered_snapshot_round": review.get("registered_snapshot_round"),
                    "opening_attackers_by_modeled_weight": audit_boss_attackers(review),
                }
            )
        if "pending_replacement" in details:
            pending_replacement = details["pending_replacement"]
        if what == "SPADeploymentReconciliationRequired":
            uncertain_drops.append({"event_index": index, **details})
        if "field_positions" not in details:
            if what == "SPAAutomationDeploymentReconciled":
                missing_snapshots += 1
            continue
        positions = details["field_positions"]
        roster = details.get("roster")
        remaining = details.get("remaining_deployment")
        if not isinstance(positions, list) or not isinstance(roster, list):
            continue
        checked_snapshots += 1
        errors = []
        if isinstance(remaining, int) and 0 <= remaining <= 8 and len(positions) > 8 - remaining:
            errors.append("More tracked field positions than the observed population")
        owned = {unit["name"]: unit for unit in roster if isinstance(unit, dict) and "name" in unit}
        counts = Counter(point.get("name") for point in positions if isinstance(point, dict))
        for name, count in counts.items():
            unit = owned.get(name)
            if unit is None or not unit.get("deployed"):
                errors.append(f"Field position has no deployed roster identity: {name}")
                continue
            copies = unit.get("initial_copies")
            physical = unit.get("physical_copies")
            elites = unit.get("elite_copies")
            if "physical_copies" in unit or "elite_copies" in unit:
                if (type(copies) is not int or copies < 0
                        or ("elite_copies" in unit and (type(elites) is not int or elites < 0))
                        or ("physical_copies" in unit and (type(physical) is not int or not 0 <= physical <= 20))):
                    errors.append(f"Invalid explicit physical form counts: {name}")
                    continue
                if "elite_copies" in unit:
                    total = copies + elites
                    if (total > 20 or bool(unit.get("elite")) != (elites > 0)
                            or ("physical_copies" in unit and physical != total)):
                        errors.append(f"Contradictory explicit physical form counts: {name}")
                        continue
                else:
                    total = physical
            else:
                # Legacy callers used initial_copies for different things.
                # Keep the old upper bound; explicit native rows are exact.
                total = copies + int(bool(unit.get("elite"))) if type(copies) is int else None
            if total is not None and count > total:
                errors.append(f"Tracked field copies exceed owned copies: {name}")
        for offset, point in enumerate(positions):
            if not isinstance(point, dict):
                errors.append("Invalid field position entry")
                continue
            if not point.get("field_pose_verified"):
                continue
            for other in positions[:offset]:
                if not isinstance(other, dict) or not other.get("field_pose_verified"):
                    continue
                if (point.get("x"), point.get("y")) == (other.get("x"), other.get("y")):
                    errors.append("Two tracked occupants share one verified field position")
        if errors:
            contradictions.append({"event_index": index, "round": details.get("round"),
                                   "what": what, "errors": errors})
        if (not errors and not pending_replacement and remaining == 0 and len(positions) == 8
                and all(isinstance(point, dict) and point.get("field_pose_verified")
                        and point.get("coordinate_frame") == "collapsed"
                        and isinstance(point.get("x"), int) and 180 <= point["x"] < 1000
                        and isinstance(point.get("y"), int) and 140 <= point["y"] < 510
                        for point in positions)):
            verified_full_fields.append({"event_index": index, "round": details.get("round")})
    return {
        "read_only": True,
        "battle_gate": False,
        "checked_snapshots": checked_snapshots,
        "missing_deployment_snapshots": missing_snapshots,
        "contradictions": contradictions,
        "uncertain_drops": uncertain_drops,
        "verified_full_field_snapshots": verified_full_fields,
        "same_round_initial_placement_moves": audit_same_round_placement_moves(events),
        "same_round_initial_placement_moves_scope": (
            "Verified moves after a unique unit enters the field in the same round. "
            "An earlier direct placement is unproven."
        ),
        "boss_replays": audit_boss_replays(events),
        "boss_preparation_failures": boss_preparation_failures,
        "stable_victory_verified": False,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("events", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    events = [json.loads(line) for line in args.events.read_text(encoding="utf-8").splitlines() if line.strip()]
    result = json.dumps(audit_deployment_ledger(events), ensure_ascii=False, indent=2)
    if args.output:
        args.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)
