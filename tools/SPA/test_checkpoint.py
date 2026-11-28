import tempfile
import unittest
from pathlib import Path

from spa_checkpoint import (
    checkpoint_boss_grid,
    checkpoint_field_context,
    checkpoint_preparation_transactions,
    committed_shop_level,
    merge_receipt,
    setup_context_receipt,
    setup_pact_receipt,
    verified_boss_context,
)


class PreparationTransactionCheckpointTests(unittest.TestCase):
    def test_restore_joint_emote_count_only_for_joint(self):
        count = "joint_emotes_already_sent"
        state = {"mode": "joint", count: 2}
        self.assertEqual(checkpoint_preparation_transactions(state)[count], 2)
        for invalid in (True, -1, 21, "2"):
            self.assertNotIn(count, checkpoint_preparation_transactions({**state, count: invalid}))
        self.assertNotIn(count, checkpoint_preparation_transactions({**state, "mode": "independent"}))

    def test_boss_grid_reference_requires_same_run_round_and_map(self):
        with tempfile.TemporaryDirectory() as directory:
            reference = Path(directory) / "grid.png"
            reference.touch()
            grid = {
                "round": 14,
                "map_id": "m10",
                "reference_file": str(reference),
                "projection": [80, 0, 220, 0, 70, 170, 0, 0, 1],
            }
            state = {
                "run_id": "same",
                "round": 14,
                "resume_verified_map_id": "m10",
                "registered_grid": grid,
            }
            self.assertEqual(checkpoint_boss_grid(state)["registered_grid"], grid)
            self.assertEqual(checkpoint_field_context(state, "same")["registered_grid"], grid)
            self.assertEqual(checkpoint_boss_grid({**state, "round": 15}), {})
            self.assertEqual(checkpoint_boss_grid({**state, "resume_verified_map_id": "m02"}), {})
            self.assertEqual(checkpoint_boss_grid(merge_receipt(state, {"run_id": "next", "round": 14})), {})
            self.assertEqual(checkpoint_boss_grid({**state, "registered_grid": {**grid, "projection": [1]}}), {})
            reference.unlink()
            self.assertEqual(checkpoint_boss_grid(state), {})
            self.assertEqual(checkpoint_field_context(state, "same"), {"resume_verified_map_id": "m10"})
            self.assertEqual(checkpoint_field_context(state, "another-run"), {})
            self.assertEqual(checkpoint_field_context({**state, "mode": "joint"}, "same"), {})
            self.assertEqual(checkpoint_field_context({**state, "mode": "quick"}, "same"), {})
            self.assertEqual(checkpoint_field_context({**state, "round": True}, "same"), {})

    def test_checkpoint_preserves_dynamic_route_across_same_run_reconciliation(self):
        selected = {
            "run_id": "n12",
            "mode": "independent",
            "resume_primary_pact": "维多利亚",
        }
        recovered = merge_receipt(selected, {"run_id": "n12", "round": 9, "roster": []})
        self.assertEqual(
            checkpoint_preparation_transactions(recovered),
            {"resume_primary_pact": "维多利亚"},
        )
        for invalid in (
            {**recovered, "round": 1},
            {**recovered, "mode": "joint"},
            {**recovered, "resume_primary_pact": "auto"},
            merge_receipt(recovered, {"run_id": "next", "mode": "independent", "round": 9}),
        ):
            self.assertNotIn("resume_primary_pact", checkpoint_preparation_transactions(invalid))

    def test_promotion_confirmation_checkpoint_requires_same_round_and_source(self):
        pending = {"source": "卡达", "name": "温蒂", "round": 6, "slot": 2, "funds": 2,
                   "offers": ["斥罪", "流明", "温蒂"]}
        state = {"run_id": "solo", "mode": "independent", "round": 6,
                 "promotion_pending": "卡达", "promotion_confirmation_pending": pending}
        self.assertEqual(checkpoint_preparation_transactions(state)["promotion_confirmation_pending"], pending)
        for invalid in (
            {**state, "round": 7},
            {**state, "mode": "joint"},
            {**state, "promotion_pending": "蛇屠箱"},
            merge_receipt(state, {"run_id": "next", "mode": "independent", "round": 6}),
            merge_receipt(state, {"run_id": "solo", "promotion_confirmation_pending": None}),
        ):
            self.assertNotIn("promotion_confirmation_pending", checkpoint_preparation_transactions(invalid))

    def test_beacon_contact_remains_pending_until_a_verified_resolution(self):
        pending = {
            "round": 8,
            "recipient": "塔露拉",
            "tier": 6,
            "funds": 7,
            "remaining": 0,
            "x": 600,
            "y": 408,
        }
        initial = {
            "run_id": "same",
            "beacon_use_pending": pending,
            "beacon_attempted_round": 8,
        }
        resumed = merge_receipt(initial, {"run_id": "same", "beacon_recount_pending": True})
        self.assertEqual(checkpoint_preparation_transactions(resumed)["beacon_use_pending"], pending)
        self.assertEqual(checkpoint_preparation_transactions(resumed)["beacon_attempted_round"], 8)
        cancelled = dict(pending, cancelled_recipient_preview_x=358, alternate_recipient_attempt=True)
        resumed = merge_receipt(resumed, {"run_id": "same", "beacon_use_pending": cancelled})
        self.assertEqual(checkpoint_preparation_transactions(resumed)["beacon_use_pending"], cancelled)
        closed = merge_receipt(
            resumed,
            {
                "run_id": "same",
                "beacon_use_pending": None,
                "beacon_attempted_round": -1,
                "beacon_recount_pending": False,
            },
        )
        self.assertIsNone(checkpoint_preparation_transactions(closed)["beacon_use_pending"])
        self.assertEqual(checkpoint_preparation_transactions(closed)["beacon_attempted_round"], -1)
        self.assertEqual(checkpoint_preparation_transactions(merge_receipt(initial, {"run_id": "new"})), {})

    def test_interrupted_ursus_payment_reuses_verified_strategy_and_wallet(self):
        previous = {
            "run_id": "same",
            "mode": "independent",
            "selected_strategy_id": "band_ursus",
        }
        pending = {
            "tactical_recruitment_pending": "乌萨斯",
            "tactical_recruitment_round": 6,
            "strategy_recruitment_expected_funds": 2,
        }
        captured = merge_receipt(previous, {"run_id": "same", **pending})
        self.assertEqual(
            checkpoint_preparation_transactions(captured),
            {"selected_strategy_id": "band_ursus", **pending},
        )
        for invalid in (
            {"mode": "joint"},
            {"selected_strategy_id": "band_sarkazb"},
            {"tactical_recruitment_pending": "阿戈尔"},
            {"tactical_recruitment_round": 0},
            {"strategy_recruitment_expected_funds": True},
        ):
            with self.subTest(invalid=invalid):
                self.assertNotIn(
                    "tactical_recruitment_pending",
                    checkpoint_preparation_transactions({**captured, **invalid}),
                )
        free = {**captured, "strategy_recruitment_expected_funds": 0}
        self.assertEqual(
            checkpoint_preparation_transactions(free)[
                "strategy_recruitment_expected_funds"
            ],
            0,
        )

    def test_only_an_explicit_resolution_clears_a_tactical_reservation(self):
        ordinary = {
            "tactical_recruitment_pending": "阿戈尔",
            "tactical_recruitment_round": 8,
        }
        self.assertEqual(
            checkpoint_preparation_transactions(ordinary),
            {**ordinary, "strategy_recruitment_expected_funds": -1},
        )
        cleared = {"tactical_recruitment_pending": "", "tactical_recruitment_round": 0}
        self.assertEqual(
            checkpoint_preparation_transactions(cleared),
            {**cleared, "strategy_recruitment_expected_funds": -1},
        )
        self.assertEqual(
            checkpoint_preparation_transactions({"tactical_recruitment_pending": ""}),
            {},
        )

    def test_unconfirmed_projection_recipient_survives_the_same_run(self):
        pending = {
            "equipment": "博士投影",
            "operator": "魔王",
            "contact_round": 5,
            "recipient_initial_form_observed": False,
            "effect_timing": "unknown",
        }
        previous = {"run_id": "same", "direct_promotion_pending": pending}
        same = merge_receipt(previous, {"run_id": "same", "funds": 2})
        self.assertEqual(
            checkpoint_preparation_transactions(same),
            {"direct_promotion_pending": pending},
        )
        new = merge_receipt(previous, {"run_id": "new"})
        self.assertEqual(checkpoint_preparation_transactions(new), {})
        self.assertEqual(
            checkpoint_preparation_transactions({"direct_promotion_pending": None}),
            {"direct_promotion_pending": None},
        )


