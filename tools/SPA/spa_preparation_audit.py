"""Offline preparation audit: observed counts, review candidates and explicit guard violations.

Accepts observe_live.py events.jsonl and optional native asst.log files. Sources
are deliberately kept separate: a journal and native log often describe the
same input. No device input, OCR or inferred victory is performed.
"""

import argparse
from collections import Counter, defaultdict
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re

from audit_action_timing import audit_lines as audit_plugin_timing


NATIVE_CALLBACK = re.compile(
    r"^\[([^]]+)\].*?\[Px(\d+)\]\[Tx(\d+)\].*?"
    r"Assistant::append_callback \| (SubTask\w+) (\{.*\})$"
)
CATEGORIES = {
    "SPAEquipmentInventoryInspected": "equipment_discovery_passes",
    "SPAAutomationEquipmentInventoryObserved": "equipment_inventory_receipts",
    "SPAEquipmentInventoryScan": "equipment_target_searches",
    "SPAAutomationShopScan": "shop_offer_scans",
    "SPAAutomationPrimaryPactSelected": "primary_pact_selection_changes",
    "SPARegisteredFormationObserved": "field_registrations",
    "SPASpatialGridSnapshotRefreshed": "grid_snapshot_refreshes",
    "SPAFieldGridBootstrapObserved": "field_bootstrap_passes",
    "SPABoardRegistration": "board_registrations",
    "SPAHeldOperatorIdentity": "held_identity_checks",
    "SPABenchSourceVerified": "bench_identity_receipts",
    "SPADeployedPoseObserved": "deployed_pose_receipts",
    "SPAFieldFacingObserved": "field_facing_observations",
    "SPAShopPurchase": "purchase_payment_receipts",
    "SPAShopRefresh": "refresh_payment_receipts",
    "SPAAutomationPurchaseReconciled": "operator_purchase_reconciliations",
    "SPAShopEquipmentPurchaseReconciled": "equipment_purchase_reconciliations",
    "SPASaleInputIssued": "sale_input_receipts",
    "SPASaleVerified": "sale_payment_receipts",
    "SPAAutomationSaleReconciled": "sale_reconciliations",
    "SPAAutomationDeploymentDecision": "deployment_decisions",
    "SPADeploymentVerified": "deployment_verification_receipts",
    "SPAAutomationDeploymentReconciled": "deployment_reconciliations",
    "SPAReplacementDecision": "replacement_decisions",
    "SPAReplacementReconciled": "replacement_reconciliations",
    "SPAShopExpandedForPreparation": "shop_preparation_expansion_receipts",
    "SPAShopExpandedForDeployment": "shop_deployment_visibility_receipts",
    "SPAShopRestoredBeforeTransaction": "shop_transaction_restoration_receipts",
    "SPAShopCollapsed": "shop_collapse_receipts",
    "SPASpatialOrientationReconciled": "spatial_transaction_reconciliations",
    "SPASpatialOrientationDeferred": "spatial_transaction_deferrals",
    "SPAJointPreparationDeadline": "preparation_deadline_deferrals",
}
WORK_EVENTS = {
    "SPAEquipmentInventoryInspected", "SPAFieldGridBootstrapObserved",
    "SPASpatialGridSnapshotRefreshed", "SPAAutomationDeploymentDecision",
    "SPAReplacementDecision",
}
MUTATIONS = {
    "SPAShopPurchase", "SPAShopEquipmentPurchase", "SPAAutomationPurchaseReconciled",
    "SPAShopEquipmentPurchaseReconciled", "SPASaleVerified", "SPAAutomationSaleReconciled",
    "SPADeploymentVerified", "SPAAutomationDeploymentReconciled", "SPAReplacementReconciled",
    "SPAPromotionReconciled", "SPAAutomationEquipmentReconciled", "SPAShopRefresh",
    "SPAShopUpgradeReconciled", "SPASpatialOrientationReconciled", "SPARoundStarted",
}
LAYOUT_INVALIDATORS = {
    "SPADeploymentVerified", "SPAAutomationDeploymentReconciled", "SPAReplacementReconciled",
    "SPAPromotionReconciled", "SPAAutomationEquipmentReconciled", "SPASpatialOrientationReconciled",
    "SPASpatialOrientationPending", "SPADeploymentReconciliationRequired", "SPAPromotionReconciliationRequired",
}
LIMITATIONS = [
    "Each source is audited separately; overlapping native logs and journals must not be added as unique inputs.",
    "Receipts, plans and reconciliations are separate counters, not distinct physical actions.",
    "Missing timestamps do not imply zero duration. Native plugin times include recognition/waits and can overlap.",
    "Preparation timing begins at the first scheduling receipt and ends at observed combat. Phase intervals are attributed between receipts, not scoped plugin timers.",
    "Known round/run context is inherited only within a source/process. Unknown context is reported explicitly.",
    "Positive funds and affordable offers do not prove a useful purchase exists; shopping-order findings need review.",
    "Missing capacity/deadline data remains unknown; grey cards alone are never interpreted as capacity evidence.",
    "Repeated discovery is a candidate, not proof of waste: external changes and unlogged invalidations may exist.",
    "Registered grid snapshots with fresh_identity_probes=false are not classified as full identity scans.",
    "Shop visibility receipts do not cover every native toggle; no collapse count is inferred from coordinates.",
    "Moving a unit before replacing it is a review candidate. The new geometry may enable the replacement.",
    "Same-round temporary recruits are review candidates. Their gross payment excludes later sales, acquisition effects, and other benefits.",
    "Replacement timings measure decision-to-reconciliation wall time for one paired transaction. They do not measure controller input alone.",
    "Receiver findings link payments to missing same-round placement receipts. One payment can appear under multiple receivers, and later value and tile legality remain unknown.",
    "A free reward hand is inferred from three resolved 0-cost operator quotes. A spending receipt can establish the action order, but does not prove the reward popup state on its own.",
    "Durability and pact deltas compare the first verified preparation frames of consecutive rounds in the same execution. They are net changes, not attribution to an operator or a battle-only effect.",
    "Reward ranks come from the planner. A matching receipt confirms selection, and a final registered layout confirms a named body, without attributing later damage or layers to that choice.",
    "The battle peak is a sampled HUD value. It can include temporary layers and does not establish the retained layer count.",
    "Egir links are a pre-battle projection. A saved sample at zero resolved enemies can establish an opening HUD change, without proving that the projected targets were consumed.",
    "Lane firepower remains a basic-attack model, even when scored from registered final positions. Next-round durability is a separate HUD observation.",
    "Solo leak badge samples give a lower bound. The badge can vanish at the end of a wave, and leak count is separate from durability loss.",
]


