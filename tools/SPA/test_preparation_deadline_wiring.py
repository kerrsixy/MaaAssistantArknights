"""Check native scheduling boundaries; clock behavior is tested in C++."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / "src/MaaCore/Task/Interface/StrongholdProtocolTask.cpp"


class PreparationDeadlineWiringTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.session = TASK.read_text(encoding="utf-8").split(
            "bool asst::StrongholdProtocolTask::run_session(", 1
        )[1]

    def test_ursus_growth_evidence_survives_a_post_battle_choice(self):
        watch = (TASK.parents[1] / "MiniGame/SPA/SPARoundTaskPlugin.cpp").read_text(encoding="utf-8")
        choice = watch.split('auto info = basic_info_with_what("SPARoundChoiceRequired");', 1)[0].rsplit(
            "page.page == Page::TacticalDecision", 1
        )[1]
        self.assertIn("battle_seen", choice)
        self.assertIn("m_post_battle_choice_seen = true", choice)
        new_round = self.session.split("m_last_ursus_battle_with_layer_growth = fought_round;", 1)[0].rsplit(
            "if (round_ok && fought_round", 1
        )[1]
        self.assertIn("round.battle_seen()", new_round)
        self.assertIn("round.next_round() == fought_round + 1 || round.post_battle_choice_seen()", new_round)
        self.assertIn("round.primary_layers_increased_during_battle()", new_round)
        self.assertIn(
            "m_policy.last_round_life_loss == 0 && m_last_ursus_battle_with_layer_growth == round - 1", self.session
        )

    def test_revival_instruction_only_runs_after_shopping_and_reports_acceptance_separately(self):
        dispatch = self.session.index("handle_revival_instruction(state)")
        self.assertLess(self.session.index("handle_preparation_summons(state)"), dispatch)
        self.assertLess(dispatch, self.session.index('basic_info_with_what("SPAAutomationBattleAuthorized")'))
        predecessor = self.session[dispatch - 300:dispatch]
        self.assertIn("m_shopping_complete", predecessor)
        self.assertIn("!prioritize_joint_ready", predecessor)

        action = (TASK.parents[1] / "MiniGame/SPA/SPASwapTaskPlugin.cpp").read_text(encoding="utf-8").split(
            'if (m_strategy_only && m_replaced == "意志鼓舞")', 2
        )[2].split("if (m_strategy_only)", 1)[0]
        self.assertLess(action.index("selected_field_identity"), action.index("held_drag()"))
        self.assertLess(action.index("registered_field_points"), action.index("held_drag()"))
        self.assertEqual(action.count("held_drag()"), 1)
        self.assertLess(action.index("held_drag()"), action.index("sample < 4 && consumed_frames < 2"))
        self.assertLess(action.index("active_strategy_ready(after)"), action.index("SPARevivalInstructionAccepted"))
        self.assertIn("preparation_matches(after) ? consumed_frames + 1 : 0", action)
        self.assertLess(action.index("if (consumed_frames < 2)"), action.index("SPARevivalInstructionAccepted"))
        self.assertNotIn('"effect_verified", true', action)

    def test_critical_equipment_uses_the_shop_receipt_before_assignment(self):
        upgrade = self.session.index("if (upgrade_window_needed && !immediate_equipment)")
        choice = self.session.index("choose_combat_equipment_before_upgrade")
        self.assertLess(choice, upgrade)
        self.assertIn('m_mode == "independent"', self.session[choice - 2200:choice])
        self.assertIn("m_policy.current_life <= m_policy.last_round_life_loss", self.session[choice - 2200:choice])
        receipt = self.session.index('basic_info_with_what("SPAShopEquipmentPurchaseReconciled")')
        use = self.session.index("handle_persistent_equipment(after_purchase, decision.name)")
        self.assertLess(upgrade, receipt)
        self.assertLess(receipt, use)
        self.assertIn('after_purchase["funds"] = funds - decision.price', self.session[receipt:use])

    def test_only_fresh_observer_calls_supply_frame_timestamp(self):
        boundary = self.session.split("json::value state_storage;", 1)[1].split(
            "const auto& state = state_storage;", 1
        )[0]
        uncached = boundary.index("if (!used_cached_deployment_observation)")
        timestamp = boundary.index(
            "observation_started = spa::PreparationDeadline::Clock::now();"
        )
        observe = boundary.index("if (!observer.run())")
        consume = boundary.index("m_joint_preparation_deadline.observe_frame(")
        self.assertLess(uncached, timestamp)
        self.assertLess(timestamp, observe)
        self.assertLess(observe, consume)
        self.assertEqual(boundary.count("observation_started ="), 1)
        self.assertRegex(boundary, r"read_now\s*=\s*observation_started\.has_value\(\)")
        self.assertIn(
            'state_storage["preparation_seconds_remaining_known"] = remaining.has_value();',
            boundary,
        )

    def test_expired_branch_reconciles_existing_pending_without_new_actions(self):
        boundary = self.session.split("if (joint_clock_recheck ||", 1)[1].split(
            "if (m_bench_recount_pending", 1
        )[0]
        self.assertIn("*joint_seconds <= spa::JointReadyReserveSeconds && !prioritize_joint_ready", boundary)
        self.assertIn(
            "if (m_pending_spatial_orientation) {\n"
            "                static_cast<void>(handle_spatial_reorientation(state));\n"
            "            }",
            boundary,
        )
        self.assertLess(
            boundary.index("handle_spatial_reorientation(state)"),
            boundary.index('basic_info_with_what("SPAJointPreparationDeadline")'),
        )
        self.assertIn('"new_transaction_issued", false', boundary)
        self.assertIn("if (!joint_clock_recheck && !sleep(400))", boundary)
        ready_gate = self.session.split("const bool prioritize_joint_ready =", 1)[1].split(";", 1)[0]
        self.assertIn("!joint_clock_recheck && m_auto_run", ready_gate)
        self.assertTrue(boundary.rstrip().endswith("continue;\n        }"))

    def test_full_field_swap_waits_for_shop_review_but_reconciliation_does_not(self):
        boundary = self.session.split("const bool field_finalization =", 1)[1].split(
            "if (m_shop_review_after_replacements", 1
        )[0]
        boundary = " ".join(boundary.split())
        self.assertTrue(boundary.startswith("m_shopping_complete || available_funds == 0;"))
        pending = boundary.index("m_pending_field_replacement && handle_full_field_replacement(state)")
        inventory = boundary.index("refresh_equipment_inventory(state)")
        consumables = boundary.index("if (!equipment_capacity_blocked && use_known_consumables())")
        planned = boundary.index(
            "field_finalization && time_for_board_maintenance && !m_pending_field_replacement && "
            "handle_full_field_replacement(state)"
        )
        persistent = boundary.index("if (!equipment_capacity_blocked && equip_for_lineup())")
        self.assertLess(pending, inventory)
        self.assertLess(inventory, consumables)
        self.assertLess(consumables, planned)
        self.assertLess(planned, persistent)

        reinforcement = self.session.split("spa::ReplacementChoice owned_reinforcement;", 1)[1].split(
            "std::vector<spa::GrowthSource> sources;", 1
        )[0]
        self.assertIn("!confirmed_full_bench && !m_policy.owned.contains(offer.name)", reinforcement)
        self.assertIn("owned_reinforcement_reserves_receiver", reinforcement)
        execution = reinforcement.split("handle_full_field_replacement(state)", 1)[0]
        self.assertIn("if (confirmed_full_bench && owned_reinforcement.found", execution)

    def test_timed_replacement_precedes_only_optional_shop_search(self):
        boundary = self.session.split("const bool can_defer_shop_search =", 1)[1].split(
            "std::string full_bench_refresh_quote_source;", 1
        )[0]
        self.assertIn("PreparationAction::Refresh || decision.action == spa::PreparationAction::Review", boundary)
        self.assertIn('m_mode == "joint" && m_auto_run', boundary)
        self.assertIn("!purchase_reserved_after_sale && !m_bench_funding_pair", boundary)
        self.assertIn("observe(round, std::nullopt, spa::PreparationDeadline::Clock::now())", boundary)
        self.assertIn("handle_full_field_replacement(replacement_state)", boundary)

    def test_funded_purchase_defers_equipment_until_live_quote_review(self):
        before_shop, quote_review = self.session.split(
            "bool purchase_reserved_after_sale = false;", 1
        )
        scheduling = before_shop.split("const bool resume_funded_purchase =", 1)[1]
        scheduling = " ".join(scheduling.split("if (m_shop_review_after_replacements", 1)[0].split())
        self.assertIn(
            "m_purchase_reserved_after_sale->first == preparation_round", scheduling
        )
        self.assertIn(
            "m_purchase_reserved_after_sale->second.price <= available_funds",
            scheduling,
        )
        self.assertIn("!m_bench_recount_pending", scheduling)
        self.assertIn("prioritize_bench_space || resume_funded_purchase", scheduling)
        self.assertIn(
            "!defer_ordinary_equipment && !prioritize_joint_ready && refresh_equipment_inventory(state)",
            scheduling,
        )
        self.assertIn(
            "const bool ordinary_equipment_due = field_finalization || equipment_capacity_blocked || "
            "review_equipment_overflow;",
            scheduling,
        )
        self.assertIn(
            "m_auto_run && ordinary_equipment_due && time_for_board_maintenance && !defer_ordinary_equipment &&",
            scheduling,
        )
        self.assertIn("!prioritize_joint_ready && handle_persistent_equipment(state)", scheduling)
        inspect_inventory = scheduling.index("refresh_equipment_inventory(state)")
        self.assertLess(
            scheduling.index("if (equipment_capacity_blocked && (use_known_consumables() || equip_for_lineup()))"),
            inspect_inventory,
        )
        self.assertGreater(
            scheduling.index("if (!equipment_capacity_blocked && use_known_consumables())"),
            inspect_inventory,
        )
        self.assertIn(
            "handle_cash_equipment(state, boss_preparation) || handle_delayed_cash_equipment(state)",
            scheduling,
        )
        pending = quote_review.split("const int bench_before_funding", 1)[0]
        self.assertIn("spa::unique_funding_quote(offers, reserved)", pending)
        self.assertIn("m_purchase_reserved_after_sale.reset()", pending)

    def test_overflow_warning_requires_independent_bench_capacity_before_sale(self):
        start = self.session.index("const bool confirmed_full_bench =")
        end = self.session.index("const bool field_work_due =", start)
        capacity = " ".join(self.session[start:end].split())
        self.assertIn(
            "confirmed_full_bench = bench_capacity_full || (!m_bench_recount_pending && m_policy.bench_occupied == 10);",
            capacity,
        )
        self.assertIn("overflow_needs_space = bench_overflow && confirmed_full_bench", capacity)
        self.assertIn(
            "review_equipment_overflow = bench_overflow && !confirmed_full_bench && "
            "spa::strategy_grants_preparation_equipment", capacity,
        )
        self.assertIn("m_auto_run && overflow_needs_space && free_field_slots == 0", self.session)

    def test_replacements_share_one_shop_review_after_equipment(self):
        source = TASK.read_text(encoding="utf-8")
        commit = source.split(
            "void asst::StrongholdProtocolTask::commit_full_field_replacement(", 1
        )[1].split("bool asst::StrongholdProtocolTask::handle_promotion_page(", 1)[0]
        self.assertIn("m_shop_review_after_replacements = m_shopping_complete && funds > 0;", commit)
        self.assertNotIn("m_shopping_complete = m_shop_review_after_replacements;", commit)
        self.assertIn("m_spending_reviewed = false;", commit)

        after_replacement = self.session.split(
            "handle_full_field_replacement(state))", 1
        )[1]
        equipment_and_cash, reopening = after_replacement.split(
            "if (m_shop_review_after_replacements && !prioritize_joint_ready)", 1
        )
        self.assertIn("refresh_equipment_inventory(state)", equipment_and_cash)
        self.assertIn("handle_cash_equipment(state, boss_preparation)", equipment_and_cash)
        self.assertIn("continue;", equipment_and_cash)
        reopening = reopening.split("if (!m_unreconciled_sale.empty())", 1)[0]
        self.assertIn("m_shop_review_after_replacements = false;", reopening)
        self.assertIn("m_shopping_complete = false;", reopening)
        self.assertIn("const bool reopen = m_shopping_complete && available_funds > 0;", reopening)
        self.assertIn("continue;", reopening)


    def test_known_medic_can_recover_after_an_optional_move_is_cancelled(self):
        layout = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(encoding="utf-8")
        planner = layout.split("StrongholdProtocolTask::dynamic_layout_step(", 1)[1].split(
            "auto continuation = spa::continue_deployment_plan(", 1
        )[0]
        exhausted = planner.index("if (available_input_steps <= 0)")
        safe_repair = planner.index("if (auto repair = healing_repair(contacts))")
        other_layout_failed = planner.index("if (other_layout_failed)")
        self.assertLess(exhausted, safe_repair)
        self.assertLess(safe_repair, other_layout_failed)
        self.assertIn("!previously_failed(*action)", planner)
        self.assertIn("!unit.facing_known && roles.at(unit.id) == spa::PlacementRole::Healer", planner)
        self.assertIn("std::vector<spa::BoardCell> { unit.cell }", planner)

    def test_boss_layout_replans_once_after_cancelled_held_registration(self):
        layout = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(encoding="utf-8")
        reconciled = layout.split("if (!executor->field_pose_verified() ||", 1)[1]
        restored = reconciled.split("bool replan_after_held_failure = false;", 1)[0]
        self.assertIn("return false;", restored)
        self.assertIn("m_spatial_snapshot_round = -1;", restored)
        recovery = reconciled.split("replan_after_held_failure =", 2)[2].split(
            "m_dynamic_layout_target.clear();", 1
        )[0]
        self.assertIn('m_mode == "independent"', recovery)
        self.assertIn("m_spatial_boss_phase_round == round", recovery)
        self.assertIn("executor->spatial_held_registration_failed()", recovery)
        self.assertIn("!executor->committed_facing()", recovery)
        self.assertIn("m_boss_layout_fixed_unit.try_emplace(round, name).second", recovery)
        self.assertIn("if (!replan_after_held_failure)", recovery)
        self.assertIn("m_failed_layout_context =", recovery)
        self.assertIn("!healer_already_adjusted && !fixed_after_held_failure;", layout)


    def test_held_boss_board_registration_failure_is_reported_after_actor_registration(self):
        executor = (TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        failed = executor.split("if (!grid || (m_relocate_field && !board.verified))", 1)[1].split(
            "grid->at(source_index)", 1
        )[0]
        self.assertIn("m_spatial_held_registration_failed = true;", failed)
        self.assertIn("return cancel_held();", failed)


    def test_without_green_preview_only_the_verified_existing_cell_can_be_reused(self):
        executor = (TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        fallback = executor.split("bool registered_existing_cell = false;", 1)[1].split(
            "auto member_projection", 1
        )[0]
        self.assertIn("!m_relocate_field && !m_grid_probe_only", fallback)
        self.assertIn("m_registered_grid_map_id == m_expected_map_id", fallback)
        self.assertIn("registered_grid_members(*projected, held_members, FieldView::Held)", fallback)
        self.assertIn("cells->at(source_index).col == m_origin_col", fallback)
        self.assertIn("cells->at(source_index).row == m_origin_row", fallback)
        self.assertNotIn("board.verified = true", fallback)

    def test_boss_round_does_not_fall_back_to_normal_wave_reorientation(self):
        source = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(
            encoding="utf-8"
        )
        fallback = source.split("auto helpers = members;", 1)[0].rsplit("else if (", 1)[
            1
        ]
        self.assertIn("!boss_round && !egir_active", fallback)

    def test_solo_boss_replans_after_restored_vacant_target_rejection(self):
        layout = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(encoding="utf-8")
        self.assertIn('review_vacant_previews = boss_round && m_mode == "independent"', layout)
        candidate_filter = layout.split("const auto rejected_vacant_drop =", 1)[1].split("};", 2)[1]
        self.assertIn("spatial_receiver_failure_key(map_context, move, members, preview_forms)", candidate_filter)
        self.assertIn("m_failed_spatial_actions.contains(*receiver)", candidate_filter)
        self.assertIn("spatial_preview_failure_key(map_context, round, move, members, preview_forms)", candidate_filter)
        self.assertIn("m_failed_spatial_actions.contains(*preview)", candidate_filter)
        reconciled = layout.split("if (!executor->field_pose_verified() ||", 1)[1]
        recovery = reconciled.split("const bool same_solo_boss_board =", 1)[1].split(
            "m_dynamic_layout_target.clear();", 1
        )[0]
        self.assertIn("m_spatial_snapshot_round == round", recovery)
        self.assertIn("same_solo_boss_board && relocation && displaced.empty() && !executor->committed_facing()", recovery)
        self.assertIn("verified_vacant_rejection && vacant_target_rejected && !preview.empty()", recovery)
        self.assertIn("verified_vacant_rejection && (drop_returned || replan_after_vacant_rejection)", recovery)
        self.assertIn("m_boss_vacant_target_rejections.record(round, m_spatial_map_id, cell, type, name)", recovery)
        self.assertIn("replan_after_receiver_failure = verified_vacant_rejection && receiver_failed", recovery)
        self.assertIn("else if (!replan_after_vacant_rejection && !replan_after_receiver_failure)", recovery)
        self.assertIn("m_failed_layout_context =", recovery)
        self.assertIn(
            "executor->spatial_preview_failed() || executor->spatial_vacant_destination_unregistered()", reconciled
        )
        self.assertIn("if (vacant_target_rejected)", reconciled)
        self.assertIn("m_failed_spatial_actions.insert(preview)", reconciled)
        executor = (TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        unregistered = executor.split('"target_pose_not_registered"', 1)[1].split("m_reorientation_destination =", 1)[0]
        self.assertIn("m_spatial_vacant_destination_unregistered = occupant == grid->end();", unregistered)
        self.assertIn("return cancel_held();", unregistered)

    def test_joint_roster_recovery_checks_live_grid_budget_again_before_touch_down(self):
        layout = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(encoding="utf-8")
        recovery = layout.split("StrongholdProtocolTask::recover_joint_field_positions(", 1)[1].split(
            "StrongholdProtocolTask::refresh_spatial_grid_snapshot(", 1
        )[0]
        inspection = recovery.index("inspector.inspect_field_lineup(round, funds, free_slots, roster_cutoff)")
        admission = recovery.index("spa::joint_grid_scan_fits(grid_scan_seconds)")
        guard = recovery.index("probe.set_spatial_hold_guard")
        probe = recovery.index("probe.probe_registered_grid")
        self.assertLess(inspection, admission)
        self.assertLess(admission, guard)
        self.assertLess(guard, probe)
        self.assertIn("std::chrono::seconds(*roster_seconds - spa::JointGridScanMinimumSeconds)", recovery)
        self.assertIn("m_joint_preparation_deadline.observe(round, std::nullopt, Clock::now())", recovery)
        self.assertIn("before_hold_seconds = remaining_seconds();", recovery[guard:probe])
        self.assertIn("return spa::joint_grid_scan_fits(before_hold_seconds);", recovery[guard:probe])
        self.assertIn("const bool registered = grid_scan_admitted &&", " ".join(recovery[guard:probe].split()))
        self.assertIn("recover_joint_field_positions(state, boss_preparation);", self.session)

        executor = (TASK.parent.parent / "MiniGame/SPA/SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        registered_grid = executor.split("SwapTaskPlugin::probe_registered_grid(", 1)[1].split(
            "SwapTaskPlugin::reconcile_deployed_target(", 1
        )[0]
        self.assertIn("reorient_in_place()", registered_grid)
        action = executor.split("SwapTaskPlugin::reorient_in_place(", 1)[1]
        guard = action.index("if (m_spatial_hold_guard && !m_spatial_hold_guard())")
        hold = action.index("send(InputEvent::Type::TOUCH_DOWN, m_source)")
        release = action.index("send(InputEvent::Type::TOUCH_UP)")
        self.assertLess(guard, hold)
        self.assertLess(hold, release)
        self.assertIn("return false;", action[guard:hold])

    def test_same_round_grid_recovery_checks_exactly_one_unknown_pose_before_full_bootstrap(self):
        layout = TASK.with_name("StrongholdProtocolLayout.cpp").read_text(encoding="utf-8")
        recovery = layout.split("const bool single_member_recovered =", 1)[1].split(
            "if (bootstrap && probe.field_pose_verified()", 1
        )[0]
        self.assertIn("!m_field_checkpoint_loaded", recovery)
        self.assertIn("unverified_poses == 1", recovery)
        self.assertIn("m_spatial_snapshot_round == round", recovery)
        self.assertIn("unchecked_member && observe_grid(unchecked_member)", " ".join(recovery.split()))
        self.assertIn("single_member_recovered || probe_current_board()", recovery)
        self.assertIn("return probe.probe_registered_grid(", recovery)
        executor = (
            TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp"
        ).read_text(encoding="utf-8").split("::observe_grid_snapshot(", 1)[1].split(
            "::revalidate_promoted_pose(", 1
        )[0]
        source_probe = executor.index("selected_field_identity(Point(member.x, member.y), member.name, selected)")
        closed = executor.index("capture_collapsed_preparation(current, selected)")
        registered = executor.index("registered_field_points(camera_fit, points)")
        self.assertLess(source_probe, closed)
        self.assertLess(closed, registered)
        self.assertIn("cv::norm(projected->at(index) - points[index]) > 12", executor)
        self.assertIn("registered_grid_members(*projection, aligned)", executor)
        self.assertNotIn("reorient_in_place()", executor)


    def test_receiver_is_deferred_only_after_unchanged_exchange_with_unreadable_direction(self):
        task = TASK.read_text(encoding="utf-8")
        review = task.split("if (pending.verifier->replacement_original_preserved())", 1)[1].split(
            "commit_full_field_replacement(", 1
        )[0]
        self.assertIn("round > 0 && pending.unverified_direction_round == round", review)
        self.assertIn(
            "m_unverified_direction_receivers.emplace(pending.outgoing, pending.previous.x, pending.previous.y)",
            review,
        )
        self.assertIn('"incoming_bench_identity_verified", true', review)
        self.assertIn('"outgoing_field_identity_verified", true', review)
        inputs = task.split("StrongholdProtocolTask::replacement_inputs() const", 1)[1].split(
            "StrongholdProtocolTask::handle_full_field_replacement", 1
        )[0]
        self.assertIn("!m_unverified_direction_receivers.contains({ name, placed.x, placed.y })", inputs)
        self.assertIn("m_unverified_direction_receivers.clear();", self.session)
        self.assertIn("if (exchange->replacement_direction_unverified())", task)
        plugin = (TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        check = plugin.split("if (!center && !placement_image.empty() && sleep(180))", 1)[1].split(
            "else if (!m_replace_only)", 1
        )[0]
        self.assertIn("ctrler()->get_image()", check)
        self.assertIn("replacement_direction_center", check)
        self.assertIn("m_replacement_direction_unverified = !center && !placement_image.empty()", check)
        self.assertNotIn("drag_direction_only(", check)

    def test_direction_retry_requires_same_still_open_receiver(self):
        plugin = (TASK.parent.parent / "MiniGame" / "SPA" / "SPASwapTaskPlugin.cpp").read_text(encoding="utf-8")
        direction = plugin.split("SwapTaskPlugin::drag_direction_only", 1)[1].split(
            "SwapTaskPlugin::reorient_in_place", 1
        )[0]
        modal_closed = direction.index("if (!modal_after_drag)")
        retry = direction.index("const auto receiver =", modal_closed)
        branch = direction[retry:]
        gate = branch.index("if (!receiver")
        self.assertLess(branch.index("replacement_direction_center("), gate)
        self.assertLess(branch.index("direction_selection_center(after_drag)"), gate)
        self.assertIn("cv::norm(*receiver - cv::Point(center.x, center.y)) > 12", branch)
        self.assertIn("!direction_cancel_target(after_drag, *receiver)", branch)
        self.assertLess(gate, branch.index("ctrler()->swipe("))
        self.assertNotIn("ctrler()->click(", branch)
        self.assertIn('Task.get("BattleSwipeOper")', branch)
        self.assertIn('"field_outcome_verified", false', branch)
        self.assertIn("cancel_direction_modal(settled)", branch)

    def test_persistent_equipment_can_run_after_bench_deployment_is_exhausted(self):
        equipment = TASK.with_name("StrongholdProtocolEquipment.cpp").read_text(encoding="utf-8")
        assignment = equipment.split("StrongholdProtocolTask::handle_persistent_equipment(", 1)[1].split(
            "equipment_assignment_inputs()", 1
        )[0]
        exhausted = assignment.index('m_auto_deploy_blocked_names.contains("*")')
        self.assertIn("m_deployment_targets.empty()", assignment[:exhausted])
        self.assertIn("!m_bench_recount_pending", assignment[:exhausted])
        self.assertIn("spa::bench_operator_can_deploy(m_policy, entry.first)", assignment[exhausted:])
        self.assertIn("m_pending_field_replacement || m_pending_spatial_orientation", assignment)
        self.assertIn('state.get("remaining_deployment", 0) > 0 && m_policy.bench_occupied > 0', assignment)
        self.assertIn("if (!bench_deployment_exhausted)", assignment[exhausted:])

    def test_strategy_confirmation_reuses_the_open_winning_card(self):
        card_plugin = TASK.parents[1] / "MiniGame/SPA/SPAStrategyCardTaskPlugin.cpp"
        code = card_plugin.read_text(encoding="utf-8")
        reuse = code.index("verified_highlight_frame = std::move(landing)")
        preceding = code[code.index("selected_card = slot_at", reuse - 600):reuse]
        self.assertIn("selected_tile_matches(landing", preceding)
        self.assertIn("strategy_confirmation_enabled_on_frame(landing)", preceding)
        confirmation = code[code.index("const Point card_center", reuse):]
        self.assertIn("if (!specific_selected && verified_highlight_frame.empty()", confirmation)
        self.assertIn("OCRer selected_ocr(selected_image", confirmation)
        self.assertLess(confirmation.index("selected_identity_conflict"), confirmation.index("click(*confirm_rect)"))
        self.assertIn("own_turn_verified(*header)", confirmation[:confirmation.index("click(*confirm_rect)")])

    def test_lower_strategy_viewport_recovers_before_returning_to_upper_candidates(self):
        card_plugin = TASK.parents[1] / "MiniGame/SPA/SPAStrategyCardTaskPlugin.cpp"
        code = card_plugin.read_text(encoding="utf-8")
        start = code.index("const auto readable_viewport")
        branch = code[start:code.index("viewport_rows.push_back(rows)", start)]
        self.assertIn("!rows.empty() && (!sampled_from_bottom || page_scrollbar.has_value())", branch)
        wait = branch.index("sleep(180)")
        retry_frame = branch.index("image = ctrler()->get_image()", wait)
        adjust = branch.index("scroll(false, true)", retry_frame)
        adjusted_frame = branch.index("image = ctrler()->get_image()", adjust)
        self.assertLess(adjusted_frame, branch.index("if (!readable_viewport())"))
        self.assertIn("std::chrono::seconds(3) < deadline", branch[:adjust])
        self.assertIn("debug/SPA/strategy_lower_viewport", branch)

    def test_strategy_portrait_hint_cannot_prevent_first_page_identity_probe(self):
        card_plugin = TASK.parents[1] / "MiniGame/SPA/SPAStrategyCardTaskPlugin.cpp"
        code = card_plugin.read_text(encoding="utf-8")
        self.assertIn("probes.empty() && page == 0 && catalogue_hint >= 0 && catalogue_hint < slots", code)
        self.assertIn("probes.push_back(catalogue_hint)", code)
        self.assertIn("identity && observed_identity && confirmation && !unavailable", code)

if __name__ == "__main__":
    unittest.main()