class SetupPactEvidenceTests(unittest.TestCase):
    def test_only_verified_boss_advertisement_survives_setup_handoff(self):
        boss = {
            "boss_family_name": "阿利斯泰尔，帝国余晖",
            "boss_advertisement_verified": True,
        }
        self.assertEqual(
            verified_boss_context({**boss, "boss_variant_verified": False}), boss
        )
        self.assertEqual(
            verified_boss_context({"boss_family_name": boss["boss_family_name"]}), {}
        )
        self.assertEqual(
            verified_boss_context({**boss, "boss_advertisement_verified": 1}), {}
        )
        self.assertEqual(verified_boss_context({**boss, "boss_family_name": " "}), {})

    def test_only_reconciled_upgrade_with_valid_level_updates_book(self):
        signed = {"shop_level_before": 3, "shop_level_after": 4}
        self.assertEqual(committed_shop_level("SPAShopUpgradeReconciled", signed), 4)
        self.assertIsNone(committed_shop_level("SPAShopUpgrade", signed))
        self.assertIsNone(
            committed_shop_level(
                "SPAShopUpgradeReconciled", {**signed, "shop_level_after": 6}
            )
        )
        fixed = {"schedule": "phase1_fixed", "shop_level_after": 2}
        self.assertEqual(committed_shop_level("SPAShopUpgradeReconciled", fixed), 2)

    def test_occupied_strategy_requires_a_verified_label(self):
        details = {"occupied_strategy_ids": ["band_mech", "band_mech"]}
        self.assertEqual(
            setup_context_receipt("SPAStrategyOccupiedObserved", details), {}
        )
        details["occupied_label_verified"] = True
        self.assertEqual(
            setup_context_receipt("SPAStrategyOccupiedObserved", details),
            {"occupied_strategy_ids": ["band_mech"]},
        )
        details["occupied_strategy_ids"] = [None]
        self.assertEqual(
            setup_context_receipt("SPAStrategyOccupiedObserved", details), {}
        )

    def test_instruction_receipt_keeps_opening_strategy_for_badges(self):
        opening = setup_context_receipt(
            "SPAStrategyCardSelected",
            {"strategy_id": "band_random", "stage_three_verified": True},
        )
        picked = {
            "opening_strategy_id": "band_random",
            "active_instruction_id": "band_emperor",
            "round": 1,
            "preparation_verified": True,
        }
        self.assertEqual(
            setup_context_receipt(
                "SPAStrategyInstructionReconciled",
                {**picked, "preparation_verified": False},
            ),
            {},
        )
        recovered = checkpoint_preparation_transactions(
            opening | setup_context_receipt("SPAStrategyInstructionReconciled", picked)
        )
        self.assertEqual(recovered["selected_strategy_id"], "band_random")
        self.assertEqual(recovered["active_instruction_id"], "band_emperor")
        self.assertEqual(recovered["active_instruction_round"], 1)

    def test_occupied_cards_survive_same_run_retry_but_not_a_new_game(self):
        previous = {"run_id": "first", "occupied_strategy_ids": ["band_mech"]}
        receipt = {"run_id": "first", "occupied_strategy_ids": ["band_jesica"]}
        self.assertEqual(
            merge_receipt(previous, receipt)["occupied_strategy_ids"],
            ["band_mech", "band_jesica"],
        )
        receipt["run_id"] = "second"
        self.assertEqual(
            merge_receipt(previous, receipt)["occupied_strategy_ids"], ["band_jesica"]
        )

    def test_countdown_advance_does_not_claim_the_requested_pact(self):
        receipt = setup_pact_receipt(
            {
                "core_pact": "阿戈尔",
                "core_selection_mode": "explicit",
                "selection_verified": False,
                "advanced_before_task": True,
                "provisional_core": False,
                "destination_verified": True,
                "stage": "2/3",
            }
        )
        self.assertEqual(receipt["requested_core_pact"], "阿戈尔")
        self.assertEqual(receipt["core_pact"], "")
        self.assertFalse(receipt["core_selection_verified"])
        self.assertTrue(receipt["provisional_core"])

    def test_a_verified_choice_retains_its_evidence(self):
        receipt = setup_pact_receipt(
            {
                "core_pact": "阿戈尔",
                "selection_verified": True,
                "provisional_core": False,
                "stage": "2/3",
            }
        )
        self.assertEqual(receipt["core_pact"], "阿戈尔")
        self.assertTrue(receipt["core_selection_verified"])
        self.assertFalse(receipt["provisional_core"])

    def test_new_native_unverified_receipt_keeps_only_the_request(self):
        receipt = setup_pact_receipt({"core_pact": "", "requested_core_pact": "阿戈尔"})
        self.assertEqual(receipt["requested_core_pact"], "阿戈尔")
        self.assertEqual(receipt["core_pact"], "")
        self.assertTrue(receipt["provisional_core"])

    def test_preselection_gray_groups_are_not_final_bans(self):
        receipt = setup_pact_receipt(
            {
                "core_pact": "阿戈尔",
                "selection_verified": True,
                "disabled_pacts": ["阿戈尔", "灵巧"],
            }
        )
        self.assertFalse(receipt["pact_availability_verified"])
        self.assertEqual(receipt["disabled_pacts"], [])

    def test_final_selected_group_keeps_only_its_verified_bans(self):
        receipt = setup_pact_receipt(
            {
                "core_pact": "阿戈尔",
                "selection_verified": True,
                "availability_after_selection_verified": True,
                "disabled_pacts": ["乌萨斯", "灵巧"],
            }
        )
        self.assertTrue(receipt["pact_availability_verified"])
        self.assertEqual(receipt["disabled_pacts"], ["乌萨斯", "灵巧"])


if __name__ == "__main__":
    unittest.main()