def number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def valid_round(value):
    return isinstance(value, int) and not isinstance(value, bool) and value > 0


def parse_lines(lines, native=False):
    records, malformed = [], 0
    for line_number, line in enumerate(lines, 1):
        if not line.strip():
            continue
        match = NATIVE_CALLBACK.search(line) if native else None
        if native and not match:
            continue
        try:
            raw = json.loads(match[5] if native else line)
            if not isinstance(raw, dict):
                raise ValueError("event must be an object")
            body = raw if native or "what" in raw else raw.get("details", {})
            if not isinstance(body, dict):
                raise ValueError("callback body must be an object")
            details = body.get("details", {})
            if not isinstance(details, dict):
                raise ValueError("callback details must be an object")
        except (ValueError, TypeError):
            malformed += 1
            continue
        stamp = match[1] if native else raw.get("timestamp", raw.get("time"))
        try:
            stamp = datetime.fromisoformat(stamp) if isinstance(stamp, str) else None
        except ValueError:
            stamp = None
        records.append({
            "line": line_number, "what": body.get("what", ""), "details": details,
            "execution_id": body.get("run_execution_id"),
            "timestamp": stamp, "process": match[2] if native else "journal",
            "native_line": line if native else None,
        })
    return records, malformed


def free_reward_quotes(offers):
    if not isinstance(offers, list):
        return None
    quotes = [
        offer for offer in offers
        if isinstance(offer, dict) and offer.get("catalog_match") is True
    ]
    if len(quotes) != 3 or any(
        offer.get("is_equipment") is True
        or type(offer.get("price")) is not int
        or offer["price"] != 0
        or type(offer.get("slot")) is not int
        or not isinstance(offer.get("name"), str)
        or not offer["name"]
        for offer in quotes
    ):
        return None
    by_slot = {offer["slot"]: offer["name"] for offer in quotes}
    return by_slot if set(by_slot) == {0, 1, 2} else None


def preparation_timing(execution_id, milestones):
    first = next((i for i, event in enumerate(milestones) if event["what"] == "SPAPreparationSchedulingObserved"), None)
    started = next((i for i, event in enumerate(milestones) if event["what"] == "SPARoundStarted"), None)
    first_scheduling = milestones[first] if first is not None else None
    battle = milestones[started] if started is not None else None
    duration = None
    by_phase = {}
    if first is not None and started is not None and first < started:
        window = milestones[first:started + 1]
        stamps = [event["timestamp"] for event in window]
        if all(stamps) and len({stamp.utcoffset() is None for stamp in stamps}) == 1 and stamps == sorted(stamps):
            totals = defaultdict(float)
            for index, event in enumerate(window[:-1]):
                phase = event["details"].get("phase")
                totals[phase if isinstance(phase, str) and phase else "unknown"] += (
                    stamps[index + 1] - stamps[index]
                ).total_seconds()
            by_phase = {phase: round(seconds, 3) for phase, seconds in totals.items()}
            duration = round((stamps[-1] - stamps[0]).total_seconds(), 3)
    funds = battle["details"].get("funds_before") if battle else None
    return {
        "run_execution_id": execution_id,
        "first_scheduling_line": first_scheduling["line"] if first_scheduling else None,
        "battle_started_line": battle["line"] if battle else None,
        "seconds_to_observed_battle": duration,
        "observed_phase_seconds": by_phase,
        "caller_funds_before_battle": funds if number(funds) and funds >= 0 else None,
    }


def audit_beacon_contacts(records):
    contacts = []
    unresolved, cancelled, deferred = {}, {}, {}
    for record in records:
        what = record["what"]
        if what not in (
            "SPABeaconContactObserved",
            "SPABeaconUseUnchanged",
            "SPABeaconUseDeferred",
            "SPABeaconRosterReconciled",
        ):
            continue
        data = record["details"]
        execution, round_number = record["execution_id"], data.get("round")
        if (
            not isinstance(execution, str)
            or not execution
            or not valid_round(round_number)
        ):
            continue
        key = (record["process"], execution, round_number)
        if what == "SPABeaconUseDeferred":
            recipient = data.get("recipient")
            if (
                data.get("recipient_unverified_before_contact") is True
                and data.get("alternate_recipient_review_allowed") is True
                and isinstance(recipient, str)
                and recipient
                and key not in unresolved
            ):
                deferred[key] = (recipient, record["line"])
            continue
        if what == "SPABeaconContactObserved":
            recipient = data.get("recipient")
            if not isinstance(recipient, str) or not recipient:
                continue
            previous = cancelled.pop(key, None)
            preflight = deferred.pop(key, None)
            target_input = data.get("target_input_acknowledged")
            contact = {
                "run_execution_id": execution,
                "round": round_number,
                "recipient": recipient,
                "line": record["line"],
                "anchor_x": data.get("recipient_anchor_x"),
                "target_input_acknowledged": target_input
                if type(target_input) is bool
                else None,
                "release_acknowledged": data.get("release_acknowledged") is True,
                "preview_cancellation_observed": data.get("recipient_preview_cancelled")
                is True,
                "alternate_after_unchanged_line": (
                    previous["settlement_line"]
                    if previous and previous["recipient"] != recipient
                    else None
                ),
                "alternate_after_preflight_line": (
                    preflight[1] if preflight and preflight[0] != recipient else None
                ),
                "settlement": "unresolved",
                "settlement_line": None,
            }
            contacts.append(contact)
            unresolved[key] = contact
            continue
        contact = unresolved.get(key)
        if not contact:
            continue
        recipient = data.get(
            "consumed_operator" if what == "SPABeaconRosterReconciled" else "recipient"
        )
        if recipient != contact["recipient"]:
            continue
        contact["settlement"] = (
            "consumed" if what == "SPABeaconRosterReconciled" else "unchanged"
        )
        contact["settlement_line"] = record["line"]
        del unresolved[key]
        if (
            contact["settlement"] == "unchanged"
            and contact["preview_cancellation_observed"]
            and contact["release_acknowledged"]
            and contact["target_input_acknowledged"] is False
            and data.get("alternate_recipient_review_allowed") is True
        ):
            cancelled[key] = contact
    return contacts


