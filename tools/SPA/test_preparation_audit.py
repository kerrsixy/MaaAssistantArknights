import json
import unittest

from spa_preparation_audit import audit_lines


def event(what, details=None, timestamp=None, execution_id=None):
    row = {"message": 20003, "details": {"what": what, "details": details or {}}}
    if timestamp:
        row["timestamp"] = timestamp
    if execution_id:
        row["details"]["run_execution_id"] = execution_id
    return json.dumps(row)


def native(second, kind, body, process=1):
    return (f"[2026-11-18 12:00:{second:02d}.000][INF][Px{process}][Tx2] "
            f"Assistant::append_callback | {kind} {json.dumps(body)}")


class PreparationAuditTests(unittest.TestCase):
    def test_beacon_links_alternate_only_after_an_unchanged_receipt(self):
        def record(what, execution="N12", round_number=11, **details):
            return event(
                what, {"round": round_number, **details}, execution_id=execution
            )

        contact = "SPABeaconContactObserved"
        unchanged = "SPABeaconUseUnchanged"
        settled = "SPABeaconRosterReconciled"
        cancelled = {
            "recipient": "蓝毒",
            "recipient_preview_cancelled": True,
            "target_input_acknowledged": False,
            "release_acknowledged": True,
        }
        replacement = {
            "recipient": "杰克",
            "target_input_acknowledged": True,
            "release_acknowledged": True,
        }
        first, other_run, alternate, next_round = audit_lines(
            [
                record(contact, **cancelled),
                record(
                    unchanged, recipient="蓝毒", alternate_recipient_review_allowed=True
                ),
                record(contact, execution="other", **replacement),
                record(contact, **replacement),
                record(settled, consumed_operator="蓝毒"),
                record(settled, consumed_operator="杰克"),
                record(contact, round_number=12, **replacement),
            ]
        )["beacon_contacts"]
        self.assertEqual(
            (first["settlement"], first["settlement_line"]), ("unchanged", 2)
        )
        self.assertIsNone(other_run["alternate_after_unchanged_line"])
        self.assertEqual(alternate["alternate_after_unchanged_line"], 2)
        self.assertEqual(
            (alternate["settlement"], alternate["settlement_line"]), ("consumed", 6)
        )
        self.assertIsNone(next_round["alternate_after_unchanged_line"])
        self.assertEqual(next_round["settlement"], "unresolved")

    def test_beacon_links_preflight_retry_without_counting_a_failed_contact(self):
        def record(what, round_number=8, **details):
            return event(what, {"round": round_number, **details}, execution_id="N12")

        deferred = "SPABeaconUseDeferred"
        contact = "SPABeaconContactObserved"
        failure = {
            "recipient": "陨星",
            "recipient_unverified_before_contact": True,
            "alternate_recipient_review_allowed": True,
        }
        unrelated, same_round = audit_lines(
            [
                record(deferred, **failure),
                record(contact, round_number=9, recipient="奥斯塔"),
                record(contact, recipient="奥斯塔", target_input_acknowledged=True),
                record("SPABeaconRosterReconciled", consumed_operator="奥斯塔"),
            ]
        )["beacon_contacts"]
        self.assertIsNone(unrelated["alternate_after_preflight_line"])
        self.assertEqual(same_round["alternate_after_preflight_line"], 1)
        self.assertIsNone(same_round["alternate_after_unchanged_line"])
        self.assertEqual(same_round["settlement"], "consumed")

    def test_egir_opening_evidence_requires_final_field_review_and_saved_zero_counter(self):
        def record(what, execution="N12", **details):
            return event(what, {"round": 6, **details}, execution_id=execution)

        preparation = record("SPAObservation", page="preparation", round_known=True, pact_layers={"阿戈尔": 9})
        proposal = record("SPAEgirFormationPlanned", found=True, core="幽灵鲨#3.4", chain=["幽灵鲨#3.4", "斯卡蒂"],
                          changed_units=1)
        stale_field = record("SPAEgirFormationAnalysis", input_complete=True, pact_active_by_member_model=True,
                             distinct_egir_members=3, conditional_unique_target_layers=3)
        final_field = record("SPAEgirFormationAnalysis", input_complete=True, pact_active_by_member_model=True,
                             distinct_egir_members=3, conditional_unique_target_layers=6)
        turn = record("SPASpatialOrientationReconciled")
        started = record("SPARoundStarted")
        verified_sample = {"battle_frame_saved": True, "enemies_resolved_known": True, "enemies_resolved": 0,
                           "enemies_total_known": True, "enemies_total": 7, "pact_layers": {"阿戈尔": 15}}
        unknown_counter = record("SPABattleSample", **(verified_sample | {"enemies_resolved_known": False}))
        first = record("SPABattleSample", **verified_sample)
        engaged = record("SPABattleSample", **(verified_sample | {"enemies_resolved": 1}))

        outcome, = audit_lines([
            preparation, proposal, stale_field, turn, final_field, started, unknown_counter, first, engaged,
        ])["round_outcomes"]
        egir = outcome["egir"]
        self.assertEqual(egir["latest_proposal"]["chain"], ["幽灵鲨#3.4", "斯卡蒂"])
        self.assertEqual(egir["final_field_analysis"]["conditional_unique_target_layers"], 6)
        self.assertEqual(egir["opening_layers_at_zero_resolved"], {"value": 15, "line": 8})
        self.assertEqual(egir["observed_opening_layer_delta"], 6)

        unresolved, = audit_lines([preparation, proposal, stale_field, turn, started, unknown_counter, engaged,
                                  record("SPABattleSample", execution="other", **verified_sample)])["round_outcomes"]
        self.assertIsNone(unresolved["egir"]["final_field_analysis"])
        self.assertIsNone(unresolved["egir"]["observed_opening_layer_delta"])

    def test_reports_verified_swaps_and_shop_interruptions_per_execution_and_round(self):
        def record(what, round_number=8, execution="N12", **details):
            return event(what, {"round": round_number, **details}, execution_id=execution)

        window = "SPAOwnedReinforcementWindowUsed"
        swap = "SPAReplacementReconciled"
        open_shop = {"funds_before_field_work": 5, "bench_full": False, "preferred_owned_candidate": "风丸"}
        rows = [
            record(window, round_number=7, **open_shop),
            record(window, execution="another run", **open_shop),
            record(swap, incoming="风丸", outgoing="矩"),
            record(window, **open_shop),
            record(window, funds_before_field_work=2, bench_full=True),
            record(swap, incoming="吉星", outgoing="风丸"),
            record("SPARoundStarted"),
            record(swap, incoming="星源", outgoing="吉星"),
        ]
        outcome, = audit_lines(rows)["round_outcomes"]
        self.assertEqual(outcome["verified_field_swaps"], [
            {"line": 3, "incoming": "风丸", "outgoing": "矩"},
            {"line": 6, "incoming": "吉星", "outgoing": "风丸"},
        ])
        self.assertEqual(outcome["owned_reinforcement_windows_with_bench_space_and_funds"], [
            {"line": 4, "funds": 5, "candidate": "风丸"},
        ])

    def test_links_free_reward_choices_to_receipts_and_same_round_final_layout(self):
        def record(what, round_number=8, execution="run-A", **details):
            if round_number is not None:
                details["round"] = round_number
            return event(what, details, execution_id=execution)

        def reward(what, round_number=8, execution="run-A", **changes):
            data = {"source": "蓝毒", "name": "灵知", "beacon_reward": False,
                    "pact_recruitment": False, "tactical_synthesis_reward": False}
            if what == "SPAPromotionSelectionIssued":
                data.update(free_selection=True, ranking=[
                    {"name": "灵知", "score": 1280},
                    {"name": "夜莺", "score": 930},
                    {"name": "山", "score": 580},
                ])
            return record(what, round_number, execution, **(data | changes))

        observing = record("SPAObservation", page="preparation", round_known=True)
        issued = reward("SPAPromotionSelectionIssued", round_number=None)
        receipt = reward("SPAPromotionReconciled")
        layout = record("SPAAutomationLayoutReview", boss_preparation=False, complete=True,
                        vision_positions_verified=True, pose_source="registered_field_grid",
                        registered_positions=[{"name": "灵知"}], lanes=[])
        start = record("SPARoundStarted")

        def choices(*records):
            outcome, = audit_lines(records)["round_outcomes"]
            return outcome["verified_free_rewards"]

        item, = choices(observing, issued, receipt, layout, start)
        self.assertEqual((item["choice_line"], item["receipt_line"]), (2, 3))
        self.assertEqual([row["name"] for row in item["ranking"]], ["灵知", "夜莺", "山"])
        self.assertIs(item["selected_name_on_final_field"], True)
        without_poses, = choices(observing, issued, receipt, start)
        self.assertIsNone(without_poses["selected_name_on_final_field"])
        self.assertEqual(choices(issued, receipt, layout, start), [])
        self.assertEqual(choices(observing, issued, start, receipt), [])
        self.assertEqual(choices(observing, issued, reward("SPAPromotionReconciled", execution="other"), start), [])
        self.assertEqual(choices(observing, issued, reward("SPAPromotionReconciled", round_number=9), start), [])
        self.assertEqual(choices(observing, issued, reward("SPAPromotionReconciled", source="海沫"), start), [])
        self.assertEqual(choices(observing, issued, reward("SPAPromotionReconciled", beacon_reward=True), start), [])

    def test_audits_expiring_balance_only_after_the_same_round_starts(self):
        def record(what, execution="run-A", **details):
            return event(what, {"round": 2, **details}, execution_id=execution)

        shop = record("SPAAutomationShopScan", funds=1, offers=[
            {"name": "雪祀之衣", "price": 1, "catalog_match": True, "is_equipment": True},
            {"name": "角峰", "price": 2, "catalog_match": True},
        ])
        review = record("SPAAutomationPreparationDeferred", funds=1, round_cash_lost_if_ready=1)
        ready = record("SPAAutomationBattleAuthorized", funds=1)
        start = record("SPARoundStarted")

        def balances(*rows):
            return audit_lines(rows)["expiring_funds_at_battle_start"]

        loss, = balances(shop, review, ready, start)
        self.assertEqual(loss["funds"], 1)
        self.assertEqual(loss["affordable_quotes"], [{"name": "雪祀之衣", "price": 1, "equipment": True}])
        self.assertEqual(balances(shop, review, ready), [])
        self.assertEqual(balances(shop, review, ready, record("SPARoundStarted", "run-B")), [])
        self.assertEqual(balances(shop, review, record("SPAAutomationBattleAuthorized", funds=0), start), [])
        retained = record("SPAAutomationPreparationDeferred", funds=1, round_cash_lost_if_ready=0)
        self.assertEqual(balances(shop, retained, ready, start), [])

    def test_free_promotion_hand_is_audited_before_shop_spending(self):
        offers = [
            {"catalog_match": True, "slot": slot, "name": name, "price": 0}
            for slot, name in enumerate(("贝洛内", "艾丽妮", "薇薇安娜"))
        ]

        def scan(rows=offers):
            return event("SPAAutomationShopScan", {"round": 11, "funds": 11, "offers": rows}, execution_id="run-A")

        def upgrade(execution="run-A", round_number=11):
            return event("SPAShopUpgrade", {
                "round": round_number, "funds_before": 11, "funds_after": 3,
            }, execution_id=execution)

        def issues(*rows):
            return audit_lines(rows)["candidate_issues"]

        finding, = issues(scan(), upgrade())
        self.assertEqual(finding["kind"], "shop_action_before_free_promotion_reward")
        self.assertEqual(finding["offer_line"], 1)
        self.assertEqual(finding["line"], 2)
        self.assertEqual(finding["funds_before"] - finding["funds_after"], 8)
        self.assertFalse(finding["confirmed_invariant_failure"])
        self.assertEqual(issues(scan(), upgrade("run-B")), [])
        self.assertEqual(issues(scan(), upgrade(round_number=12)), [])
        self.assertEqual(issues(scan(), event("SPAPromotionSelectionIssued", execution_id="run-A"), upgrade()), [])
        self.assertEqual(issues(scan(offers[:2] + [dict(offers[2], price=2)]), upgrade()), [])
        self.assertEqual(issues(scan(offers[:2] + [dict(offers[2], slot=1)]), upgrade()), [])

    def test_round_outcome_separates_temporary_peak_from_retained_layers(self):
        def preparation(round_number, life, layers, execution="run-A", known=True):
            return event("SPAObservation", {
                "round": round_number, "round_known": known, "page": "preparation",
                "life": life, "life_known": True, "pact_layers": {"乌萨斯": layers},
            }, execution_id=execution)

        def battle(layers, source="battle_hud"):
            return event("SPABattleSample", {
                "round": 9, "primary_pact": "乌萨斯", "primary_layers": layers,
                "primary_layers_source": source,
            }, execution_id="run-A")

        report = audit_lines([
            preparation(9, 25, 46),
            event("SPARoundStarted", {"round": 9}, execution_id="run-A"),
            battle(48), battle(162), battle(999, "other"),
            preparation(10, 1, 0, execution="run-B"),
            preparation(10, 0, 0, known=False),
            preparation(10, 23, 74),
            preparation(10, 23, 80),
        ])
        outcome, = report["round_outcomes"]
        self.assertEqual(outcome["primary_pact"], "乌萨斯")
        self.assertEqual(outcome["first_battle_layers"], {"value": 48, "line": 3})
        self.assertEqual(outcome["peak_battle_layers"], {"value": 162, "line": 4})
        self.assertEqual(outcome["last_battle_layers"], {"value": 162, "line": 4})
        self.assertEqual(outcome["next_preparation_layers"], {"value": 74, "line": 8})
        self.assertEqual(outcome["retained_layer_delta"], 28)
        self.assertEqual(outcome["net_preparation_life_delta"], -2)

    def test_round_outcome_requires_same_execution_and_next_round_evidence(self):
        round_end = event("SPARoundStarted", {"round": 14}, execution_id="run-A")
        report = audit_lines([
            round_end,
            event("SPABattleSample", {"round": 14, "primary_pact": "乌萨斯",
                                     "primary_layers": 162, "primary_layers_source": "battle_hud"},
                  execution_id="run-A"),
            event("SPAObservation", {"round": 15, "round_known": True, "page": "preparation",
                                     "life": 20, "life_known": True, "pact_layers": {"乌萨斯": 100}},
                  execution_id="run-B"),
        ])
        outcome, = report["round_outcomes"]
        self.assertEqual(outcome["peak_battle_layers"]["value"], 162)
        self.assertIsNone(outcome["retained_layer_delta"])
        self.assertIsNone(outcome["net_preparation_life_delta"])
        self.assertFalse(report["game_success_verified"])

    def test_round_end_pending_loss_is_not_a_net_loss_or_a_leak_count(self):
        report = audit_lines([
            event("SPARoundStarted", {"round": 12}, execution_id="run-A"),
            event("SPABattleSample", {"round": 12, "battle_frame_saved": True,
                                     "pending_own_durability_loss": 10}, execution_id="run-A"),
            event("SPABattleSample", {"round": 12, "battle_frame_saved": False,
                                     "pending_own_durability_loss": 99}, execution_id="run-A"),
            event("SPABattleSample", {"round": 12, "battle_frame_saved": True,
                                     "pending_own_durability_loss": 12}, execution_id="run-B"),
        ])
        outcome, = report["round_outcomes"]
        self.assertEqual(outcome["pending_own_durability_loss"], {"value": 10, "line": 2})
        self.assertIsNone(outcome["net_preparation_life_delta"])
        self.assertIsNone(outcome["solo_leak_hud_lower_bound"])
        self.assertFalse(report["game_success_verified"])

    def test_solo_leak_audit_keeps_visible_lower_bound_after_badge_disappears(self):
        def sample(leaks, resolved, *, saved=True, execution="run-A"):
            return event(
                "SPABattleSample",
                {
                    "round": 8,
                    "battle_frame_saved": saved,
                    "solo_ordinary_leak_badge_count": leaks,
                    "enemies_resolved": resolved,
                    "enemies_total": 30,
                    "enemies_resolved_known": True,
                    "enemies_total_known": True,
                    "pending_own_durability_loss": 10 if resolved == 30 else None,
                },
                execution_id=execution,
            )

        report = audit_lines(
            [
                event("SPARoundStarted", {"round": 8}, execution_id="run-A"),
                sample(6, 24),
                sample(12, 29),
                sample(0, 30),
                sample(24, 27, saved=False),
                sample(1000, 29),
                sample(20, 29, execution="run-B"),
            ]
        )
        (outcome,) = report["round_outcomes"]
        self.assertEqual(outcome["solo_leak_hud_lower_bound"], {"value": 12, "line": 3})
        self.assertEqual(
            outcome["pending_own_durability_loss"], {"value": 10, "line": 4}
        )
        self.assertIsNone(outcome["net_preparation_life_delta"])

    def test_solo_leak_badge_can_exceed_the_ordinary_counter(self):
        report = audit_lines([
            event("SPARoundStarted", {"round": 13}, execution_id="run-A"),
            event("SPABattleSample", {
                "round": 13,
                "battle_frame_saved": True,
                "solo_ordinary_leak_badge_count": 21,
                "enemies_resolved": 18,
                "enemies_total": 18,
                "enemies_resolved_known": True,
                "enemies_total_known": True,
            }, execution_id="run-A"),
            event("SPABattleSample", {
                "round": 13,
                "battle_frame_saved": True,
                "pending_own_durability_loss": 10,
            }, execution_id="run-A"),
        ])
        (outcome,) = report["round_outcomes"]
        self.assertEqual(outcome["solo_leak_hud_lower_bound"], {"value": 21, "line": 2})
        self.assertEqual(outcome["pending_own_durability_loss"], {"value": 10, "line": 3})

    def test_lane_projection_registered_formation_and_durability_have_separate_evidence(self):
        def logged(what, details, execution="run-A"):
            return event(what, {"round": 6, **details}, execution_id=execution)

        def review(weight, **details):
            return logged("SPAAutomationLayoutReview", {
                "boss_preparation": False, "complete": True, "vision_positions_verified": True,
                "pose_source": "registered_field_grid", "map_id": "m09",
                "registered_positions": [{"name": "卡达", "col": 5, "row": 3, "committed_facing": "E"}],
                "lanes": [{"lane": "terrain-entry-54", "modeled_engagement_attack_weight": weight}],
                "modeled_weakest_lane_attack_weight": weight, **details,
            })

        baseline = [
            logged("SPAObservation", {"page": "preparation", "round_known": True, "life": 26, "life_known": True}),
            logged("SPADynamicLayoutPlanned", {
                "boss_preparation": False, "input_complete": True, "map_id": "m09",
                "weakest_lane_attack_weight_before": 635, "weakest_lane_attack_weight_improvement": 400,
            }),
            review(635),
            logged("SPASpatialOrientationReconciled", {"direction_input_committed": True}),
        ]
        battle = [
            logged("SPARoundStarted", {}),
            review(1300),
            logged("SPABattleSample", {"battle_frame_saved": True, "pending_own_durability_loss": 10}),
            event("SPAObservation", {"round": 7, "round_known": True, "page": "preparation",
                                     "life": 16, "life_known": True}, execution_id="run-A"),
        ]
        air = {"air_template_routes": 3, "uncovered_air_approaches": 3,
               "uncovered_air_exits": 0, "air_waypoints_covered": 14}
        outcome, = audit_lines(baseline + [review(900, **air)] + battle)["round_outcomes"]
        self.assertEqual(outcome["last_layout_projection"]["projected_after"], 1035)
        self.assertEqual(outcome["final_registered_layout"]["modeled_air_coverage"],
                         {"template_routes": 3, "uncovered_approaches": 3,
                          "uncovered_exits": 0, "covered_waypoints": 14})
        legacy, = audit_lines(baseline + [review(900)] + battle)["round_outcomes"]
        self.assertIsNone(legacy["final_registered_layout"]["modeled_air_coverage"])
        self.assertIsNone(legacy["final_registered_layout"]["registered_grid_reused"])
        reused, = audit_lines(
            baseline + [review(900, registered_grid_reused=True, **air)] + battle
        )["round_outcomes"]
        self.assertIs(reused["final_registered_layout"]["registered_grid_reused"], True)
        self.assertEqual(reused["final_registered_layout"]["modeled_air_coverage"],
                         outcome["final_registered_layout"]["modeled_air_coverage"])
        sampled = {**air, "weakest_air_sampled_attack_weight": 120, "total_air_sampled_attack_weight": 880}
        sampled_outcome, = audit_lines(baseline + [review(900, **sampled)] + battle)["round_outcomes"]
        self.assertEqual(sampled_outcome["final_registered_layout"]["modeled_air_coverage"],
                         {**outcome["final_registered_layout"]["modeled_air_coverage"],
                          "weakest_sampled_attack_weight": 120, "total_sampled_attack_weight": 880})
        with_backup, = audit_lines(
            baseline + [review(900, air_exits_without_backup=3, **air)] + battle
        )["round_outcomes"]
        self.assertEqual(with_backup["final_registered_layout"]["modeled_air_coverage"]["exits_without_backup"], 3)
        invalid_backup, = audit_lines(
            baseline + [review(900, air_exits_without_backup=4, **air)] + battle
        )["round_outcomes"]
        self.assertNotIn("exits_without_backup", invalid_backup["final_registered_layout"]["modeled_air_coverage"])
        invalid_air = {**air, "uncovered_air_approaches": 4}
        invalid, = audit_lines(baseline + [review(900, **invalid_air)] + battle)["round_outcomes"]
        self.assertIsNone(invalid["final_registered_layout"]["modeled_air_coverage"])
        self.assertEqual(outcome["final_registered_layout"]["line"], 5)
        self.assertEqual(outcome["final_registered_layout"]["modeled_weakest_lane_attack_weight"], 900)
        self.assertEqual(outcome["net_preparation_life_delta"], -10)
        self.assertEqual(outcome["pending_own_durability_loss"]["value"], 10)
        old, = audit_lines(baseline + battle)["round_outcomes"]
        self.assertIsNone(old["final_registered_layout"])
        pending = logged("SPASpatialOrientationPending", {})
        unsettled, = audit_lines(baseline + [review(900), pending] + battle)["round_outcomes"]
        self.assertIsNone(unsettled["final_registered_layout"])
        unverified, = audit_lines(baseline + [review(900, vision_positions_verified=False)] + battle)["round_outcomes"]
        self.assertIsNone(unverified["final_registered_layout"])

    def test_round_layout_authorization_and_refresh_cost_require_same_round_receipts(self):
        def logged(what, execution="run-A", round_number=13, **details):
            return event(what, {"round": round_number, **details}, execution_id=execution)

        legacy_ready = logged("SPAAutomationBattleAuthorized", battle_authorized=True,
                              static_constraints_met=True, layout_source="phase_one_game_formation")
        ready = logged("SPAAutomationBattleAuthorized", battle_authorized=True, static_constraints_known=True,
                       static_constraints_met=False, field_checkpoint_revalidation_pending=True,
                       layout_source="registered_field_grid")
        paid = {"price": 1, "funds_before": 6, "funds_after": 5, "shop_changed_verified": True}
        started = logged("SPARoundStarted")
        records = [
            logged("SPAShopRefresh", **paid),
            logged("SPAShopRefresh", execution="run-B", **paid),
            logged("SPAShopRefresh", round_number=12, **paid),
            logged("SPAShopRefresh", **{**paid, "funds_after": 6}),
        ]
        old, = audit_lines(records + [legacy_ready, started])["round_outcomes"]
        self.assertIsNone(old["battle_layout_authorization"]["static_constraints_met"])
        self.assertEqual(old["verified_paid_shop_refreshes"], [{"line": 1, "price": 1}])
        new, = audit_lines(records + [ready, started, logged("SPAShopRefresh", **paid)])["round_outcomes"]
        self.assertFalse(new["battle_layout_authorization"]["static_constraints_met"])
        self.assertTrue(new["battle_layout_authorization"]["checkpoint_revalidation_pending"])
        self.assertEqual(new["verified_paid_shop_refreshes"], [{"line": 1, "price": 1}])
        invalidated, = audit_lines([ready, logged("SPAReplacementReconciled"), started])["round_outcomes"]
        self.assertIsNone(invalidated["battle_layout_authorization"])

    def test_missing_fields_and_malformed_records_remain_unknown(self):
        report = audit_lines(["{", "[]", json.dumps({"details": None}), event("SPAEquipmentInventoryInspected")])
        self.assertEqual(report["malformed_lines"], 3)
        self.assertEqual(report["events_with_timestamp"], 0)
        self.assertIsNone(report["by_run_round"][0]["round"])
        self.assertIsNone(report["by_run_round"][0]["observed_span_seconds"])
        self.assertEqual(report["candidate_issues"], [])
        self.assertEqual(report["confirmed_invariant_failures"], [])

    def test_inventory_receipt_does_not_double_count_actual_pass(self):
        report = audit_lines([
            event("SPAEquipmentInventoryInspected", {"round": 3, "fresh_title_probes": 2}),
            event("SPAAutomationEquipmentInventoryObserved", {"round": 3, "run_id": "run-A"}),
        ])
        counts = report["by_run_round"][0]["counts"]
        self.assertEqual(counts["equipment_discovery_passes"], 1)
        self.assertEqual(counts["equipment_inventory_receipts"], 1)
        self.assertEqual(counts["inventory_fresh_title_probes"], 2)
        self.assertEqual(report["by_run_round"][0]["run_id"], "run-A")

    def test_repeat_is_candidate_not_failure_and_mutation_is_reported(self):
        scan = event("SPAEquipmentInventoryInspected", {"round": 3})
        report = audit_lines([scan, scan, event("SPAAutomationEquipmentReconciled", {"round": 3}), scan])
        self.assertEqual(len(report["candidate_issues"]), 2)
        self.assertFalse(report["candidate_issues"][0]["confirmed_invariant_failure"])
        self.assertFalse(report["candidate_issues"][0]["intervening_mutation_logged"])
        self.assertTrue(report["candidate_issues"][1]["intervening_mutation_logged"])
        self.assertEqual(report["confirmed_invariant_failures"], [])

    def test_beacon_scan_completion_keeps_both_passes_and_only_exempts_its_follow_up(self):
        def scan(deferred, complete, execution="N12"):
            return event(
                "SPAEquipmentInventoryInspected",
                {"round": 8, "deferred_after_beacon": deferred, "detected_candidates_inspected": complete},
                execution_id=execution,
            )

        deferred = scan(True, False)
        completed = scan(False, True)
        report = audit_lines([
            deferred, event("SPABeaconRosterReconciled", {"round": 8}, execution_id="N12"), completed, completed,
        ])
        counts = report["by_run_round"][0]["counts"]
        self.assertEqual(counts["equipment_discovery_passes"], 3)
        self.assertEqual(counts["equipment_discovery_continuations"], 1)
        self.assertEqual([issue["line"] for issue in report["candidate_issues"]], [4])

        for next_scan in (scan(False, False), scan(False, True, execution="N12-2")):
            with self.subTest(next_scan=next_scan):
                self.assertEqual(len(audit_lines([deferred, next_scan])["candidate_issues"]), 1)

    def test_round_and_run_boundaries_do_not_share_discovery_state(self):
        report = audit_lines([
            event("SPAEquipmentInventoryInspected", {"run_id": "A", "round": 1}),
            event("SPAEquipmentInventoryInspected", {"run_id": "A", "round": 2}),
            event("SPAEquipmentInventoryInspected", {"run_id": "B", "round": 1}),
        ])
        self.assertEqual(len(report["by_run_round"]), 3)
        self.assertEqual(report["candidate_issues"], [])
        self.assertGreater(report["by_run_round"][0]["shopping_order_evidence_gaps"]["equipment_capacity"], 0)

    def test_unknown_observation_round_preserves_known_round(self):
        report = audit_lines([
            event("SPAObservation", {"round": 5, "round_known": True}),
            event("SPAObservation", {"round": 0, "round_known": False}),
            event("SPAHeldOperatorIdentity", {"verified": True}),
        ])
        self.assertEqual(len(report["by_run_round"]), 1)
        self.assertEqual(report["by_run_round"][0]["round"], 5)

    def test_cached_grid_is_not_fresh_identity_scan(self):
        report = audit_lines([event("SPASpatialGridSnapshotRefreshed", {
            "round": 4, "fresh_identity_probes": False, "complete": True})] * 3)
        self.assertEqual(report["candidate_issues"], [])
        self.assertEqual(report["by_run_round"][0]["counts"]["grid_receipts_without_fresh_identity_probes"], 3)

    def test_shopping_order_requires_all_exception_evidence(self):
        base = {"round": 4, "funds": 4, "shopping_complete": False,
                "bench_capacity_full": False, "equipment_capacity_full": False,
                "preparation_seconds_remaining_known": True, "preparation_seconds_remaining": 60}
        work = [event("SPAAutomationDeploymentDecision", {"round": 4}),
                event("SPAFieldGridBootstrapObserved", {"round": 4})]
        report = audit_lines([event("SPAObservation", {**base, "round_known": True})] + work)
        self.assertEqual(report["candidate_issues"][0]["kind"], "frequent_work_before_shopping_handoff")
        self.assertEqual(report["confirmed_invariant_failures"], [])
        for missing in ("equipment_capacity_full", "bench_capacity_full", "preparation_seconds_remaining_known"):
            incomplete = dict(base)
            del incomplete[missing]
            report = audit_lines([event("SPAObservation", {**incomplete, "round_known": True})] + work)
            self.assertEqual(report["candidate_issues"], [], missing)
        for exception in ({"bench_capacity_full": True}, {"funds": 0},
                          {"preparation_seconds_remaining": 5}, {"shopping_complete": True}):
            report = audit_lines([event("SPAObservation", {**base, **exception, "round_known": True})] + work)
            self.assertEqual(report["candidate_issues"], [], exception)

    def test_capacity_and_shop_offer_evidence_is_invalidated_by_purchase(self):
        report = audit_lines([
            event("SPAAutomationShopScan", {"round": 2, "funds": 5, "bench_capacity_full": False,
                  "equipment_capacity_full": False, "deadline_emergency": False,
                  "offers": [{"price": 2, "catalog_match": True}]}),
            event("SPAShopPurchase", {"round": 2, "funds_after": 3}),
            event("SPAAutomationDeploymentDecision", {"round": 2}),
            event("SPAFieldGridBootstrapObserved", {"round": 2}),
        ])
        self.assertEqual(report["candidate_issues"], [])

    def test_stale_shopping_context_is_not_an_invariant(self):
        report = audit_lines([
            event("SPAObservation", {"round": 2, "round_known": True, "funds": 5,
                  "bench_capacity_full": False, "equipment_capacity_full": False,
                  "deadline_emergency": False, "shopping_complete": False}),
            event("ignored"), event("ignored"),
            event("SPAAutomationDeploymentDecision", {"round": 2}),
            event("SPAFieldGridBootstrapObserved", {"round": 2}),
        ], freshness_events=1)
        self.assertEqual(report["candidate_issues"], [])

    def test_explicit_unknown_funds_invalidates_old_positive_observation(self):
        report = audit_lines([
            event("SPAObservation", {"round": 2, "round_known": True, "funds": 5,
                  "bench_capacity_full": False, "equipment_capacity_full": False,
                  "deadline_emergency": False, "shopping_complete": False}),
            event("SPAObservation", {"round": 2, "round_known": True, "funds": -1, "funds_known": False}),
            event("SPAAutomationDeploymentDecision", {"round": 2}),
            event("SPAFieldGridBootstrapObserved", {"round": 2}),
        ])
        self.assertEqual(report["candidate_issues"], [])
        self.assertEqual(report["by_run_round"][0]["shopping_order_evidence_gaps"]["funds"], 2)

    def test_explicit_deadline_guard_violation_is_separate(self):
        report = audit_lines([
            event("SPAJointPreparationDeadline", {"round": 2, "seconds_remaining": 5, "new_transaction_issued": True}),
            event("SPAJointPreparationDeadline", {"round": 2, "seconds_remaining": 5, "new_transaction_issued": False}),
            event("SPAJointPreparationDeadline", {"round": 2, "seconds_remaining": 5}),
        ])
        self.assertEqual(len(report["confirmed_invariant_failures"]), 1)
        self.assertEqual(report["candidate_issues"], [])

    def test_shop_receipts_do_not_imply_unlogged_toggle_inputs(self):
        report = audit_lines([
            event("SPAShopExpandedForDeployment", {"expanded_before_source_scan": False}),
            event("SPAShopExpandedForDeployment", {"expanded_before_source_scan": True}),
            event("SPADeployedPoseObserved", {"coordinate_frame": "collapsed"}),
        ])
        counts = report["by_run_round"][0]["counts"]
        self.assertEqual(counts["shop_deployment_visibility_receipts"], 2)
        self.assertEqual(counts["shop_expansion_inputs_reported"], 1)
        self.assertEqual(counts["shop_collapse_inputs_reported"], 0)

    def test_native_plugin_duration_reuses_existing_pairing(self):
        plugin = {"class": "asst::spa::ShopTaskPlugin", "taskid": 1}
        report = audit_lines([
            native(1, "SubTaskExtraInfo", {"what": "SPAObservation", "details": {"round": 2, "round_known": True}}),
            native(2, "SubTaskStart", plugin), native(5, "SubTaskCompleted", plugin),
            native(6, "SubTaskStart", plugin),
        ], native=True)
        timing = report["by_run_round"][0]["plugin_wall_time"]
        self.assertEqual(timing["plugins"][plugin["class"]]["total_seconds"], 3)
        self.assertEqual(timing["unfinished_calls"], 1)
        self.assertEqual(report["events_with_timestamp"], 4)

    def test_explicit_duration_missing_is_not_zero_and_processes_are_separate(self):
        report = audit_lines([
            event("SPAEquipmentInventoryInspected", {"round": 2, "duration_ms": 200}),
            event("SPAEquipmentInventoryInspected", {"round": 3}),
        ])
        self.assertEqual(report["by_run_round"][0]["explicit_duration_ms"]["SPAEquipmentInventoryInspected.duration_ms"]["total"], 200)
        self.assertEqual(report["by_run_round"][1]["explicit_duration_ms"], {})
        plugin = {"class": "asst::spa::ShopTaskPlugin", "taskid": 1}
        report = audit_lines([native(2, "SubTaskStart", plugin, 1), native(5, "SubTaskCompleted", plugin, 2)], native=True)
        self.assertEqual(len(report["by_run_round"]), 2)
        self.assertTrue(all(not row["plugin_wall_time"]["plugins"] for row in report["by_run_round"]))

    def test_preparation_timing_excludes_battle_and_separates_continuation(self):
        def at(second, what, execution, **details):
            timestamp = f"2026-11-22T06:00:{second:02}+08:00"
            return event(what, {"round": 4, "run_id": "A", **details}, timestamp, execution)

        report = audit_lines([
            at(1, "SPAPreparationSchedulingObserved", "original", phase="shop"),
            at(2, "SPAPreparationSchedulingObserved", "resumed", phase="shop"),
            at(9, "SPAPreparationSchedulingObserved", "resumed", phase="finalize_formation"),
            at(11, "SPASpatialOrientationReconciled", "resumed", transaction_ms=3000),
            at(20, "SPARoundStarted", "resumed", funds_before=1),
            at(55, "SPABattleSample", "resumed"),
        ])
        row = report["by_run_round"][0]
        original, resumed = row["preparation_executions"]
        self.assertIsNone(original["seconds_to_observed_battle"])
        self.assertIsNone(original["battle_started_line"])
        self.assertEqual(resumed["seconds_to_observed_battle"], 18)
        self.assertEqual(resumed["observed_phase_seconds"], {"shop": 7, "finalize_formation": 11})
        self.assertEqual(resumed["caller_funds_before_battle"], 1)
        self.assertEqual(row["explicit_duration_ms"]["SPASpatialOrientationReconciled.transaction_ms"]["total"], 3000)
        self.assertEqual(row["observed_span_seconds"], 54)

    def test_missing_or_reversed_timing_keeps_funds_receipt(self):
        prep = "SPAPreparationSchedulingObserved"
        battle = event("SPARoundStarted", {"round": 4, "funds_before": 2}, "2026-11-22T06:00:08+08:00")
        for stamp in (None, "2026-11-22T06:00:09+08:00", "2026-11-22T06:00:05"):
            with self.subTest(stamp=stamp):
                report = audit_lines([event(prep, {"round": 4}, stamp), battle])
                receipt = report["by_run_round"][0]["preparation_executions"][0]
                self.assertIsNone(receipt["seconds_to_observed_battle"])
                self.assertEqual(receipt["observed_phase_seconds"], {})
                self.assertEqual(receipt["caller_funds_before_battle"], 2)

    def test_weaker_reverse_replacement_is_reported_for_the_same_execution(self):
        replacement = "SPAReplacementReconciled"
        original = {"round": 11, "incoming": "妮芙", "outgoing": "星源", "planned_improvement": 1680}
        reverse = {"round": 11, "incoming": "星源", "outgoing": "妮芙", "planned_improvement": 720}
        journal = [
            event(replacement, original, execution_id="A"),
            event(replacement, reverse, execution_id="B"),
            event(replacement, reverse, execution_id="A"),
        ]
        result = audit_lines(journal)
        (finding,) = result["candidate_issues"]
        self.assertEqual(finding["kind"], "weaker_reverse_replacement")
        self.assertEqual(finding["previous_improvement"], 1680)
        self.assertEqual(finding["improvement"], 720)
        self.assertFalse(finding["confirmed_invariant_failure"])

    def test_live_movement_before_replacement_is_a_candidate_for_same_execution(self):
        motion = "SPASpatialOrientationReconciled"
        replacement = "SPAReplacementReconciled"
        report = audit_lines([
            event(motion, {"round": 7, "name": "灰喉", "direction_input_committed": False}, execution_id="A"),
            event(replacement, {"round": 7, "outgoing": "灰喉", "incoming": "慕斯"}, execution_id="A"),
            event(motion, {"round": 7, "name": "灰喉", "relocation_applied": True, "transaction_ms": 19934},
                  execution_id="A"),
            event(replacement, {"round": 7, "outgoing": "灰喉", "incoming": "慕斯"}, execution_id="B"),
            event(replacement, {"round": 7, "outgoing": "灰喉", "incoming": "慕斯"}, execution_id="A"),
        ])
        self.assertEqual(report["confirmed_invariant_failures"], [])
        found, = report["candidate_issues"]
        self.assertEqual(found["kind"], "field_adjustment_before_replacement")
        self.assertEqual(found["movement_transaction_ms"], 19934)
        self.assertEqual((found["movement_line"], found["line"]), (3, 5))

    def test_paid_recruit_replaced_before_battle_needs_matching_roster_and_receipts(self):
        def record(what, *, execution="A", timestamp=None, **details):
            return event(what, {"round": 7, **details}, timestamp=timestamp, execution_id=execution)

        def wu(deployed, copies=1):
            return {"name": "乌有", "form_counts_known": True, "physical_copies": copies, "deployed": deployed}

        paid = record("SPAShopPurchase", name="乌有", price=3, funds_before=10, funds_after=7,
                      promotion_verified=False)
        acquired = record("SPAAutomationPurchaseReconciled", name="乌有", funds=7, roster=[wu(False)])
        planned = record("SPAReplacementDecision", incoming="乌有", outgoing="霜叶",
                         timestamp="2026-11-26T20:47:54.000+08:00")
        placed = record("SPAReplacementReconciled", incoming="乌有", outgoing="霜叶", roster=[wu(True)],
                        timestamp="2026-11-26T20:48:19.900+08:00")
        replaced = record("SPAReplacementReconciled", incoming="凯瑟琳", outgoing="乌有", roster=[wu(False)],
                          planned_improvement=1600)
        combat = record("SPARoundStarted")
        prefix = [paid, acquired, planned, placed]

        report = audit_lines([*prefix, replaced, combat])
        candidate, = report["candidate_issues"]
        self.assertEqual(candidate["kind"], "paid_recruit_replaced_before_battle")
        self.assertEqual(candidate["paid_quote"], {"line": 1, "price": 3})
        self.assertEqual(candidate["deployment_line"], 4)
        self.assertEqual(candidate["replacement"], "凯瑟琳")
        self.assertFalse(candidate["confirmed_invariant_failure"])
        group, = report["by_run_round"]
        timing, = group["replacement_wall_time"]
        self.assertEqual((timing["decision_line"], timing["reconciled_line"], timing["wall_ms"]), (3, 4, 25900))

        redeployed = record("SPAAutomationDeploymentReconciled", name="乌有", deployed=True, roster=[wu(True)])
        mixed_copy = record("SPAReplacementReconciled", incoming="凯瑟琳", outgoing="乌有", roster=[wu(False, 2)])
        unrelated_battle = record("SPARoundStarted", execution="B")
        for rows in ([*prefix, replaced], [*prefix, replaced, unrelated_battle],
                     [*prefix, replaced, redeployed, combat], [*prefix, mixed_copy, combat]):
            self.assertEqual(audit_lines(rows)["candidate_issues"], [])

    def test_paid_recruits_without_placement_at_repeatedly_rejected_receiver(self):
        def purchase(name, price, execution="A"):
            return event("SPAShopPurchase", {"round": 10, "name": name, "price": price,
                         "promotion_verified": False, "funds_before": 8, "funds_after": 8 - price},
                         execution_id=execution)

        def reject(name, y=371):
            return event("SPAReplacementDeferred", {"round": 10, "outgoing": "灰喉", "incoming": name,
                         "committed_but_unreconciled": False, "receiver_grid_available": True,
                         "target_preview_unavailable": True,
                         "field_positions": [{"name": "灰喉", "x": 803, "y": y,
                                              "coordinate_frame": "collapsed", "field_pose_verified": True}]},
                         execution_id="A")

        purchases = [purchase("艾雅法拉", 3), purchase("折光", 3), purchase("风丸", 3, "B")]
        rejections = [reject("艾雅法拉"), reject("折光"), reject("风丸")]
        combat = event("SPARoundStarted", {"round": 10}, execution_id="A")
        placement = event("SPAReplacementReconciled", {"round": 10, "incoming": "折光"}, execution_id="A")
        finding, = audit_lines([*purchases, *rejections, placement, combat])["candidate_issues"]
        self.assertEqual(finding["kind"], "repeated_receiver_preview_after_paid_recruitment")
        self.assertEqual(finding["receiver"], {"name": "灰喉", "x": 803, "y": 371})
        self.assertEqual(finding["observed_coins_paid"], 3)
        self.assertEqual(finding["paid_without_same_round_field_receipt"], {"艾雅法拉": [{"line": 1, "price": 3}]})
        self.assertFalse(finding["confirmed_invariant_failure"])
        self.assertEqual(audit_lines([*purchases, *rejections])["candidate_issues"], [])
        self.assertEqual(audit_lines([*purchases, reject("艾雅法拉"), reject("折光", y=438), combat])["candidate_issues"], [])


if __name__ == "__main__":
    unittest.main()
