import json
import unittest
from pathlib import Path

from blackflow_plan_group_audit import audit


class PlanGroupAuditTests(unittest.TestCase):
    def check_groups(self, groups, **extra):
        catalog = {"priority": [{"name": "奶", "opers": [{"name": "波登可"}]}]}
        plan = {
            "stage_name": "fixture",
            "deploy_plan": [{"groups": groups, "location": [1, 2], **extra}],
        }
        return audit(catalog, [("fixture.json", plan)])

    def test_operator_name_filter_cannot_rescue_unknown_groups(self):
        result = self.check_groups(["波登可", "纯奶"], operator_names=["波登可"])
        self.assertEqual(len(result["dead_entries"]), 1)
        self.assertEqual(result["dead_entries"][0]["plan_index"], 0)

    def test_glorious_expedition_admits_typhon_at_the_legal_left_high_tile(self):
        root = Path(__file__).resolve().parents[1] / "resource"
        theme = root / "roguelike" / "BlackFlow"
        stage = json.loads((theme / "autopilot" / "光荣远征.json").read_text(encoding="utf-8"))
        catalog = json.loads((theme / "recruitment.json").read_text(encoding="utf-8"))
        battle = json.loads((root / "battle_data.json").read_text(encoding="utf-8"))
        layout = json.loads(
            (root / "Arknights-Tile-Pos" / "ro6_b_2-obt-roguelike-ro6-level_rogue6_b-2.json").read_text(
                encoding="utf-8"
            )
        )
        plans = stage["deploy_plan"]
        typhon_index = next(i for i, plan in enumerate(plans) if plan.get("operator_names") == ["提丰"])
        generic_index = next(i for i, plan in enumerate(plans) if "卡达" in plan.get("operator_names", []))
        typhon = plans[typhon_index]
        self.assertFalse(audit(catalog, [("光荣远征.json", stage)])["dead_entries"])
        typhon_groups = {
            group["name"] for group in catalog["priority"] if any(oper["name"] == "提丰" for oper in group["opers"])
        }
        self.assertTrue(typhon_groups.intersection(typhon["groups"]))
        self.assertLess(typhon_index, generic_index)
        self.assertEqual(typhon["direction"], "right")
        x, y = typhon["location"]
        self.assertEqual(layout["tiles"][y][x]["buildableType"], 2)
        required = {(column - x, row - y) for column, row in typhon["required_attack_tiles"]}
        for range_id in battle["chars"]["char_2012_typhon"]["rangeId"][1:]:
            self.assertTrue(required <= {tuple(point) for point in battle["ranges"][range_id]})

    def test_mixed_alias_is_reported_without_rejecting_working_group(self):
        result = self.check_groups(["医疗", "奶"])
        self.assertFalse(result["dead_entries"])
        self.assertEqual(result["mixed_alias_entries"][0]["resolved_groups"], ["奶"])

    def test_runtime_worker_needs_no_recruitment_group(self):
        result = self.check_groups(["工人"])
        self.assertFalse(result["dead_entries"])
        self.assertFalse(result["mixed_alias_entries"])

    def test_empty_group_list_has_no_candidate_path(self):
        self.assertEqual(len(self.check_groups([])["dead_entries"]), 1)

    def test_exclusions_do_not_change_declaration_scope(self):
        result = self.check_groups(["奶"], excluded_operator_names=["波登可"])
        self.assertFalse(result["dead_entries"])
        self.assertIn("no roster", result["scope"])


if __name__ == "__main__":
    unittest.main()