def audit_round_outcomes(records):
    """Compare combat samples with the HUD before and after the same observed round."""
    preparation, last_preparation, battles = {}, {}, {}
    projected_layouts, registered_layouts = {}, {}
    egir_proposals, egir_fields = {}, {}
    authorizations, paid_refreshes = {}, defaultdict(list)
    swaps, shopping_reinforcement_windows = defaultdict(list), defaultdict(list)
    preparation_rounds, pending_rewards = {}, {}
    rewards = defaultdict(list)
    for record in records:
        data = record["details"]
        execution = record["execution_id"]
        if not isinstance(execution, str) or not execution:
            continue
        run = (record["process"], execution)
        what = record["what"]
        round_number = data.get("round")
        if what == "SPAObservation" and data.get("round_known") is True and valid_round(round_number):
            if data.get("page") == "preparation":
                preparation_rounds[run] = round_number
            elif preparation_rounds.get(run) != round_number:
                preparation_rounds.pop(run, None)
        if what == "SPAPromotionSelectionIssued" and round_number is None:
            # Older callbacks omitted the round. Only inherit a verified, still-open preparation.
            round_number = preparation_rounds.get(run)
        if not valid_round(round_number):
            continue
        key = (*run, round_number)
        if key not in battles and what == "SPAPromotionSelectionIssued":
            selected, ranking = data.get("name"), data.get("ranking")
            if data.get("free_selection") is True and isinstance(selected, str) and selected and isinstance(ranking, list):
                choices = [
                    {"name": item["name"], "score": item["score"]}
                    for item in ranking if isinstance(item, dict) and isinstance(item.get("name"), str)
                    and type(item.get("score")) is int
                ]
                if any(item["name"] == selected for item in choices):
                    pending_rewards[key] = (record, choices)
        elif key not in battles and what == "SPAPromotionReconciled":
            pending = pending_rewards.pop(key, None)
            if pending:
                issued, choices = pending
                requested = issued["details"]
                identity = ("source", "name", "beacon_reward", "pact_recruitment", "tactical_synthesis_reward")
                if all(requested.get(field) == data.get(field) for field in identity):
                    rewards[key].append({
                        "choice_line": issued["line"], "receipt_line": record["line"],
                        "source": data.get("source"), "selected": data["name"], "ranking": choices,
                        "beacon_reward": data.get("beacon_reward") is True,
                        "pact_recruitment": data.get("pact_recruitment") is True,
                        "tactical_synthesis_reward": data.get("tactical_synthesis_reward") is True,
                    })
        if key not in battles and what == "SPAReplacementReconciled":
            incoming, outgoing = data.get("incoming"), data.get("outgoing")
            if all(isinstance(name, str) and name for name in (incoming, outgoing)) and incoming != outgoing:
                swaps[key].append({"line": record["line"], "incoming": incoming, "outgoing": outgoing})
        if key not in battles and what == "SPAOwnedReinforcementWindowUsed" and data.get("bench_full") is False:
            funds = data.get("funds_before_field_work")
            if type(funds) is int and funds > 0:
                shopping_reinforcement_windows[key].append({"line": record["line"], "funds": funds,
                                           "candidate": data.get("preferred_owned_candidate")})
        if what == "SPAObservation" and data.get("page") == "preparation" and data.get("round_known") is True:
            if key not in battles:
                preparation.setdefault(key, record)
                last_preparation[key] = record
        elif key not in battles and what == "SPAEgirFormationPlanned":
            egir_proposals[key] = {
                "line": record["line"], "found": data.get("found"), "core": data.get("core"),
                "chain": data.get("chain"), "changed_units": data.get("changed_units"),
            }
        elif key not in battles and what == "SPAEgirFormationAnalysis":
            egir_fields.pop(key, None)
            if data.get("input_complete") is True and data.get("pact_active_by_member_model") is True:
                egir_fields[key] = {
                    "line": record["line"], "distinct_members": data.get("distinct_egir_members"),
                    "current_output": data.get("current_output") if data.get("current_output_known") is True else None,
                    "output_role_source": data.get("output_role_source"),
                    "conditional_unique_target_layers": data.get("conditional_unique_target_layers"),
                    "conditional_sources": data.get("conditional_sources"),
                }
        elif key not in battles and what == "SPADynamicLayoutPlanned" and data.get("boss_preparation") is False:
            before = data.get("weakest_lane_attack_weight_before")
            gain = data.get("weakest_lane_attack_weight_improvement")
            if data.get("input_complete") is True and type(before) is int and type(gain) is int:
                projected_layouts[key] = {
                    "line": record["line"], "map_id": data.get("map_id"),
                    "before": before, "projected_after": before + gain, "projected_gain": gain,
                }
        elif key not in battles and what == "SPAAutomationLayoutReview":
            registered_layouts.pop(key, None)
            if (data.get("boss_preparation") is False and data.get("complete") is True
                    and data.get("vision_positions_verified") is True
                    and data.get("pose_source") == "registered_field_grid"
                    and isinstance(data.get("registered_positions"), list)
                    and isinstance(data.get("lanes"), list)):
                routes, approach_gaps, exit_gaps, covered = (
                    data.get(field) for field in ("air_template_routes", "uncovered_air_approaches",
                                                  "uncovered_air_exits", "air_waypoints_covered")
                )
                air_coverage = None
                if (all(type(value) is int for value in (routes, approach_gaps, exit_gaps, covered))
                        and routes > 0 and 0 <= approach_gaps <= routes and 0 <= exit_gaps <= routes and covered >= 0):
                    air_coverage = {
                        "template_routes": routes, "uncovered_approaches": approach_gaps,
                        "uncovered_exits": exit_gaps, "covered_waypoints": covered,
                    }
                    weakest, total = (data.get(field) for field in (
                        "weakest_air_sampled_attack_weight", "total_air_sampled_attack_weight",
                    ))
                    if type(weakest) is int and type(total) is int and 0 <= weakest <= total:
                        air_coverage.update(weakest_sampled_attack_weight=weakest, total_sampled_attack_weight=total)
                    backup_gaps = data.get("air_exits_without_backup")
                    if type(backup_gaps) is int and exit_gaps <= backup_gaps <= routes:
                        air_coverage["exits_without_backup"] = backup_gaps
                registered_layouts[key] = {
                    "line": record["line"], "map_id": data.get("map_id"),
                    "modeled_air_coverage": air_coverage,
                    "modeled_weakest_lane_attack_weight": data.get("modeled_weakest_lane_attack_weight"),
                    "positions": data["registered_positions"], "lanes": data["lanes"],
                    "registered_grid_reused": data.get("registered_grid_reused")
                    if type(data.get("registered_grid_reused")) is bool else None,
                }
        elif key not in battles and what in LAYOUT_INVALIDATORS:
            registered_layouts.pop(key, None)
            egir_fields.pop(key, None)
            authorizations.pop(key, None)
        elif key not in battles and what == "SPAAutomationBattleAuthorized" and data.get("battle_authorized") is True:
            met = data.get("static_constraints_met")
            pending = data.get("field_checkpoint_revalidation_pending")
            authorizations[key] = {
                "line": record["line"],
                "layout_source": data.get("layout_source"),
                "registered_grid_reused": data.get("registered_grid_reused")
                if type(data.get("registered_grid_reused")) is bool else None,
                "static_constraints_met": met if data.get("static_constraints_known") is True and type(met) is bool else None,
                "checkpoint_revalidation_pending": pending if type(pending) is bool else None,
            }
        elif key not in battles and what == "SPAShopRefresh" and data.get("shop_changed_verified") is True:
            price, before, after = (data.get(field) for field in ("price", "funds_before", "funds_after"))
            if all(type(value) is int for value in (price, before, after)) and 0 <= after < before <= 999 and before - after == price:
                paid_refreshes[key].append({"line": record["line"], "price": price})
        elif what == "SPARoundStarted" and key not in battles:
            preparation_rounds.pop(run, None)
            battles[key] = {
                "start": record, "samples": [],
                "last_layout_projection": projected_layouts.pop(key, None),
                "final_registered_layout": registered_layouts.pop(key, None),
                "egir_layout_proposal": egir_proposals.pop(key, None),
                "egir_field_analysis": egir_fields.pop(key, None),
                "battle_layout_authorization": authorizations.pop(key, None),
                "verified_paid_shop_refreshes": paid_refreshes.pop(key, []),
                "verified_field_swaps": swaps.pop(key, []),
                "verified_free_rewards": rewards.pop(key, []),
                "owned_reinforcement_windows_with_bench_space_and_funds": shopping_reinforcement_windows.pop(key, []),
            }
        elif what == "SPABattleSample" and key in battles:
            battles[key]["samples"].append(record)

    def read_value(record, name, maximum, pact=None):
        if record is None:
            return None
        data = record["details"]
        if pact is None:
            if data.get("life_known") is not True:
                return None
            value = data.get(name)
        else:
            layers = data.get(name)
            value = layers.get(pact) if isinstance(layers, dict) else None
        if type(value) is int and 0 <= value <= maximum:
            return {"value": value, "line": record["line"]}
        return None

    def delta(before, after):
        return after["value"] - before["value"] if before is not None and after is not None else None

    outcomes = []
    for key, battle in battles.items():
        process, execution, round_number = key
        start = battle["start"]
        preceding = preparation.get(key)
        following = preparation.get((process, execution, round_number + 1))
        if following is not None and following["line"] <= start["line"]:
            following = None
        if following is not None and any(sample["line"] >= following["line"] for sample in battle["samples"]):
            following = None
        before_life = read_value(preceding, "life", 999)
        next_life = read_value(following, "life", 999)

        samples = []
        for sample in battle["samples"]:
            data = sample["details"]
            pact = data.get("primary_pact")
            layers = data.get("primary_layers")
            if (data.get("primary_layers_source") == "battle_hud" and isinstance(pact, str) and pact
                    and type(layers) is int and 0 <= layers <= 999):
                samples.append((pact, {"value": layers, "line": sample["line"]}))
        sampled_pacts = {pact for pact, _ in samples}
        primary = next(iter(sampled_pacts)) if len(sampled_pacts) == 1 else None
        layers = [reading for _, reading in samples] if primary is not None else []
        before_layers = read_value(preceding, "pact_layers", 999, primary) if primary is not None else None
        next_layers = read_value(following, "pact_layers", 999, primary) if primary is not None else None
        egir = None
        if primary == "阿戈尔" or battle["egir_layout_proposal"] or battle["egir_field_analysis"]:
            final_layers = read_value(last_preparation.get(key), "pact_layers", 999, "阿戈尔")
            opening_layers = None
            for sample in battle["samples"]:
                data = sample["details"]
                if (data.get("battle_frame_saved") is True and data.get("enemies_resolved_known") is True
                        and type(data.get("enemies_resolved")) is int and data["enemies_resolved"] == 0
                        and data.get("enemies_total_known") is True and type(data.get("enemies_total")) is int
                        and data["enemies_total"] > 0):
                    opening_layers = read_value(sample, "pact_layers", 999, "阿戈尔")
                    if opening_layers is not None:
                        break
            egir = {
                "latest_proposal": battle["egir_layout_proposal"],
                "final_field_analysis": battle["egir_field_analysis"],
                "last_preparation_layers": final_layers,
                "opening_layers_at_zero_resolved": opening_layers,
                "observed_opening_layer_delta": delta(final_layers, opening_layers),
            }
        pending_loss = None
        leak_badge_lower_bound = None
        for sample in battle["samples"]:
            data = sample["details"]
            if data.get("battle_frame_saved") is not True:
                continue
            loss = data.get("pending_own_durability_loss")
            if type(loss) is int and 0 < loss <= 999:
                pending_loss = {"value": loss, "line": sample["line"]}
            leaked = data.get("solo_ordinary_leak_badge_count")
            # The independently read leak badge can exceed the ordinary counter.
            if (
                type(leaked) is int
                and 0 < leaked <= 999
                and (leak_badge_lower_bound is None or leaked > leak_badge_lower_bound["value"])
            ):
                leak_badge_lower_bound = {"value": leaked, "line": sample["line"]}
        layout = battle["final_registered_layout"]
        for reward in battle["verified_free_rewards"]:
            reward["selected_name_on_final_field"] = (
                any(pos.get("name") == reward["selected"] for pos in layout["positions"] if isinstance(pos, dict))
                if layout is not None else None
            )
        outcomes.append({
            "process": process, "run_execution_id": execution,
            "round": round_number, "start_line": start["line"],
            "battle_samples": len(battle["samples"]),
            "preparation_life": before_life, "next_preparation_life": next_life,
            "net_preparation_life_delta": delta(before_life, next_life),
            "pending_own_durability_loss": pending_loss,
            "solo_leak_hud_lower_bound": leak_badge_lower_bound,
            "last_layout_projection": battle["last_layout_projection"],
            "final_registered_layout": battle["final_registered_layout"],
            "egir": egir,
            "battle_layout_authorization": battle["battle_layout_authorization"],
            "verified_paid_shop_refreshes": battle["verified_paid_shop_refreshes"],
            "verified_field_swaps": battle["verified_field_swaps"],
            "verified_free_rewards": battle["verified_free_rewards"],
            "owned_reinforcement_windows_with_bench_space_and_funds":
                battle["owned_reinforcement_windows_with_bench_space_and_funds"],
            "primary_pact": primary,
            "preparation_layers": before_layers, "next_preparation_layers": next_layers,
            "retained_layer_delta": delta(before_layers, next_layers),
            "first_battle_layers": layers[0] if layers else None,
            "peak_battle_layers": max(layers, key=lambda reading: reading["value"], default=None),
            "last_battle_layers": layers[-1] if layers else None,
        })
    return outcomes


def single_owned_copy_has_deployment(details, name, deployed):
    roster = details.get("roster")
    if not isinstance(roster, list):
        return False
    entries = [member for member in roster if isinstance(member, dict) and member.get("name") == name]
    return (len(entries) == 1 and entries[0].get("form_counts_known") is True
            and type(entries[0].get("physical_copies")) is int and entries[0]["physical_copies"] == 1
            and entries[0].get("deployed") is deployed)


def audit_replacement_spending(records, source):
    rounds = {}
    for record in records:
        execution = record["execution_id"]
        details = record["details"]
        round_number = details.get("round")
        if not isinstance(execution, str) or not execution or not valid_round(round_number):
            continue
        key = (record["process"], execution, round_number)
        state = rounds.setdefault(key, {"purchases": defaultdict(list), "receivers": defaultdict(dict),
                                       "deployed": set(), "battle": None, "run_id": None,
                                       "pending_payment": None, "paid_singletons": {}, "fielded_purchases": {},
                                       "temporary_recruits": {}})
        if state["battle"]:
            continue
        if details.get("run_id"):
            state["run_id"] = details["run_id"]
        what = record["what"]
        if what == "SPARoundStarted":
            state["battle"] = record["line"]
        elif what == "SPAShopPurchase":
            state["pending_payment"] = None
            price, before, after = (details.get(key) for key in ("price", "funds_before", "funds_after"))
            name = details.get("name")
            if (details.get("promotion_verified") is False and isinstance(name, str) and name
                    and all(type(value) is int for value in (price, before, after))
                    and price > 0 and after >= 0 and before - after == price):
                state["purchases"][name].append({"line": record["line"], "price": price})
                state["pending_payment"] = (name, after)
        elif what == "SPAAutomationPurchaseReconciled":
            name = details.get("name")
            payment, state["pending_payment"] = state["pending_payment"], None
            funds = details.get("funds")
            if (isinstance(name, str) and type(funds) is int and payment == (name, funds)
                    and single_owned_copy_has_deployment(details, name, False)
                    and len(state["purchases"][name]) == 1):
                state["paid_singletons"][name] = state["purchases"][name][0]
        elif what in ("SPAReplacementReconciled", "SPAAutomationDeploymentReconciled"):
            replacement = what == "SPAReplacementReconciled"
            incoming = details.get("incoming" if replacement else "name")
            if not isinstance(incoming, str) or not incoming or (not replacement and details.get("deployed") is not True):
                continue
            state["deployed"].add(incoming)
            state["temporary_recruits"].pop(incoming, None)
            if incoming in state["paid_singletons"] and single_owned_copy_has_deployment(details, incoming, True):
                state["fielded_purchases"][incoming] = record["line"]
            if replacement:
                outgoing = details.get("outgoing")
                if not isinstance(outgoing, str):
                    continue
                deployed_line = state["fielded_purchases"].pop(outgoing, None)
                if deployed_line and single_owned_copy_has_deployment(details, outgoing, False):
                    state["temporary_recruits"][outgoing] = {
                        "deployment_line": deployed_line, "replacement_line": record["line"],
                        "replacement": incoming, "replacement_gain": details.get("planned_improvement"),
                    }
        elif (what == "SPAReplacementDeferred" and details.get("target_preview_unavailable") is True
              and details.get("receiver_grid_available") is True
              and details.get("committed_but_unreconciled") is False):
            incoming, outgoing = details.get("incoming"), details.get("outgoing")
            if not isinstance(incoming, str) or not incoming or not isinstance(outgoing, str) or not outgoing:
                continue
            positions = details.get("field_positions")
            if not isinstance(positions, list):
                continue
            receiver_points = [(point.get("x"), point.get("y")) for point in positions
                               if isinstance(point, dict) and point.get("name") == outgoing
                               and point.get("field_pose_verified") is True
                               and point.get("coordinate_frame") == "collapsed"]
            if len(receiver_points) == 1 and all(type(value) is int for value in receiver_points[0]):
                receiver = (outgoing, *receiver_points[0])
                state["receivers"][receiver].setdefault(incoming, record["line"])
    findings = []
    for (process, execution, round_number), state in rounds.items():
        if not state["battle"]:
            continue
        for name, receipts in state["temporary_recruits"].items():
            payments = state["purchases"][name]
            if len(payments) == 1:
                findings.append({
                    "kind": "paid_recruit_replaced_before_battle",
                    "source": source, "process": process, "run_id": state["run_id"],
                    "run_execution_id": execution, "round": round_number, "battle_started_line": state["battle"],
                    "name": name, "paid_quote": payments[0], **receipts, "confirmed_invariant_failure": False,
                })
        for (outgoing, x, y), rejected in state["receivers"].items():
            if len(rejected) < 2:
                continue
            unplaced = {name: [purchase for purchase in state["purchases"].get(name, ())
                               if purchase["line"] < rejected[name]]
                        for name in rejected if name not in state["deployed"]}
            unplaced = {name: purchases for name, purchases in unplaced.items() if purchases}
            if unplaced:
                findings.append({
                    "kind": "repeated_receiver_preview_after_paid_recruitment",
                    "source": source, "process": process, "run_id": state["run_id"],
                    "run_execution_id": execution, "round": round_number, "battle_started_line": state["battle"],
                    "receiver": {"name": outgoing, "x": x, "y": y}, "rejected_sources": rejected,
                    "paid_without_same_round_field_receipt": unplaced,
                    "observed_coins_paid": sum(purchase["price"] for entries in unplaced.values() for purchase in entries),
                    "confirmed_invariant_failure": False,
                })
    return findings


def audit_lines(lines, source="journal", native=False, freshness_events=20, frequent_threshold=2):
    records, malformed = parse_lines(lines, native)
    # One explicitly identified run in a source/process can name its opening
    # records too. Multi-run files retain an unknown prefix before the first ID.
    run_ids = defaultdict(set)
    for record in records:
        run = record["details"].get("run_id")
        if isinstance(run, str) and run:
            run_ids[record["process"]].add(run)
    contexts, groups, candidates, failures = {}, {}, audit_replacement_spending(records, source), []
    expiring_funds = []
    wallet_reviews = {}
    for sequence, record in enumerate(records):
        process, data, what = record["process"], record["details"], record["what"]
        if process not in contexts:
            ids = run_ids[process]
            contexts[process] = {"run": next(iter(ids)) if len(ids) == 1 else None, "round": None}
        context = contexts[process]
        explicit_run = data.get("run_id")
        if isinstance(explicit_run, str) and explicit_run and explicit_run != context["run"]:
            context.update(run=explicit_run, round=None)
        observed_round = data.get("round")
        if valid_round(observed_round) and (what != "SPAObservation" or data.get("round_known") is True):
            context["round"] = observed_round
        key = (process, context["run"], context["round"])
        if key not in groups:
            groups[key] = {
                "process": process, "run_id": context["run"], "round": context["round"],
                "counts": Counter(), "event_counts": Counter(), "first_line": record["line"],
                "last_line": record["line"], "timestamps": [], "native_lines": [],
                "explicit_duration_ms": defaultdict(list), "state": {}, "last_scans": {},
                "preparation_milestones": defaultdict(list),
                "recent_orientations": {}, "replacement_transactions": {},
                "replacement_decisions": {}, "replacement_wall_time": [],
                "mutation_epoch": 0, "shopping_work": [], "shopping_order_evidence_gaps": Counter(),
            }
        group = groups[key]
        group["last_line"] = record["line"]
        group["event_counts"][what or "callback_without_what"] += 1
        if what in CATEGORIES:
            group["counts"][CATEGORIES[what]] += 1
        if record["timestamp"]:
            group["timestamps"].append(record["timestamp"])
        if record["native_line"]:
            group["native_lines"].append(record["native_line"])
        if valid_round(observed_round):
            execution = record["execution_id"]
            execution = execution if isinstance(execution, str) else None
            if execution:
                wallet_key = (process, execution, observed_round)
                if what == "SPAAutomationShopScan":
                    wallet_reviews[wallet_key] = {"scan": record}
                elif what == "SPAAutomationPreparationDeferred":
                    witness = wallet_reviews.setdefault(wallet_key, {})
                    witness["review"] = record
                elif what == "SPAAutomationBattleAuthorized":
                    witness = wallet_reviews.setdefault(wallet_key, {})
                    witness["ready"] = record
                elif what == "SPARoundStarted":
                    witness = wallet_reviews.pop(wallet_key, {})
                    review = witness.get("review")
                    ready = witness.get("ready")
                    if review and ready and review["line"] < ready["line"]:
                        funds = ready["details"].get("funds")
                        evidence = review["details"]
                        lost, reviewed = evidence.get("round_cash_lost_if_ready"), evidence.get("funds")
                        if all(type(value) is int for value in (funds, lost, reviewed)) and 0 < funds == lost == reviewed:
                            scan = witness.get("scan")
                            quotes = scan["details"].get("offers", []) if scan and (
                                scan["line"] < review["line"] and scan["details"].get("funds") == funds
                            ) else []
                            if not isinstance(quotes, list):
                                quotes = []
                            expiring_funds.append({
                                "run_execution_id": execution, "round": observed_round, "funds": funds,
                                "review_line": review["line"], "ready_line": ready["line"],
                                "battle_started_line": record["line"], "reason": evidence.get("reason"),
                                "affordable_quotes": [
                                    {"name": item["name"], "price": item["price"],
                                     "equipment": item.get("is_equipment") is True}
                                    for item in quotes if isinstance(item, dict) and item.get("catalog_match") is True
                                    and isinstance(item.get("name"), str) and type(item.get("price")) is int
                                    and 0 <= item["price"] <= funds
                                ],
                            })
            if what in ("SPAPreparationSchedulingObserved", "SPARoundStarted"):
                group["preparation_milestones"][execution].append(record)
            if what == "SPASpatialOrientationReconciled" and (
                data.get("relocation_applied") is True or data.get("direction_input_committed") is True
            ) and isinstance(data.get("name"), str) and data["name"]:
                group["recent_orientations"][(execution, data["name"])] = record
            if what in ("SPAReplacementDecision", "SPAReplacementReconciled", "SPAReplacementDeferred"):
                incoming, outgoing = data.get("incoming"), data.get("outgoing")
                if all(isinstance(name, str) and name for name in (incoming, outgoing)):
                    pair = (execution, incoming, outgoing)
                    if what == "SPAReplacementDecision":
                        group["replacement_decisions"][pair] = record
                    else:
                        decision = group["replacement_decisions"].pop(pair, None)
                        before = decision["timestamp"] if decision else None
                        after = record["timestamp"]
                        if (what == "SPAReplacementReconciled" and before and after
                                and (before.utcoffset() is None) == (after.utcoffset() is None) and before <= after):
                            group["replacement_wall_time"].append({
                                "run_execution_id": execution, "incoming": incoming, "outgoing": outgoing,
                                "decision_line": decision["line"], "reconciled_line": record["line"],
                                "wall_ms": round((after - before).total_seconds() * 1000),
                            })
            if what == "SPAReplacementReconciled" and isinstance(data.get("outgoing"), str):
                movement = group["recent_orientations"].pop((execution, data["outgoing"]), None)
                if movement:
                    candidates.append({
                        "kind": "field_adjustment_before_replacement",
                        "source": source, "process": process, "run_id": context["run"], "round": observed_round,
                        "run_execution_id": execution, "outgoing": data["outgoing"], "incoming": data.get("incoming"),
                        "movement_line": movement["line"], "line": record["line"],
                        "movement_transaction_ms": movement["details"].get("transaction_ms"),
                        "confirmed_invariant_failure": False,
                    })
                incoming, outgoing = data.get("incoming"), data["outgoing"]
                improvement = data.get("planned_improvement")
                if incoming and isinstance(incoming, str) and number(improvement):
                    history = group["replacement_transactions"]
                    earlier = history.get((execution, outgoing, incoming))
                    if earlier and 0 < improvement <= earlier["improvement"]:
                        candidates.append({
                            "kind": "weaker_reverse_replacement", "source": source,
                            "process": process, "run_id": context["run"], "round": observed_round,
                            "run_execution_id": execution, "incoming": incoming, "outgoing": outgoing,
                            "previous_line": earlier["line"], "line": record["line"],
                            "previous_improvement": earlier["improvement"], "improvement": improvement,
                            "confirmed_invariant_failure": False,
                        })
                    history[(execution, incoming, outgoing)] = {
                        "line": record["line"], "improvement": improvement,
                    }
        for field in ("duration_ms", "elapsed_ms", "inspection_ms", "scan_ms", "planning_ms", "transaction_ms"):
            value = data.get(field)
            if number(value) and value >= 0:
                group["explicit_duration_ms"][what + "." + field].append(value)
        for field in ("fresh_title_probes", "hud_ocr_checks", "hud_cache_hits", "hud_fields_reused"):
            if what == "SPAEquipmentInventoryInspected" and number(data.get(field)) and data[field] >= 0:
                group["counts"]["inventory_" + field] += data[field]
        if what == "SPAShopExpandedForDeployment" and data.get("expanded_before_source_scan") is True:
            group["counts"]["shop_expansion_inputs_reported"] += 1
        if what == "SPAShopCollapsed" and data.get("input_issued") is True:
            group["counts"]["shop_collapse_inputs_reported"] += 1
        if what in ("SPARegisteredFormationObserved", "SPASpatialGridSnapshotRefreshed"):
            if data.get("fresh_identity_probes") is False:
                group["counts"]["grid_receipts_without_fresh_identity_probes"] += 1
            elif data.get("fresh_identity_probes") is True:
                group["counts"]["grid_receipts_with_fresh_identity_probes"] += 1

        state = group["state"]
        # Only explicit values can enable an exception or rule prerequisite.
        for field in ("funds", "bench_capacity_full", "equipment_capacity_full", "shopping_complete", "deadline_emergency"):
            value = data.get(field)
            if (field == "funds" and number(value) and value >= 0) or (field != "funds" and isinstance(value, bool)):
                state[field] = (value, sequence, record["line"])
            elif field in data:
                state.pop(field, None)
        if data.get("funds_known") is False:
            state.pop("funds", None)
        if number(data.get("funds_after")) and data["funds_after"] >= 0:
            state["funds"] = (data["funds_after"], sequence, record["line"])
        if data.get("preparation_seconds_remaining_known") is True and number(data.get("preparation_seconds_remaining")):
            state["seconds_remaining"] = (data["preparation_seconds_remaining"], sequence, record["line"])
        elif data.get("preparation_seconds_remaining_known") is False:
            state.pop("seconds_remaining", None)
        if what in ("SPAJointPreparationDeadline", "SPAJointDeploymentDeadline"):
            state["deadline_emergency"] = (True, sequence, record["line"])
        if what == "SPAAutomationPreparationDeferred":
            # Native Review handoff means no currently executable purchase.
            state["shopping_complete"] = (True, sequence, record["line"])
        if what == "SPAAutomationShopScan":
            offers = data.get("offers", [])
            prices = [offer["price"] for offer in offers if isinstance(offer, dict)
                      and offer.get("catalog_match") is True and number(offer.get("price")) and offer["price"] >= 0] if isinstance(offers, list) else []
            state["offered_prices"] = (prices, sequence, record["line"])
            names = free_reward_quotes(offers)
            if names and record["execution_id"] and valid_round(observed_round) and number(data.get("funds")):
                state["free_reward_quotes"] = ({
                    "execution_id": record["execution_id"], "names_by_slot": names, "funds": data["funds"],
                }, sequence, record["line"])
            else:
                state.pop("free_reward_quotes", None)

        def fresh(field):
            found = state.get(field)
            return found[0] if found and sequence - found[1] <= freshness_events else None

        reward = fresh("free_reward_quotes")
        if (
            reward and what in ("SPAShopUpgrade", "SPAShopRefresh")
            and reward["execution_id"] == record["execution_id"]
            and valid_round(observed_round)
            and reward["funds"] == data.get("funds_before")
            and number(data.get("funds_after"))
            and data["funds_after"] <= reward["funds"]
        ):
            candidates.append({
                "kind": "shop_action_before_free_promotion_reward",
                "source": source, "run_id": context["run"], "process": process,
                "round": observed_round, "run_execution_id": record["execution_id"],
                "offer_line": state["free_reward_quotes"][2], "line": record["line"],
                "event": what, "names_by_slot": reward["names_by_slot"],
                "funds_before": reward["funds"], "funds_after": data["funds_after"],
                "confirmed_invariant_failure": False,
            })
        if what in MUTATIONS or what in ("SPAPromotionSelectionIssued", "SPAShopUpgrade"):
            state.pop("free_reward_quotes", None)

        full_scan = what == "SPAEquipmentInventoryInspected" or what == "SPAFieldGridBootstrapObserved" or (
            what == "SPASpatialGridSnapshotRefreshed" and data.get("fresh_identity_probes") is True)
        if full_scan and context["round"] is not None:
            previous = group["last_scans"].get(what)
            completes_deferred_beacon_scan = (
                what == "SPAEquipmentInventoryInspected" and previous and previous["deferred_after_beacon"]
                and record["execution_id"] and previous["execution_id"] == record["execution_id"]
                and data.get("deferred_after_beacon") is False and data.get("detected_candidates_inspected") is True
            )
            if completes_deferred_beacon_scan:
                group["counts"]["equipment_discovery_continuations"] += 1
            elif previous:
                mutated = previous["epoch"] != group["mutation_epoch"]
                candidates.append({
                    "kind": "repeated_discovery_same_round" if mutated else "repeated_discovery_without_logged_mutation",
                    "source": source, "intervening_mutation_logged": mutated,
                    "run_id": context["run"], "round": context["round"], "process": process,
                    "event": what, "previous_line": previous["line"], "line": record["line"],
                    "previous_candidates_inspected": previous["complete"],
                    "current_candidates_inspected": data.get("detected_candidates_inspected"),
                    "confirmed_invariant_failure": False,
                })
            group["last_scans"][what] = {
                "epoch": group["mutation_epoch"], "line": record["line"], "execution_id": record["execution_id"],
                "complete": data.get("detected_candidates_inspected"),
                "deferred_after_beacon": data.get("deferred_after_beacon") is True
                and data.get("detected_candidates_inspected") is False,
            }
        if what in WORK_EVENTS:
            funds, prices, seconds = fresh("funds"), fresh("offered_prices"), fresh("seconds_remaining")
            deadline = fresh("deadline_emergency")
            group["counts"]["shopping_order_work_events_checked"] += 1
            for missing, absent in (
                ("funds", funds is None),
                ("bench_capacity", fresh("bench_capacity_full") is None),
                ("equipment_capacity", fresh("equipment_capacity_full") is None),
                ("deadline", deadline is None and seconds is None),
                ("shopping_status_or_offers", fresh("shopping_complete") is None and prices is None),
            ):
                if absent:
                    group["shopping_order_evidence_gaps"][missing] += 1
            before_shopping = (fresh("shopping_complete") is False or
                               (fresh("shopping_complete") is not True and prices and number(funds)
                                and any(price <= funds for price in prices)))
            if (number(funds) and funds > 0 and before_shopping and fresh("bench_capacity_full") is False
                    and fresh("equipment_capacity_full") is False and
                    (deadline is False or (deadline is not True and number(seconds) and seconds > 25))):
                group["shopping_work"].append({
                    "line": record["line"], "event": what, "funds": funds,
                    "seconds_remaining": seconds, "shopping_complete": fresh("shopping_complete"),
                    "prerequisite_evidence_lines": {field: state[field][2] for field in (
                        "funds", "bench_capacity_full", "equipment_capacity_full", "shopping_complete",
                        "deadline_emergency", "seconds_remaining", "offered_prices") if field in state},
                })
        # This is deliberately narrower than a performance candidate: the
        # deadline receipt itself asserts that its no-new-transaction guard
        # was bypassed. Silence or an unrelated later action is not a failure.
        if (what == "SPAJointPreparationDeadline" and number(data.get("seconds_remaining"))
                and 0 <= data["seconds_remaining"] <= 8 and data.get("new_transaction_issued") is True):
            failures.append({"kind": "deadline_guard_reports_new_transaction", "source": source,
                             "run_id": context["run"], "round": context["round"], "process": process,
                             "line": record["line"], "evidence": data, "confirmed_invariant_failure": True})
        if what in MUTATIONS or data.get("inventory_mutated") is True or data.get("board_changed") is True:
            group["mutation_epoch"] += 1
            if what in MUTATIONS:
                state.pop("shopping_complete", None)
                state.pop("offered_prices", None)
                # Purchases/equips/sales invalidate prior capacity observations.
                state.pop("bench_capacity_full", None)
                state.pop("equipment_capacity_full", None)

    result_groups = []
    for group in groups.values():
        if len(group["shopping_work"]) >= frequent_threshold:
            candidates.append({"kind": "frequent_work_before_shopping_handoff", "source": source,
                               "run_id": group["run_id"], "round": group["round"], "process": group["process"],
                               "events": group["shopping_work"], "confirmed_invariant_failure": False})
        stamps = group.pop("timestamps")
        try:
            span = (max(stamps) - min(stamps)).total_seconds() if len(stamps) >= 2 else None
        except TypeError:
            span = None  # Mixed timezone-aware/naive stamps cannot be compared.
        group["observed_span_seconds"] = span
        group["preparation_executions"] = [
            preparation_timing(execution_id, milestones)
            for execution_id, milestones in group.pop("preparation_milestones").items()
        ]
        native_lines = group.pop("native_lines")
        group["plugin_wall_time"] = audit_plugin_timing(native_lines) if native_lines else None
        group["explicit_duration_ms"] = {key: {"count": len(values), "total": sum(values), "max": max(values)}
                                         for key, values in group["explicit_duration_ms"].items()}
        group["shopping_order_prerequisites_complete_events"] = len(group.pop("shopping_work"))
        for internal in ("state", "last_scans", "mutation_epoch", "recent_orientations", "replacement_transactions",
                         "replacement_decisions"):
            group.pop(internal)
        result_groups.append(group)
    return {
        "source": source, "format": "native_log" if native else "events_jsonl",
        "parsed_events": len(records), "malformed_lines": malformed,
        "events_with_timestamp": sum(record["timestamp"] is not None for record in records),
        "by_run_round": result_groups, "round_outcomes": audit_round_outcomes(records), "candidate_issues": candidates,
        "beacon_contacts": audit_beacon_contacts(records),
        "expiring_funds_at_battle_start": expiring_funds,
        "confirmed_invariant_failures": failures, "game_success_verified": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--events", type=Path, action="append", default=[])
    parser.add_argument("--native-log", type=Path, action="append", default=[])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not args.events and not args.native_log:
        parser.error("at least one --events or --native-log is required")
    sources = []
    for path, native in [(path, False) for path in args.events] + [(path, True) for path in args.native_log]:
        content = path.read_bytes()
        audit = audit_lines(content.decode("utf-8-sig", errors="replace").splitlines(), str(path.resolve()), native)
        audit["source_sha256"] = hashlib.sha256(content).hexdigest()
        sources.append(audit)
    output = {"schema_version": 1, "sources": sources, "limitations": LIMITATIONS,
              "game_success_verified": False}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(output, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps({"output": str(args.output.resolve()), "sources": len(sources),
                      "candidate_issues": sum(len(item["candidate_issues"]) for item in sources),
                      "confirmed_invariant_failures": sum(len(item["confirmed_invariant_failures"]) for item in sources)},
                     ensure_ascii=False))


if __name__ == "__main__":
    main()
