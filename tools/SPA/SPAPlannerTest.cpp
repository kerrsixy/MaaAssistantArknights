#include "Task/MiniGame/SPA/SPAAcquisition.h"
#include "Task/MiniGame/SPA/SPABenchSalePolicy.h"
#include "Task/MiniGame/SPA/SPABossPolicy.h"
#include "Task/MiniGame/SPA/SPABountyPolicy.h"
#include "Task/MiniGame/SPA/SPACombatRole.h"
#include "Task/MiniGame/SPA/SPACombatStats.h"
#include "Task/MiniGame/SPA/SPAAirRoutes.h"
#include "Task/MiniGame/SPA/SPADeploymentReview.h"
#include "Task/MiniGame/SPA/SPADifficultyPolicy.h"
#include "Task/MiniGame/SPA/SPAEconomyPolicy.h"
#include "Task/MiniGame/SPA/SPAEgirPolicy.h"
#include "Task/MiniGame/SPA/SPAEngagementPolicy.h"
#include "Task/MiniGame/SPA/SPAEquipmentCatalogue.h"
#include "Task/MiniGame/SPA/SPAEquipmentPolicy.h"
#include "Task/MiniGame/SPA/SPAGrowth.h"
#include "Task/MiniGame/SPA/SPAGuideRoutes.h"
#include "Task/MiniGame/SPA/SPAJointEmote.h"
#include "Task/MiniGame/SPA/SPALifecycle.h"
#include "Task/MiniGame/SPA/SPALifecycleFrame.h"
#include "Task/MiniGame/SPA/SPAModePolicy.h"
#include "Task/MiniGame/SPA/SPAOpeningControls.h"
#include "Task/MiniGame/SPA/SPAPlacementPolicy.h"
#include "Task/MiniGame/SPA/SPAPreparationDeadline.h"
#include "Task/MiniGame/SPA/SPAPreparationPolicy.h"
#include "Task/MiniGame/SPA/SPAReplacementPolicy.h"
#include "Task/MiniGame/SPA/SPAResultPolicy.h"
#include "Task/MiniGame/SPA/SPARunBatch.h"
#include "Task/MiniGame/SPA/SPASkillPolicy.h"
#include "Task/MiniGame/SPA/SPASpatialGrowthPolicy.h"
#include "Task/MiniGame/SPA/SPAStrategyCatalogue.h"
#include "Task/MiniGame/SPA/SPAStrategyEligibility.h"
#include "Task/MiniGame/SPA/SPASummonPolicy.h"
#include "Task/MiniGame/SPA/SPATerrainModel.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <opencv2/imgcodecs.hpp>
#include <tuple>

#ifdef _WIN32
#include <crtdbg.h>
#include <cstdlib>
#endif

#include "Task/MiniGame/SPA/SPAFormation.h"
#include "Task/MiniGame/SPA/SPAObservation.h"
#include "Task/MiniGame/SPA/SPAPlanner.h"
#include "Task/MiniGame/SPA/SPAProgress.h"
#include "Task/MiniGame/SPA/SPARouteProfile.h"

static void verify_boss_native_replacement_damage()
{
    using namespace asst::spa;
    constexpr int observed_layers = 138; // Verified at N12 m03 R14 preparation.
    constexpr int fielded_ursus = 6;
    const auto outgoing_stats = season_combat_stats("空弦", false);
    const auto incoming_stats = season_combat_stats("真理", false);
    assert(outgoing_stats && incoming_stats);
    ReplacementMember outgoing { "空弦", PlacementRole::Ranged, { "精准", "远见" }, 0, 637, 300, true };
    outgoing.grid_cell = BoardCell { 5, 2 };
    outgoing.route_membership_registered = true;
    outgoing.boss_basic_output_known = true;
    outgoing.boss_basic_range.assign(outgoing_stats->basic_range.begin(), outgoing_stats->basic_range.end());
    outgoing.boss_basic_attack_weight = season_basic_attack_weight(*outgoing_stats, "band_survive", false);
    ReplacementMember incoming { "真理", PlacementRole::Ranged, { "乌萨斯" } };
    incoming.boss_basic_output_known = true;
    incoming.boss_basic_range.assign(incoming_stats->basic_range.begin(), incoming_stats->basic_range.end());
    incoming.boss_basic_attack_weight = season_basic_attack_weight(*incoming_stats, "band_survive", false);
    const std::vector<BoardCell> target { { 7, 2 } };
    const auto choose = [&]() {
        return choose_replacement(
            "乌萨斯",
            { outgoing },
            { incoming },
            {},
            [](const auto&) { return 0; },
            {},
            {},
            {},
            { target, {} });
    };
    assert(!choose().found);
    const auto projected = season_lineup_primary_damage_bonuses("乌萨斯", observed_layers, fielded_ursus, false, true);
    const auto current = season_lineup_primary_damage_bonuses("乌萨斯", observed_layers, fielded_ursus, true, false);
    assert(projected.attack_basis_points == 13'850 && current.attack_basis_points == projected.attack_basis_points);
    incoming.boss_basic_attack_weight = season_basic_attack_weight(*incoming_stats, "band_survive", false, projected);
    const auto exchange = choose();
    assert(exchange.found && exchange.boss_attack_weight_gain > 0 && exchange.boss_attack_facing == 'E');
    assert(season_lineup_primary_damage_bonuses("乌萨斯", observed_layers, 2, false, true).attack_basis_points == 0);
    assert(
        season_lineup_primary_damage_bonuses("乌萨斯", observed_layers, fielded_ursus, false, false)
            .attack_basis_points == 0);
    assert(season_lineup_primary_damage_bonuses("乌萨斯", -1, fielded_ursus, false, true).attack_basis_points == 0);
    assert(
        season_lineup_primary_damage_bonuses("维多利亚", observed_layers, 6, false, true, 2)
            .outgoing_damage_basis_points == 0);
    assert(
        season_lineup_primary_damage_bonuses("维多利亚", observed_layers, 6, true, false, 2).attack_basis_points ==
        8000);
}

static void verify_estimated_stationary_boss_coverage()
{
    using namespace asst::spa;
    const auto terrain = terrain_layout_model("m12", true).value();
    const auto lanes = active_preparation_lanes(terrain, 14);
    const auto objective = boss_objective("假想敌：管", lanes.front().path.back(), 12, false);
    assert(objective.stationary_route && objective.possible_cells.size() == 1);
    const auto spawn = objective.possible_cells.front();
    const auto footprint = estimate_stationary_boss_edge_footprint(terrain.buildable, spawn, true);
    const auto core = estimated_stationary_boss_core(footprint, spawn);
    assert(spawn == BoardCell(10, 3) && footprint.size() == 12 && core.size() == 5);
    assert(estimated_stationary_boss_core(footprint, { 7, 3 }).empty());

    const auto observed =
        [&](const std::string& name, BoardCell cell, char facing, PlacementRole role, bool elite, int attack_weight) {
            const auto stats = season_combat_stats(name, elite).value();
            const bool frontline = role == PlacementRole::Frontline;
            auto placements = frontline ? terrain.ground_route : terrain.buildable;
            if (std::ranges::find(placements, cell) == placements.end()) {
                placements.push_back(cell);
            }
            return DeploymentUnit {
                .id = name,
                .cell = cell,
                .facing = facing,
                .block_count = stats.block_count,
                .frontline = frontline,
                .damage_output = role != PlacementRole::Healer,
                .healer = role == PlacementRole::Healer,
                .range_known = true,
                .local_range = { stats.basic_range.begin(), stats.basic_range.end() },
                .placement_cells = std::move(placements),
                .holds_position = default_skill_holds_position(name, elite),
                .basic_attack_weight = attack_weight,
            };
        };
    // Registered end-of-preparation board. Broad reach counted seven bodies,
    // but none reached a cell within one tile of the catalogue spawn.
    const std::vector field {
        observed("乌啾", { 7, 3 }, 'W', PlacementRole::Healer, false, 123),
        observed("塞雷娅", { 8, 2 }, 'E', PlacementRole::Frontline, false, 323),
        observed("复奏", { 6, 1 }, 'E', PlacementRole::Ranged, false, 958),
        observed("折光", { 5, 2 }, 'E', PlacementRole::Ranged, true, 1279),
        observed("星极", { 7, 2 }, 'E', PlacementRole::Frontline, false, 412),
        observed("空弦", { 7, 1 }, 'S', PlacementRole::Ranged, false, 427),
        observed("车尔尼", { 8, 4 }, 'E', PlacementRole::Frontline, true, 1382),
        observed("黑键", { 5, 3 }, 'E', PlacementRole::Ranged, true, 1628),
    };
    assert(stationary_boss_attackers(field, footprint) == 7 && stationary_boss_attackers(field, core) == 0);
    const auto plan = propose_deployment(
        field,
        lanes,
        terrain.buildable,
        4000,
        {},
        footprint,
        {},
        {},
        8,
        {},
        false,
        {},
        {},
        false,
        false,
        core);
    assert(plan.input_complete && plan.estimated_boss_core_attack_improvement > 0);
    assert(stationary_boss_attackers(plan.units, core) >= 5);
    const auto inputs = sequence_deployment(field, plan.units);
    assert(deployment_input_steps_with_facing_repairs(inputs) <= 8 && deployment_change_worth_input(plan, inputs));

    ReplacementMember ebenholz { "黑键", PlacementRole::Ranged };
    ebenholz.boss_basic_attack_weight = *field.back().basic_attack_weight;
    ebenholz.boss_basic_range = field.back().local_range;
    const auto broad = replacement_boss_attack(ebenholz, field.back().cell, { footprint, {}, true }, 'E');
    const ReplacementBossTargets focused { footprint, {}, true, core };
    const auto edge = replacement_boss_attack(ebenholz, field.back().cell, focused, 'E');
    const auto in_range = replacement_boss_attack(ebenholz, plan.units.back().cell, focused, 'E');
    assert(edge.weight * 2 == broad.weight && in_range.weight == broad.weight);
}

static void verify_recorded_regular_wave_defence()
{
    using namespace asst::spa;
    const auto terrain = terrain_layout_model("m03");
    assert(terrain);
    const auto lanes = active_preparation_lanes(*terrain, 7);
    const auto season_unit = [&](const std::string& name,
                                 BoardCell cell,
                                 char facing,
                                 PlacementRole role,
                                 bool healable = true,
                                 bool elite = false) {
        const auto stats = season_combat_stats(name, elite);
        assert(stats);
        return DeploymentUnit {
            .id = name,
            .cell = cell,
            .facing = facing,
            .block_count = stats->block_count,
            .frontline = role == PlacementRole::Frontline,
            .damage_output = role != PlacementRole::Healer,
            .healer = role == PlacementRole::Healer,
            .range_known = true,
            .local_range = { stats->basic_range.begin(), stats->basic_range.end() },
            .placement_cells = role == PlacementRole::Frontline ? terrain->ground_route : terrain->buildable,
            .accepts_direct_healing = healable,
            .holds_position = default_skill_holds_position(name, elite),
        };
    };
    const std::vector<DeploymentUnit> field {
        season_unit("初雪", { 7, 3 }, 'W', PlacementRole::Ranged),
        season_unit("瑰盐", { 5, 4 }, 'E', PlacementRole::Healer),
        season_unit("折桠", { 8, 4 }, 'E', PlacementRole::Frontline, false),
        season_unit("奥尔佳", { 6, 3 }, 'E', PlacementRole::Frontline),
        season_unit("渡桥", { 6, 4 }, 'E', PlacementRole::Ranged),
        season_unit("旅骨", { 5, 3 }, 'E', PlacementRole::Ranged),
        season_unit("烈夏", { 7, 4 }, 'E', PlacementRole::Frontline),
        season_unit("真理", { 7, 2 }, 'S', PlacementRole::Ranged),
    };
    const auto before = review_deployment(field, lanes, terrain->buildable);
    auto historical_target = field;
    historical_target[1].cell = { 8, 3 };
    historical_target[1].facing = 'W';
    historical_target[2].cell = { 4, 4 };
    historical_target[5].cell = { 8, 2 };
    historical_target[5].facing = 'W';
    const auto after = review_deployment(historical_target, lanes, terrain->buildable);
    assert(before.complete && after.complete && lanes.size() == 2);
    assert(before.lanes.back().blocker == "折桠" && before.lanes.back().has_supported_reserve);
    assert(after.lanes.back().blocker == "烈夏" && !after.lanes.back().has_supported_reserve);
    assert(before.lanes.back().first_block_capacity == 3 && after.lanes.back().first_block_capacity == 2);
    assert(after.balanced_block_capacity > before.balanced_block_capacity);
    const auto prefer_historical_target = [&](const auto& candidate) {
        return candidate[1].cell == historical_target[1].cell && candidate[2].cell == historical_target[2].cell &&
                       candidate[5].cell == historical_target[5].cell
                   ? 10'000
                   : 0;
    };
    const auto healing_preference = [](const auto& candidate) {
        return -550 * static_cast<int>(uncovered_healable_allies(candidate).size());
    };
    // The 10-point N12 m03 round-seven loss used a single healer and all
    // four blockers inside the same three-by-three footprint.
    auto lower_kada = season_unit("卡达", { 4, 3 }, 'E', PlacementRole::Ranged);
    auto upper_kada = season_unit("卡达", { 5, 1 }, 'W', PlacementRole::Ranged);
    lower_kada.id = "卡达#4.3";
    upper_kada.id = "卡达#5.1";
    const std::vector<DeploymentUnit> exposed_field {
        lower_kada,
        upper_kada,
        season_unit("哈洛德", { 3, 3 }, 'E', PlacementRole::Healer),
        season_unit("渡桥", { 8, 3 }, 'W', PlacementRole::Ranged),
        season_unit("瑕光", { 5, 4 }, 'E', PlacementRole::Frontline),
        season_unit("砾", { 3, 4 }, 'E', PlacementRole::Frontline),
        season_unit("野鬃", { 4, 4 }, 'E', PlacementRole::Frontline),
        season_unit("霜叶", { 5, 3 }, 'E', PlacementRole::Frontline),
    };
    const auto backed_up = propose_deployment(
        exposed_field,
        lanes,
        terrain->buildable,
        1200,
        healing_preference,
        {},
        {},
        {},
        3,
        {},
        true,
        {},
        {},
        true);
    assert(backed_up.input_complete && backed_up.ground_splash_backup_improvement > 0);
    assert(
        std::ranges::all_of(
            review_deployment(backed_up.units, lanes, terrain->buildable).lanes,
            &LaneCoverage::has_single_block_gate_guard));
    const auto proposal = propose_deployment(
        field,
        lanes,
        terrain->buildable,
        1200,
        healing_preference,
        {},
        {},
        prefer_historical_target,
        3,
        {},
        true);
    const auto proposed = review_deployment(proposal.units, lanes, terrain->buildable);
    assert(proposal.improved && proposed.complete);
    assert(
        proposed.lanes.back().has_supported_reserve ||
        proposed.lanes.back().first_block_capacity >= before.lanes.back().first_block_capacity);

    // N12 m03 R6: moving Fang to the gate improved pooled capacity. Both
    // routes lost the single-block guard without strengthening first contact.
    const std::vector<DeploymentUnit> with_gate_guard {
        season_unit("地灵", { 5, 3 }, 'N', PlacementRole::Ranged),
        season_unit("慕斯", { 3, 4 }, 'E', PlacementRole::Frontline),
        season_unit("拜松", { 4, 4 }, 'E', PlacementRole::Frontline),
        season_unit("摆渡人", { 6, 3 }, 'S', PlacementRole::Frontline),
        season_unit("星源", { 3, 3 }, 'E', PlacementRole::Ranged),
        season_unit("车尔尼", { 6, 2 }, 'E', PlacementRole::Frontline),
        season_unit("陨星", { 5, 1 }, 'S', PlacementRole::Ranged),
        season_unit("风絮", { 4, 3 }, 'E', PlacementRole::Healer),
    };
    auto gate_replaced = with_gate_guard;
    gate_replaced[0].cell = { 6, 3 };
    gate_replaced[1].cell = { 5, 3 };
    gate_replaced[1].facing = 'S';
    gate_replaced[3].cell = { 3, 4 };
    gate_replaced[3].facing = 'E';
    const auto guarded_review = review_deployment(with_gate_guard, lanes, terrain->buildable);
    const auto replaced_review = review_deployment(gate_replaced, lanes, terrain->buildable);
    assert(guarded_review.complete && replaced_review.complete);
    assert(replaced_review.balanced_block_capacity > guarded_review.balanced_block_capacity);
    assert(std::ranges::all_of(guarded_review.lanes, &LaneCoverage::has_single_block_gate_guard));
    assert(std::ranges::none_of(replaced_review.lanes, &LaneCoverage::has_single_block_gate_guard));
    assert(replacement_preserves_gate_guard(guarded_review, guarded_review));
    assert(!replacement_preserves_gate_guard(guarded_review, replaced_review));
    auto one_block_replacement = with_gate_guard;
    one_block_replacement[1].id = "Eligible one-block replacement";
    assert(replacement_preserves_gate_guard(
        guarded_review,
        review_deployment(one_block_replacement, lanes, terrain->buildable)));
    const auto guarded_proposal = propose_deployment(
        with_gate_guard,
        lanes,
        terrain->buildable,
        1200,
        healing_preference,
        {},
        {},
        {},
        3,
        {},
        true);
    assert(guarded_proposal.gate_guard_lanes_improvement >= 0);

    // N12 m03 R9 before any subsequent movement. The second medic inherited
    // Angela's position. Re-play both rosters on the same ground paths.
    const auto combatant =
        [&](const std::string& name, BoardCell cell, char facing, PlacementRole role, bool elite = false) {
            auto unit = season_unit(name, cell, facing, role, true, elite);
            unit.basic_attack_weight =
                season_basic_attack_weight(*season_combat_stats(name, elite), "band_fang", elite);
            unit.facing_known = facing != '\0';
            unit.facing = unit.facing_known ? facing : 'E';
            unit.range_known = unit.facing_known;
            unit.damage_output = unit.damage_output && unit.range_known;
            return unit;
        };
    const std::vector<DeploymentUnit> exposed_swap_field {
        combatant("安哲拉", { 7, 2 }, 'S', PlacementRole::Ranged),
        combatant("复奏", { 7, 3 }, '\0', PlacementRole::Ranged, true),
        combatant("拉普兰德", { 5, 4 }, 'E', PlacementRole::Frontline),
        combatant("旅骨", { 4, 4 }, 'N', PlacementRole::Ranged),
        combatant("深靛", { 8, 3 }, 'W', PlacementRole::Ranged, true),
        combatant("砾", { 3, 4 }, 'E', PlacementRole::Frontline),
        combatant("蓝毒", { 4, 3 }, 'E', PlacementRole::Ranged),
        combatant("褐果", { 5, 1 }, 'S', PlacementRole::Healer),
    };
    const auto round_nine_lanes = active_preparation_lanes(*terrain, 9);
    const auto exposure = review_deployment(exposed_swap_field, round_nine_lanes, terrain->buildable);
    auto second_medic_field = exposed_swap_field;
    second_medic_field.front() = combatant("流明", { 7, 2 }, 'W', PlacementRole::Healer);
    const auto second_medic = review_deployment(second_medic_field, round_nine_lanes, terrain->buildable);
    assert(exposure.complete && second_medic.complete);
    assert(exposure.balanced_block_capacity == second_medic.balanced_block_capacity);
    assert(exposure.weakest_lane_attack_weight == 1672 && second_medic.weakest_lane_attack_weight == 1359);

    // N12 m03 R13. Olga's elite form and cell were verified after
    // promotion, but her facing was unknown at the lower ingress.
    {
        auto field = std::vector {
            combatant("乌啾", { 7, 2 }, 'S', PlacementRole::Healer, true),
            combatant("奥尔佳", { 6, 4 }, 'E', PlacementRole::Frontline, true),
            combatant("折桠", { 5, 4 }, 'E', PlacementRole::Frontline, true),
            combatant("泡泡", { 6, 1 }, 'E', PlacementRole::Frontline),
            combatant("烈夏", { 4, 4 }, 'N', PlacementRole::Ranged, true),
            combatant("真理", { 7, 3 }, 'N', PlacementRole::Ranged, true),
            combatant("空弦", { 6, 2 }, 'E', PlacementRole::Ranged),
            combatant("赫拉格", { 3, 4 }, 'E', PlacementRole::Frontline),
        };
        for (auto& unit : field) {
            unit.movable = false;
            unit.placement_cells = { unit.cell };
        }
        field[1].facing_known = false;
        field[1].movable = true;
        const auto late_lanes = active_preparation_lanes(*terrain, 13);
        const auto before = review_deployment(field, late_lanes, terrain->buildable);
        const auto plan = propose_deployment(field, late_lanes, terrain->buildable, 1200, {}, {}, {}, {}, 1, {}, true);
        const auto after = review_deployment(plan.units, late_lanes, terrain->buildable);
        const auto sequence = sequence_deployment(field, plan.units);
        assert(before.complete && after.complete && before.lanes.back().blocker == "奥尔佳");
        assert(after.lanes.back().blocker == "奥尔佳" && after.lanes.back().healers == before.lanes.back().healers);
        assert(replacement_preserves_gate_guard(before, after));
        assert(sequence.complete && sequence.steps.size() == 1 && sequence.steps[0].kind == DeploymentStepKind::Face);
        assert(sequence.steps[0].unit == "奥尔佳" && sequence.steps[0].facing == 'E');
        assert(deployment_change_worth_input(plan, sequence));
    }

    // N12 m02 R10: the two ground entrances share one final blue-gate guard.
    const auto m02 = terrain_layout_model("m02").value();
    const auto m02_round_ten = active_preparation_lanes(m02, 10);
    std::vector<DeploymentUnit> m02_field {
        combatant("Miss.Christine", { 4, 3 }, 'E', PlacementRole::Ranged, true),
        combatant("凯瑟琳", { 4, 4 }, 'E', PlacementRole::Frontline),
        combatant("夜莺", { 4, 2 }, 'S', PlacementRole::Healer),
        combatant("水灯心", { 5, 3 }, 'W', PlacementRole::Ranged),
        combatant("慕斯", { 3, 4 }, 'E', PlacementRole::Frontline),
        combatant("摆渡人", { 5, 4 }, 'E', PlacementRole::Frontline, true),
        combatant("涤火杰西卡", { 3, 3 }, 'N', PlacementRole::Frontline),
        combatant("空弦", { 5, 2 }, 'W', PlacementRole::Ranged),
    };
    for (auto& unit : m02_field) {
        unit.placement_cells = unit.frontline ? m02.ground_route : m02.buildable;
    }
    constexpr BoardCell m02_gate_approach { 3, 4 };
    const auto prefer_more_gate_capacity = [m02_gate_approach](const std::vector<DeploymentUnit>& candidate) {
        const auto guard = std::ranges::find(candidate, m02_gate_approach, &DeploymentUnit::cell);
        return guard != candidate.end() && guard->block_count > 1 ? 10'000 : 0;
    };
    const auto m02_before = review_deployment(m02_field, m02_round_ten, m02.buildable);
    const auto m02_plan = propose_deployment(
        m02_field,
        m02_round_ten,
        m02.buildable,
        1200,
        healing_preference,
        {},
        {},
        prefer_more_gate_capacity,
        3,
        {},
        true,
        {},
        {},
        true);
    const auto m02_after = review_deployment(m02_plan.units, m02_round_ten, m02.buildable);
    assert(m02_before.complete && m02_after.complete && m02_before.lanes.size() == 2);
    assert(std::ranges::all_of(m02_before.lanes, &LaneCoverage::has_single_block_gate_guard));
    assert(replacement_preserves_gate_guard(m02_before, m02_after));
    assert(std::ranges::all_of(m02_after.lanes, [&](const auto& lane) {
        return lane.nominal_gate_guard_cell == m02_gate_approach && lane.blocker != "慕斯";
    }));
    auto m02_unguarded = m02_field;
    std::swap(m02_unguarded[4].cell, m02_unguarded[6].cell);
    const auto m02_repair =
        propose_deployment(m02_unguarded, m02_round_ten, m02.buildable, 1200, {}, {}, {}, {}, 2, {}, true);
    const auto m02_repaired = review_deployment(m02_repair.units, m02_round_ten, m02.buildable);
    assert(std::ranges::all_of(m02_repaired.lanes, [&](const auto& lane) {
        return lane.nominal_gate_guard_cell == m02_gate_approach && lane.blocker != "慕斯";
    }));
    assert(deployment_change_worth_input(m02_repair, sequence_deployment(m02_unguarded, m02_repair.units)));

    {
        // N12 m12 R10 had a clean preceding wave. The gate and the lower
        // contact still shared one interruption footprint.
        const auto m12 = terrain_layout_model("m12").value();
        const auto m12_lanes = active_preparation_lanes(m12, 10);
        auto m12_field = std::vector {
            season_unit("乌啾", { 4, 2 }, 'S', PlacementRole::Healer),
            season_unit("塞雷娅", { 5, 3 }, 'N', PlacementRole::Frontline),
            season_unit("复奏", { 7, 3 }, 'E', PlacementRole::Ranged),
            season_unit("折光", { 5, 2 }, 'E', PlacementRole::Ranged, true, true),
            season_unit("星极", { 3, 4 }, 'E', PlacementRole::Frontline),
            season_unit("空弦", { 3, 3 }, 'E', PlacementRole::Ranged),
            season_unit("车尔尼", { 5, 1 }, 'W', PlacementRole::Frontline, true, true),
            season_unit("黑键", { 4, 3 }, 'E', PlacementRole::Ranged, true, true),
        };
        for (auto& unit : m12_field) {
            unit.placement_cells = unit.frontline ? m12.ground_route : m12.buildable;
            unit.can_attack_air = !unit.frontline && !unit.healer;
            const bool elite = unit.id == "折光" || unit.id == "车尔尼" || unit.id == "黑键";
            unit.basic_attack_weight =
                season_basic_attack_weight(*season_combat_stats(unit.id, elite), "band_fang", elite);
        }
        const auto keep_current_adjacency = [](const auto& formation) {
            return formation[1].cell == BoardCell { 5, 3 } ? 5000 : 0;
        };
        const auto m12_air = solo_regulation_air_routes(10);
        const auto plan_m12 = [&](int input_steps) {
            return propose_deployment(
                m12_field,
                m12_lanes,
                m12.buildable,
                1200,
                {},
                {},
                {},
                keep_current_adjacency,
                input_steps,
                {},
                true,
                {},
                m12_air);
        };
        assert(plan_m12(1).ground_splash_backup_improvement == 0);
        const auto m12_plan = plan_m12(3);
        assert(m12_plan.input_complete && m12_plan.ground_splash_backup_improvement == 1);
        assert(m12_plan.units[0].cell == BoardCell(5, 3) && m12_plan.units[1].cell == BoardCell(6, 4));
        const auto m12_before = review_deployment(m12_field, m12_lanes, m12.buildable);
        const auto m12_after = review_deployment(m12_plan.units, m12_lanes, m12.buildable);
        assert(replacement_preserves_gate_guard(m12_before, m12_after));
        assert(replacement_preserves_first_contact(m12_before, m12_after));
        assert(replacement_preserves_lane_healing(m12_before, m12_after));
        assert(m12_plan.air_exit_improvement >= 0 && m12_plan.air_approach_improvement >= 0);
        const auto m12_steps = sequence_deployment(m12_field, m12_plan.units);
        assert(
            deployment_input_steps_with_facing_repairs(m12_steps) == 2 &&
            deployment_change_worth_input(m12_plan, m12_steps));
    }

    // The final registered N12 m03 R12 board had two blockers across both
    // paths. Elite Wendy was benched. Test placing her in the occupied
    // alchemist's cell without changing the gate guard or first contact.
    const std::vector<DeploymentUnit> flooded_field {
        combatant("历阵锐枪芬", { 3, 4 }, 'E', PlacementRole::Frontline),
        combatant("拉普兰德", { 5, 4 }, 'E', PlacementRole::Frontline),
        combatant("旅骨", { 4, 4 }, 'N', PlacementRole::Ranged),
        combatant("流明", { 7, 2 }, 'W', PlacementRole::Healer),
        combatant("深靛", { 8, 3 }, 'W', PlacementRole::Ranged, true),
        combatant("莎草", { 7, 3 }, 'W', PlacementRole::Healer),
        combatant("蓝毒", { 4, 3 }, 'E', PlacementRole::Ranged, true),
        combatant("褐果", { 5, 1 }, 'S', PlacementRole::Healer),
    };
    const auto round_twelve_lanes = active_preparation_lanes(*terrain, 12);
    const auto prior_line = review_deployment(flooded_field, round_twelve_lanes, terrain->buildable);
    auto extra_blocker_field = flooded_field;
    extra_blocker_field[2] = combatant("温蒂", { 4, 4 }, '\0', PlacementRole::Frontline, true);
    const auto extra_blocker = review_deployment(extra_blocker_field, round_twelve_lanes, terrain->buildable);
    assert(prior_line.complete && extra_blocker.complete);
    assert(prior_line.unique_route_block_capacity == 3 && extra_blocker.unique_route_block_capacity == 5);
    assert(replacement_preserves_gate_guard(prior_line, extra_blocker));
    assert(replacement_ground_reinforcement_value(prior_line, extra_blocker) == 3000);
    auto no_covered_contact = extra_blocker;
    for (auto& lane : no_covered_contact.lanes) {
        lane.healers.clear();
    }
    assert(replacement_ground_reinforcement_value(prior_line, no_covered_contact) == 0);
    auto weak_attack = extra_blocker;
    weak_attack.weakest_lane_attack_weight = prior_line.weakest_lane_attack_weight / 2;
    assert(replacement_ground_reinforcement_value(prior_line, weak_attack) == 0);

    // N12 m12 R8 after the two Ursus replacements. The extra exchange
    // reduced the upper first contact while the lower lane kept its hold.
    const auto m12 = terrain_layout_model("m12").value();
    const auto m12_lanes = active_preparation_lanes(m12, 8);
    std::vector<DeploymentUnit> m12_field {
        combatant("折桠", { 4, 3 }, 'E', PlacementRole::Frontline),
        combatant("赫拉格", { 3, 4 }, 'E', PlacementRole::Frontline),
        combatant("拉普兰德", { 5, 2 }, 'S', PlacementRole::Frontline),
        combatant("夏栎", { 4, 4 }, 'N', PlacementRole::Frontline),
        combatant("渡桥", { 3, 2 }, 'E', PlacementRole::Ranged),
        combatant("维伊", { 4, 2 }, 'S', PlacementRole::Ranged),
        combatant("真理", { 7, 3 }, 'W', PlacementRole::Ranged),
        combatant("莎草", { 3, 3 }, 'E', PlacementRole::Healer),
    };
    m12_field[0].accepts_direct_healing = false;
    m12_field[1].accepts_direct_healing = false;
    const auto m12_before = review_deployment(m12_field, m12_lanes, m12.buildable);
    m12_field[2] = combatant("杰克", { 5, 2 }, 'E', PlacementRole::Frontline);
    const auto m12_after = review_deployment(m12_field, m12_lanes, m12.buildable);
    assert(m12_before.complete && m12_after.complete);
    assert(m12_before.lanes.front().first_block_capacity == 2 && m12_after.lanes.front().first_block_capacity == 1);
    assert(replacement_preserves_ground_hold(m12_before, m12_after));
    assert(!replacement_preserves_first_contact(m12_before, m12_after));
    auto compensated_contact = m12_after;
    compensated_contact.lanes.front().engagement_attack_weight = 2 * m12_before.lanes.front().engagement_attack_weight;
    assert(replacement_preserves_first_contact(m12_before, compensated_contact));
    compensated_contact.lanes.front() = m12_after.lanes.front();
    compensated_contact.lanes.front().supported_reserve_block_capacity =
        m12_before.lanes.front().supported_reserve_block_capacity + 1;
    assert(replacement_preserves_first_contact(m12_before, compensated_contact));
}

static void verify_regulation_air_route_geometry()
{
    using namespace asst::spa;
    const std::array<int, 13> path_counts { 1, 1, 1, 2, 3, 3, 3, 4, 3, 3, 5, 4, 4 };
    for (std::size_t index = 0; index < path_counts.size(); ++index) {
        const auto round_paths = solo_regulation_air_routes(static_cast<int>(index) + 1);
        assert(round_paths.size() == path_counts[index]);
        for (const auto& path : round_paths) {
            for (const auto& board : BoardTerrains) {
                assert(board.rows[path.front().second][path.front().first] == 'S');
                assert(board.rows[path.back().second][path.back().first] == 'E');
            }
        }
    }
    assert(solo_regulation_air_routes(0).empty() && solo_regulation_air_routes(14).empty());

    const auto air_unit = [](const std::string& name, BoardCell cell, char facing) {
        const auto stats = season_combat_stats(name, false);
        assert(stats);
        return DeploymentUnit { .id = name,
                                .cell = cell,
                                .facing = facing,
                                .damage_output = true,
                                .range_known = true,
                                .local_range = { stats->basic_range.begin(), stats->basic_range.end() },
                                .placement_cells = { cell },
                                .can_attack_air = true };
    };
    // Registered shooters in m03 round 9 of n12-ursus-hud-fresh-20261127.
    auto shooters = std::vector { air_unit("空弦", { 6, 3 }, 'W'),
                                  air_unit("艾雅法拉", { 5, 3 }, 'W'),
                                  air_unit("星源", { 5, 1 }, 'S') };
    const auto paths = solo_regulation_air_routes(9);
    const auto before = review_air_routes(shooters, paths);
    assert(before.uncovered_approaches == 3 && before.uncovered_exits == 0);
    shooters[0].facing = 'E';
    const auto after = review_air_routes(shooters, paths);
    assert(after.uncovered_approaches == 0 && after.uncovered_exits == 0);
    shooters[0].can_attack_air = false;
    assert(review_air_routes(shooters, paths).uncovered_approaches == 3);
    shooters[0].can_attack_air = true;
    shooters[0].facing_known = false;
    assert(review_air_routes(shooters, paths).uncovered_approaches == 3);

    // One action can repair the air approach while a separate hold point
    // stays outside the shooter's range in all of the candidate directions.
    auto single = air_unit("空弦", { 6, 3 }, 'W');
    const std::vector<DeploymentUnit> field { single,
                                              { .id = "Ground blocker",
                                                .cell = { 2, 3 },
                                                .block_count = 2,
                                                .frontline = true,
                                                .placement_cells = { { 2, 3 } } },
                                              { .id = "Air exit cover",
                                                .cell = { 3, 3 },
                                                .damage_output = true,
                                                .range_known = true,
                                                .local_range = { { 0, 1 }, { 0, -1 }, { 1, -1 } },
                                                .placement_cells = { { 3, 3 } },
                                                .movable = false,
                                                .can_attack_air = true } };
    const std::vector<DeploymentLane> lanes { { "ground", { { 2, 2 }, { 2, 3 }, { 2, 4 } } } };
    const std::vector<BoardCell> cells { { 2, 3 }, { 3, 3 }, { 6, 3 } };
    const auto plan = propose_deployment(field, lanes, cells, 120, {}, {}, {}, {}, 1, {}, true, {}, paths);
    assert(plan.air_approach_improvement == 3 && plan.air_exit_improvement == 0);
    assert(plan.units[0].facing == 'E');
    const auto sequence = sequence_deployment(field, plan.units);
    assert(sequence.steps.size() == 1 && deployment_change_worth_input(plan, sequence));

    const auto boss_plan =
        propose_deployment(field, lanes, cells, 120, {}, { { 4, 3 } }, {}, {}, 1, {}, true, {}, paths);
    assert(boss_plan.air_approach_improvement == 0 && boss_plan.air_waypoints_improvement == 0);

    // m04 R3 live: Fang and the blockers held, while drones passed into the goal.
    // Re-evaluate the only shooter with the three ground positions fixed.
    const auto m04 = terrain_layout_model("m04");
    assert(m04);
    auto angela = air_unit("安哲拉", { 6, 2 }, 'S');
    angela.basic_attack_weight = season_basic_attack_weight(*season_combat_stats("安哲拉", false), "band_fang", false);
    angela.placement_cells = m04->buildable;
    const auto ground = [](const std::string& name, BoardCell cell, int block) {
        const auto stats = season_combat_stats(name, name == "野鬃");
        assert(stats);
        return DeploymentUnit { .id = name,
                                .cell = cell,
                                .block_count = block,
                                .frontline = true,
                                .damage_output = true,
                                .range_known = true,
                                .local_range = { stats->basic_range.begin(), stats->basic_range.end() },
                                .placement_cells = { cell },
                                .movable = false };
    };
    // m06 R9 live: an east-facing adjustment reopened all three air exits.
    const auto m06 = terrain_layout_model("m06").value();
    const auto m06_lanes = active_preparation_lanes(m06, 9);
    auto lower_hold = ground("烈夏", { 7, 4 }, 2);
    lower_hold.can_attack_air = true;
    auto air_exit_hold = air_unit("维伊", { 6, 3 }, 'E');
    const auto m06_field = std::vector {
        air_unit("空弦", { 8, 2 }, 'S'),
        air_unit("真理", { 8, 3 }, 'E'),
        air_exit_hold,
        lower_hold,
        ground("奥尔佳", { 6, 4 }, 2),
        ground("折桠", { 5, 4 }, 3),
        ground("杰克", { 3, 4 }, 1),
    };
    const auto m06_before = review_deployment(m06_field, m06_lanes, m06.buildable);
    assert(review_air_routes(m06_field, paths).uncovered_exits == 3);
    const auto m06_plan =
        propose_deployment(m06_field, m06_lanes, m06.buildable, 1200, {}, {}, {}, {}, 1, {}, true, {}, paths, true);
    assert(m06_plan.air_exit_improvement == 3);
    assert(replacement_preserves_gate_guard(m06_before, review_deployment(m06_plan.units, m06_lanes, m06.buildable)));
    assert(deployment_change_worth_input(m06_plan, sequence_deployment(m06_field, m06_plan.units)));

    // m06 R10 live: both routes reached the same frontline and the separate
    // one-block guard remained, but one interruption could leave only that guard.
    auto reserve = ground("折桠", { 5, 4 }, 3);
    reserve.movable = true;
    reserve.accepts_direct_healing = false;
    reserve.placement_cells = { { 5, 4 }, { 4, 4 } };
    auto medic = air_unit("乌啾", { 5, 3 }, 'E');
    medic.healer = true;
    medic.damage_output = false;
    const auto m06_round_ten_lanes = active_preparation_lanes(m06, 10);
    const auto m06_round_ten_paths = solo_regulation_air_routes(10);
    const auto ground_pressure_field = std::vector {
        reserve,
        ground("杰克", { 3, 4 }, 1),
        lower_hold,
        medic,
        air_unit("空弦", { 6, 3 }, 'W'),
        air_unit("真理", { 8, 3 }, 'E'),
        air_unit("维伊", { 8, 2 }, 'W'),
        air_unit("渡桥", { 6, 4 }, 'E'),
    };
    const auto pressure_before = review_deployment(ground_pressure_field, m06_round_ten_lanes, m06.buildable);
    const auto pressure_plan = propose_deployment(
        ground_pressure_field,
        m06_round_ten_lanes,
        m06.buildable,
        256,
        {},
        {},
        {},
        {},
        1,
        {},
        true,
        {},
        m06_round_ten_paths,
        true);
    assert(pressure_plan.ground_splash_backup_improvement == 0);
    assert(pressure_plan.ground_splash_single_block_lanes_improvement == 2);
    assert(pressure_plan.units.front().cell == BoardCell(4, 4));
    const auto pressure_after = review_deployment(pressure_plan.units, m06_round_ten_lanes, m06.buildable);
    assert(replacement_preserves_gate_guard(pressure_before, pressure_after));
    assert(replacement_preserves_lane_healing(pressure_before, pressure_after));
    assert(
        deployment_change_worth_input(pressure_plan, sequence_deployment(ground_pressure_field, pressure_plan.units)));

    const std::vector m04_field { angela,
                                  ground("幽灵鲨", { 4, 3 }, 2),
                                  ground("摆渡人", { 5, 3 }, 2),
                                  ground("野鬃", { 3, 4 }, 1) };
    const auto m04_lanes = active_preparation_lanes(*m04, 3);
    const auto m04_paths = solo_regulation_air_routes(3);
    const auto m04_before = review_deployment(m04_field, m04_lanes, m04->buildable);
    const auto m04_air_before = review_air_routes(m04_field, m04_paths);
    assert(m04_before.lanes.front().has_single_block_gate_guard);
    assert(m04_air_before.covered_waypoints == 3);
    assert(m04_air_before.weakest_sampled_attack_weight == 10 * *angela.basic_attack_weight);
    const auto m04_plan =
        propose_deployment(m04_field, m04_lanes, m04->buildable, 1200, {}, {}, {}, {}, 1, {}, true, {}, m04_paths);
    assert(m04_plan.air_weakest_sampled_attack_improvement > 0);
    assert(m04_plan.air_exit_improvement == 0 && m04_plan.gate_guard_lanes_improvement == 0);
    const auto m04_sequence = sequence_deployment(m04_field, m04_plan.units);
    assert(m04_sequence.steps.size() == 1 && deployment_change_worth_input(m04_plan, m04_sequence));

    // m04 R7: the only basic anti-air operator held all exits before the
    // ground plan moved her ahead. The recorded positions left all exits open.
    auto fin = ground("历阵锐枪芬", { 5, 2 }, 1);
    fin.movable = true;
    fin.placement_cells = m04->ground_route;
    auto greythroat = air_unit("灰喉", { 3, 3 }, 'E');
    greythroat.placement_cells = m04->buildable;
    auto tin_man = air_unit("锡人", { 4, 2 }, 'E');
    tin_man.can_attack_air = false;
    tin_man.placement_cells = m04->buildable;
    auto citron = air_unit("褐果", { 3, 2 }, 'E');
    citron.healer = true;
    citron.damage_output = false;
    citron.movable = false;
    auto estelle = ground("艾丝黛尔", { 6, 2 }, 2);
    estelle.facing = 'S';
    auto ferryman = ground("摆渡人", { 4, 4 }, 2);
    ferryman.facing = 'N';
    const std::vector m04_round_seven_field {
        fin, greythroat, tin_man, citron, estelle, ferryman, ground("瑕光", { 4, 3 }, 3), ground("野鬃", { 3, 4 }, 1),
    };
    const auto m04_round_seven_paths = solo_regulation_air_routes(7);
    const auto m04_round_seven_lanes = active_preparation_lanes(*m04, 7);
    auto historical_replan = m04_round_seven_field;
    historical_replan[0].cell = { 4, 2 };
    historical_replan[0].facing = 'S';
    historical_replan[1].cell = { 5, 2 };
    historical_replan[2].cell = { 3, 3 };
    assert(review_air_routes(m04_round_seven_field, m04_round_seven_paths).uncovered_exits == 0);
    assert(review_air_routes(historical_replan, m04_round_seven_paths).uncovered_exits == 3);
    const auto retained_air = propose_deployment(
        m04_round_seven_field,
        m04_round_seven_lanes,
        m04->buildable,
        1200,
        {},
        {},
        {},
        {},
        3,
        {},
        true,
        {},
        m04_round_seven_paths);
    assert(retained_air.input_complete && retained_air.air_exit_improvement >= 0);
    assert(review_air_routes(retained_air.units, m04_round_seven_paths).uncovered_exits == 0);

    // m04 R9: every exit had one firing opportunity, but the same shooter
    // provided all of them. Carnelian's default attack is conditional.
    auto far_tooth = air_unit("远牙", { 5, 2 }, 'S');
    auto grey_at_contact = air_unit("灰喉", { 5, 3 }, 'E');
    const auto only_one_at_exit = review_air_routes({ far_tooth, grey_at_contact }, paths);
    assert(only_one_at_exit.uncovered_exits == 0 && only_one_at_exit.exits_without_backup == 3);
    far_tooth.can_attack_air = false;
    const auto far_tooth_disabled = review_air_routes({ far_tooth, grey_at_contact }, paths);
    assert(far_tooth_disabled.uncovered_exits == 3 && far_tooth_disabled.exits_without_backup == 3);
    far_tooth.can_attack_air = true;
    grey_at_contact.facing = 'W';
    assert(review_air_routes({ far_tooth, grey_at_contact }, paths).exits_without_backup == 0);

    // Each mobile shooter can cover the other's previous job. Only the
    // paired positions add backup without losing an approach or an exit.
    auto paired_grey = air_unit("灰喉", { 5, 2 }, 'E');
    paired_grey.placement_cells = { { 5, 2 }, { 5, 3 } };
    auto paired_far = air_unit("远牙", { 4, 2 }, 'S');
    paired_far.placement_cells = { { 4, 2 }, { 8, 4 } };
    for (auto* shooter : { &paired_grey, &paired_far }) {
        shooter->basic_attack_weight =
            season_basic_attack_weight(*season_combat_stats(shooter->id, false), "band_fang", false);
    }
    const DeploymentUnit fixed_approach {
        .id = "fixed upper approach",
        .cell = { 4, 3 },
        .damage_output = true,
        .range_known = true,
        .local_range = { { 5, 2 } },
        .placement_cells = { { 4, 3 } },
        .movable = false,
        .can_attack_air = true,
    };
    const std::vector paired_field { paired_grey,
                                     paired_far,
                                     fixed_approach,
                                     ground("瑕光", { 6, 2 }, 3),
                                     ground("泡泡", { 6, 3 }, 3),
                                     ground("野鬃", { 3, 4 }, 1) };
    const auto round_nine_lanes = active_preparation_lanes(*m04, 9);
    const auto paired_plan =
        propose_deployment(paired_field, round_nine_lanes, m04->buildable, 256, {}, {}, {}, {}, 2, {}, true, {}, paths);
    const auto pair_before = review_air_routes(paired_field, paths);
    const auto pair_after = review_air_routes(paired_plan.units, paths);
    assert(paired_plan.input_complete);
    assert(pair_before.uncovered_exits == 0 && pair_before.exits_without_backup == 3);
    assert(pair_after.uncovered_exits == 0 && pair_after.exits_without_backup < pair_before.exits_without_backup);
    assert(pair_after.uncovered_approaches <= pair_before.uncovered_approaches);
    assert(4LL * pair_after.weakest_sampled_attack_weight >= 3LL * pair_before.weakest_sampled_attack_weight);
    const auto paired_steps = sequence_deployment(paired_field, paired_plan.units);
    assert(paired_steps.steps.size() == 2 && deployment_change_worth_input(paired_plan, paired_steps));
    const auto single_step =
        propose_deployment(paired_field, round_nine_lanes, m04->buildable, 256, {}, {}, {}, {}, 1, {}, true, {}, paths);
    assert(single_step.air_exit_backup_improvement == 0);

    // The same registered cell offers a better ordinary-wave exchange
    // when it can cover the air exit as well as the ground team.
    const std::array<BoardCell, 7> route { { { 7, 2 }, { 6, 2 }, { 5, 2 }, { 4, 2 }, { 3, 2 }, { 2, 2 }, { 1, 2 } } };
    const AirRoutes replacement_routes { route };
    ReplacementMember receiver { "field", PlacementRole::Ranged, {}, 100, 555, 303, true };
    receiver.route_membership_registered = true;
    receiver.grid_cell = BoardCell { 4, 2 };
    receiver.facing = 'E';
    const ReplacementMember higher_tier { "generic", PlacementRole::Ranged, {}, 1400 };
    ReplacementMember shooter { "shooter", PlacementRole::Ranged, {}, 300 };
    shooter.air_attack_weight = 300;
    shooter.air_attack_range = { { 1, 0 }, { 2, 0 } };
    const auto compare = [&](const ReplacementMember& on_field,
                             const std::vector<ReplacementMember>& bench,
                             const ReplacementBossTargets& boss = {}) {
        return choose_replacement(
            "乌萨斯",
            { on_field },
            bench,
            {},
            {},
            {},
            {},
            {},
            boss,
            {},
            {},
            false,
            replacement_routes);
    };
    const auto intercept = compare(receiver, { higher_tier, shooter });
    assert(intercept.found && intercept.incoming == shooter.name);
    assert(intercept.air_exit_gain == 1 && intercept.air_approach_gain == 0 && intercept.air_attack_facing == 'W');
    auto protecting_exit = replacement_member_at(shooter, receiver);
    protecting_exit.replaceable = true;
    protecting_exit.facing = 'W';
    assert(!compare(protecting_exit, { higher_tier }).found);
    auto upgraded_shooter = shooter;
    upgraded_shooter.name = "upgraded shooter";
    upgraded_shooter.value = 700;
    const auto updated = compare(protecting_exit, { upgraded_shooter });
    assert(updated.found && updated.air_exit_gain == 0 && updated.air_attack_facing == 'W');
    const auto boss_exchange = compare(receiver, { higher_tier, shooter }, { {}, {}, true });
    assert(boss_exchange.found && boss_exchange.incoming == higher_tier.name && !boss_exchange.air_attack_facing);

    auto rear_shooter = protecting_exit;
    rear_shooter.name = "separate shooter";
    rear_shooter.replaceable = false;
    rear_shooter.grid_cell = BoardCell { 3, 3 };
    rear_shooter.facing = 'N';
    rear_shooter.air_attack_range = { { 1, 0 } };
    auto other_candidate = higher_tier;
    other_candidate.value = 500;
    const std::array<BoardCell, 8> backup_path {
        { { 10, 2 }, { 9, 2 }, { 8, 2 }, { 6, 2 }, { 4, 2 }, { 3, 2 }, { 2, 2 }, { 1, 2 } }
    };
    const AirRoutes backup_routes { backup_path };
    const auto fallback = choose_replacement(
        "乌萨斯",
        { receiver, rear_shooter },
        { other_candidate, shooter },
        {},
        {},
        {},
        {},
        {},
        {},
        {},
        {},
        false,
        backup_routes);
    assert(fallback.found && fallback.incoming == shooter.name);
    assert(fallback.air_exit_gain == 0 && fallback.air_exit_backup_gain == 1 && fallback.air_attack_facing == 'W');

    // The reserve can cover a different exit checkpoint while the original
    // shooter continues to cover its own.
    const std::vector<DeploymentUnit> single_exit_shooter {
        ground("野鬃", { 2, 3 }, 1),
        { .id = "primary shooter",
          .cell = { 3, 3 },
          .facing = 'N',
          .damage_output = true,
          .range_known = true,
          .local_range = { { 1, 0 } },
          .placement_cells = { { 3, 3 } },
          .movable = false,
          .can_attack_air = true },
        { .id = "reserve shooter",
          .cell = { 4, 2 },
          .facing = 'S',
          .damage_output = true,
          .range_known = true,
          .local_range = { { 2, 0 } },
          .placement_cells = { { 4, 2 } },
          .can_attack_air = true },
    };
    const std::vector<BoardCell> exit_cells { { 2, 3 }, { 3, 3 }, { 4, 2 } };
    const auto backup_plan =
        propose_deployment(single_exit_shooter, lanes, exit_cells, 64, {}, {}, {}, {}, 1, {}, true, {}, backup_routes);
    assert(backup_plan.air_exit_improvement == 0 && backup_plan.air_exit_backup_improvement == 1);
    assert(backup_plan.units.back().facing == 'W');
    assert(deployment_change_worth_input(backup_plan, sequence_deployment(single_exit_shooter, backup_plan.units)));
}

static void verify_pressured_lane_replacement()
{
    using namespace asst::spa;

    PreparationPolicy ending;
    ending.current_life = 7;
    ending.last_round_life_loss = 6;
    ending.earlier_round_life_loss = 5;
    assert(replacement_lane_pressure_requires_reserve(ending));
    ending.current_life = 12;
    assert(!replacement_lane_pressure_requires_reserve(ending));
    ending.current_life = 7;
    ending.earlier_round_life_loss = 0;
    assert(!replacement_lane_pressure_requires_reserve(ending));

    // N12 m03 R13 had 8 life after consecutive 7- and 1-point losses.
    ending.current_life = 8;
    ending.last_round_life_loss = 1;
    ending.earlier_round_life_loss = 7;
    assert(replacement_lane_pressure_requires_reserve(ending));

    // Recorded m09 R11 to R12: stronger firing weight, but half the blocking
    // on the lower path once Nymph replaced the supported reserve.
    DeploymentReview before;
    before.complete = true;
    before.weakest_lane_attack_weight = 1157;
    before.lanes = {
        { .lane = "terrain-entry-21", .block_capacity = 2, .engagement_attack_weight = 614 },
        { .lane = "terrain-entry-54",
          .block_capacity = 4,
          .has_supported_reserve = true,
          .engagement_attack_weight = 1157 },
    };
    auto after = before;
    after.weakest_lane_attack_weight = 1340;
    after.lanes[0].engagement_attack_weight = 670;
    auto& lower = after.lanes[1];
    lower.block_capacity = 2;
    lower.has_supported_reserve = false;
    lower.engagement_attack_weight = 1442;
    assert(!replacement_preserves_pressured_lanes(before, after));
    lower.block_capacity = 4;
    assert(replacement_preserves_pressured_lanes(before, after));
    lower.block_capacity = 2;
    lower.engagement_attack_weight = 2400;
    assert(replacement_preserves_pressured_lanes(before, after));
    after.weakest_lane_attack_weight = 900;
    assert(!replacement_preserves_pressured_lanes(before, after));
    after.complete = false;
    assert(replacement_preserves_pressured_lanes(before, after));

    // N12 m06 R6 removed one of three shared blockers to activate Victoria.
    // Both approaches still appeared to have a reserve in the final review.
    DeploymentReview before_victoria_swap;
    before_victoria_swap.complete = true;
    before_victoria_swap.balanced_block_capacity = 180;
    before_victoria_swap.weakest_lane_attack_weight = 808;
    auto after_victoria_swap = before_victoria_swap;
    after_victoria_swap.balanced_block_capacity = 120;
    assert(!replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));
    after_victoria_swap.weakest_lane_attack_weight = 1211;
    assert(!replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));
    after_victoria_swap.weakest_lane_attack_weight = 1212;
    assert(replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));
    after_victoria_swap.balanced_block_capacity = 140;
    after_victoria_swap.weakest_lane_attack_weight = 808;
    assert(replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));
    after_victoria_swap.balanced_block_capacity = 0;
    assert(!replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));
    after_victoria_swap.complete = false;
    assert(replacement_preserves_ground_hold(before_victoria_swap, after_victoria_swap));

    // N12 m11 R10 retained 9 durability after one clean wave, with a
    // 10-point loss in the wave before that. Protect the covered contacts.
    ending.current_life = 9;
    ending.last_round_life_loss = 0;
    ending.earlier_round_life_loss = 10;
    assert(replacement_lane_pressure_requires_healing(ending));
    assert(!replacement_lane_pressure_requires_reserve(ending));
    ending.current_life = 11;
    assert(!replacement_lane_pressure_requires_healing(ending));
    ending.current_life = 9;
    ending.boss_preparation = true;
    assert(!replacement_lane_pressure_requires_healing(ending));

    before.lanes[0].healers = { "流明", "风絮" };
    before.lanes[1].healers = { "流明" };
    auto lumen_swapped = before;
    lumen_swapped.lanes[0].healers = { "风絮" };
    lumen_swapped.lanes[1].healers.clear();
    assert(!replacement_preserves_lane_healing(before, lumen_swapped));
    lumen_swapped.lanes[1].healers = { "风絮" };
    assert(replacement_preserves_lane_healing(before, lumen_swapped));
    lumen_swapped.complete = false;
    assert(replacement_preserves_lane_healing(before, lumen_swapped));

    // N12 m03 R10 had 20 life. Replacing Salt removed coverage on both lanes
    // despite increasing the modeled attack weights at the front.
    ending.boss_preparation = false;
    ending.current_life = 20;
    ending.last_round_life_loss = 0;
    ending.earlier_round_life_loss = 0;
    before.lanes[0].healers = { "瑰盐" };
    before.lanes[1].healers = { "瑰盐" };
    assert(!replacement_lane_pressure_requires_healing(ending));
    assert(replacement_requires_lane_healing(ending, before));
    auto ebenholz = before;
    ebenholz.lanes[0].engagement_attack_weight = 1471;
    ebenholz.lanes[1].engagement_attack_weight = 1620;
    for (auto& lane : ebenholz.lanes) {
        lane.healers.clear();
    }
    assert(!replacement_preserves_lane_healing(before, ebenholz));
    for (auto& lane : ebenholz.lanes) {
        lane.healers = { "瑰盐" };
    }
    assert(replacement_preserves_lane_healing(before, ebenholz));
    ending.boss_preparation = true;
    assert(!replacement_requires_lane_healing(ending, before));
    ending.boss_preparation = false;
    before.lanes[1].healers = { "褐果" };
    assert(!replacement_requires_lane_healing(ending, before));
}

static void verify_marginal_sustain_replacement()
{
    using namespace asst::spa;

    // N12 m10 R12: Archetto had a +4040 projected swap onto Click's
    // occupied cell, then chose Warfarin for +180 after the preview failed.
    std::vector<ReplacementMember> leithanien_round_twelve {
        { "华法琳", PlacementRole::Healer, {}, 0, 471, 368, true },
        { "卡涅利安", PlacementRole::Ranged, {}, 0, 468, 439, false },
        { "卡达", PlacementRole::Ranged, {}, 0, 637, 300, true },
        { "地灵", PlacementRole::Ranged, { "莱塔尼亚" }, 0, 637, 369, false },
        { "复奏", PlacementRole::Ranged, { "莱塔尼亚" }, 0, 474, 300, false },
        { "折光", PlacementRole::Ranged, {}, 0, 808, 439, false },
        { "车尔尼", PlacementRole::Frontline, { "莱塔尼亚" }, 0, 552, 440, false },
        { "黑键", PlacementRole::Ranged, { "莱塔尼亚" }, 0, 804, 369, false },
    };
    const std::vector<BoardCell> leithanien_cells { { 3, 3 }, { 3, 4 }, { 5, 2 }, { 5, 3 },
                                                    { 3, 2 }, { 7, 4 }, { 4, 4 }, { 7, 3 } };
    for (size_t i = 0; i < leithanien_round_twelve.size(); ++i) {
        leithanien_round_twelve[i].grid_cell = leithanien_cells[i];
        leithanien_round_twelve[i].route_membership_registered = true;
    }
    auto& warfarin = leithanien_round_twelve.front();
    const auto warfarin_stats = season_combat_stats(warfarin.name, false);
    assert(warfarin_stats);
    warfarin.healer_range.assign(warfarin_stats->basic_range.begin(), warfarin_stats->basic_range.end());
    warfarin.facing = 'E';
    const std::vector<ReplacementMember> archetto { { "空弦", PlacementRole::Ranged, {}, 0 } };
    const auto recorded_replacement_gain = [](const auto& lineup) {
        if (lineup.front().name == "空弦") {
            return 180;
        }
        return lineup[2].name == "空弦" ? 4040 : 0;
    };
    const std::set<std::tuple<std::string, std::string, int, int>> rejected_click { { "空弦", "卡达", 637, 300 } };
    const auto choose_after_preview_failure = [&](const ReplacementBossTargets& boss = {}) {
        return choose_replacement(
            "莱塔尼亚",
            leithanien_round_twelve,
            archetto,
            rejected_click,
            recorded_replacement_gain,
            {},
            {},
            {},
            boss);
    };
    assert(replacement_healer_covers_ally(warfarin, leithanien_round_twelve));
    assert(
        choose_replacement("莱塔尼亚", leithanien_round_twelve, archetto, {}, recorded_replacement_gain).outgoing ==
        "卡达");
    assert(!choose_after_preview_failure().found);
    const auto strong_upgrade =
        choose_replacement("莱塔尼亚", leithanien_round_twelve, archetto, rejected_click, [&](const auto& lineup) {
            return 10 * recorded_replacement_gain(lineup);
        });
    assert(strong_upgrade.outgoing == "华法琳" && strong_upgrade.improvement == 1400);
    assert(choose_after_preview_failure({ {}, {}, true }).outgoing == "华法琳");
    warfarin.facing = '\0';
    assert(!replacement_healer_covers_ally(warfarin, leithanien_round_twelve));
    assert(choose_after_preview_failure().outgoing == "华法琳");
    warfarin.facing = 'E';
    auto& additional_healer = leithanien_round_twelve.back();
    additional_healer.role = PlacementRole::Healer;
    additional_healer.healer_range = warfarin.healer_range;
    additional_healer.facing = 'W';
    assert(replacement_healer_covers_ally(additional_healer, leithanien_round_twelve));
    assert(choose_after_preview_failure().outgoing == "华法琳");
}

struct EgirReplayPiece
{
    std::string name;
    asst::spa::BoardCell cell;
    char facing;
    asst::spa::EgirIntent intent;
    bool melee;
    bool movable = true;
    bool healer = false;
    bool elite = false;
};

static std::vector<asst::spa::EgirPlacementUnit>
    egir_replay_field(const std::string& map, std::initializer_list<EgirReplayPiece> pieces, bool boss_phase)
{
    using namespace asst::spa;
    const auto terrain = terrain_layout_model(map, boss_phase).value();
    const auto catalogue = operator_pacts();
    std::vector<EgirPlacementUnit> units;
    for (const auto& piece : pieces) {
        const auto stats = season_combat_stats(piece.name, piece.elite).value();
        EgirPlacementUnit unit;
        unit.entity.id = std::ranges::count(pieces, piece.name, &EgirReplayPiece::name) == 1
                             ? piece.name
                             : piece.name + "#" + std::to_string(piece.cell.first);
        unit.entity.name = piece.name;
        unit.entity.cell = piece.cell;
        unit.entity.facing = piece.facing;
        const auto& pacts = catalogue.at(piece.name);
        unit.entity.egir_member = std::ranges::find(pacts, "阿戈尔") != pacts.end();
        unit.entity.intent = piece.intent;
        unit.entity.base_attack = stats.attack;
        unit.entity.block_count = stats.block_count;
        unit.entity.tier =
            std::ranges::find(SeasonOperatorCombatCatalogue, piece.name, &SeasonOperatorCombatData::name)->tier;
        unit.expendable_material = piece.intent == EgirIntent::Material;
        unit.eligible_chain_head = piece.name != "归溟幽灵鲨";
        unit.core_priority = egir_output_priority(piece.name);
        auto& pose = unit.deployment;
        pose.id = unit.entity.id;
        pose.cell = piece.cell;
        pose.facing = piece.facing;
        pose.movable = piece.movable;
        pose.healer = piece.healer;
        pose.frontline = piece.melee;
        pose.block_count = stats.block_count;
        pose.holds_position = default_skill_holds_position(piece.name, piece.elite);
        pose.damage_output = !piece.healer && piece.name != "浊心斯卡蒂";
        pose.local_range.assign(stats.basic_range.begin(), stats.basic_range.end());
        pose.range_known = !pose.local_range.empty();
        for (const auto tile : terrain.buildable) {
            if (terrain_allows_deployment(map, tile, piece.melee, boss_phase)) {
                pose.placement_cells.push_back(tile);
            }
        }
        units.push_back(std::move(unit));
    }
    return units;
}

static void verify_egir_keeps_fixed_duplicate_fronts_clear()
{
    using namespace asst::spa;
    // m03 R7 after the replacement of Frostleaf by a second initial Specter.
    const auto terrain = terrain_layout_model("m03").value();
    auto units = egir_replay_field(
        "m03",
        {
            { "哈洛德", { 7, 3 }, 'S', EgirIntent::ProtectedSupport, false, true, true },
            { "复奏", { 8, 3 }, 'E', EgirIntent::ProtectedSupport, false },
            { "安哲拉", { 7, 2 }, 'S', EgirIntent::Relay, false },
            { "幽灵鲨", { 7, 4 }, 'E', EgirIntent::Relay, true, false },
            { "幽灵鲨", { 5, 4 }, 'E', EgirIntent::Relay, true, false },
            { "归溟幽灵鲨", { 4, 4 }, 'E', EgirIntent::Relay, true },
            { "耶拉", { 6, 4 }, 'E', EgirIntent::ProtectedSupport, false },
            { "角峰", { 8, 4 }, 'E', EgirIntent::ProtectedSupport, true },
        },
        false);
    std::vector<DeploymentUnit> current;
    for (const auto& unit : units) {
        current.push_back(unit.deployment);
    }
    EgirFormationContext request;
    request.pact_active = true;
    request.home = { 2, 4 };
    request.lanes = active_preparation_lanes(terrain, 7);
    request.defended_chain_names = { "安哲拉", "归溟幽灵鲨" };
    request.target_admissible = [&](const auto& target) {
        return sequence_deployment(current, target, 1500).complete;
    };
    const auto plan = plan_egir_formation(units, request);
    assert(plan.found && plan.core == "安哲拉");
    assert((plan.chain == std::vector<std::string> { "安哲拉", "归溟幽灵鲨", "幽灵鲨#5" }));
    assert(plan.conditional_consumption.problems.empty());
    assert((plan.units[2].cell == BoardCell { 3, 4 }));
    assert((plan.units[3].cell == BoardCell { 7, 4 }) && plan.units[3].facing == 'E');
    assert((plan.units[4].cell == BoardCell { 5, 4 }) && plan.units[4].facing == 'E');
    assert(std::ranges::none_of(plan.units, [](const auto& pose) { return pose.cell == BoardCell { 6, 4 }; }));
    assert(std::ranges::none_of(plan.units, [](const auto& pose) { return pose.cell == BoardCell { 8, 4 }; }));
    units[7].entity.intent = EgirIntent::Material;
    units[7].expendable_material = true;
    units[7].deployment.movable = false;
    const auto with_material = plan_egir_formation(units, request);
    assert(with_material.found && (with_material.units[7].cell == BoardCell { 8, 4 }));
    units[6].deployment.movable = false;
    assert(!plan_egir_formation(units, request).found);
}

static void verify_egir_air_cover_preserves_the_chain()
{
    using namespace asst::spa;
    auto units = egir_replay_field(
        "m04",
        {
            { "幽灵鲨", { 3, 4 }, 'E', EgirIntent::Relay, true, false },
            { "深巡", { 4, 4 }, 'N', EgirIntent::Relay, true, false },
            { "安哲拉", { 4, 3 }, 'N', EgirIntent::Relay, false, false },
            { "陨星", { 6, 2 }, 'N', EgirIntent::ProtectedSupport, false },
        },
        false);
    for (auto& unit : units) {
        unit.deployment.placement_cells = { unit.deployment.cell };
    }
    units[2].deployment.can_attack_air = true;
    units[2].deployment.basic_attack_weight = 300;
    units[2].deployment.local_range = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
    units[3].deployment.can_attack_air = true;
    units[3].deployment.basic_attack_weight = 310;
    units[3].deployment.local_range = { { 2, 1 }, { 3, 1 } };
    const std::array<BoardCell, 5> air_path { { { 10, 1 }, { 9, 1 }, { 8, 1 }, { 3, 1 }, { 2, 4 } } };
    EgirFormationContext request;
    request.pact_active = true;
    request.home = { 2, 4 };
    request.lanes = { { "lower", { { 6, 4 }, { 5, 4 }, { 4, 4 }, { 3, 4 }, { 2, 4 } } } };
    request.defended_chain_names = { "幽灵鲨", "深巡", "安哲拉" };
    request.air_routes = { air_path };

    const auto baseline = plan_egir_formation(units, request);
    assert(baseline.found && baseline.units[3].facing == 'N');
    assert(egir_marked_for_consumption(baseline.conditional_consumption, "安哲拉"));
    assert(review_air_routes(baseline.units, request.air_routes).total_sampled_attack_weight > 0);
    const auto before = review_egir_air_routes(baseline.units, baseline.conditional_consumption, request.air_routes);
    assert(before.total_sampled_attack_weight == 0);

    request.remaining_layout_inputs = 1;
    const auto improved = plan_egir_formation(units, request);
    assert(improved.found && improved.chain == baseline.chain);
    assert(
        improved.conditional_consumption.conditional_unique_target_layers ==
        baseline.conditional_consumption.conditional_unique_target_layers);
    assert(egir_marked_for_consumption(improved.conditional_consumption, "安哲拉"));
    assert(improved.units[3].cell == baseline.units[3].cell && improved.units[3].facing == 'E');
    const auto sequence = sequence_deployment(baseline.units, improved.units);
    assert(sequence.complete && deployment_input_steps_with_facing_repairs(sequence) == 1);
    const auto after = review_egir_air_routes(improved.units, improved.conditional_consumption, request.air_routes);
    assert(after.uncovered_approaches < before.uncovered_approaches && after.total_sampled_attack_weight == 620);

    request.target_admissible = [](const auto& poses) {
        return poses.back().facing != 'E';
    };
    const auto rejected = plan_egir_formation(units, request);
    assert(rejected.found && rejected.chain == baseline.chain && rejected.units[3].facing == 'N');
}

static void verify_egir_moving_boss_has_early_main_output()
{
    using namespace asst::spa;
    const auto terrain = terrain_layout_model("m03", true).value();
    const auto boss = boss_objective("矩兽", { 2, 4 }, 12, false);
    // Final poses from the m03 round 14 preparation receipt.
    auto units = egir_replay_field(
        "m03",
        {
            { "克莱门莎", { 4, 4 }, 'W', EgirIntent::Relay, true },
            { "安哲拉", { 3, 4 }, 'S', EgirIntent::Relay, false },
            { "幽灵鲨", { 8, 1 }, 'E', EgirIntent::Relay, true, true, false, true },
            { "归溟幽灵鲨", { 9, 4 }, 'N', EgirIntent::Relay, true },
            { "斯卡蒂", { 8, 3 }, 'E', EgirIntent::Relay, true, true, false, true },
            { "歌蕾蒂娅", { 6, 1 }, 'E', EgirIntent::Relay, true },
            { "浊心斯卡蒂", { 3, 3 }, 'E', EgirIntent::Relay, false, false },
            { "空弦", { 7, 2 }, 'E', EgirIntent::ProtectedSupport, false },
        },
        true);
    std::vector<DeploymentUnit> current;
    for (const auto& unit : units) {
        current.push_back(unit.deployment);
    }
    EgirFormationContext request;
    request.pact_active = true;
    request.home = { 2, 4 };
    request.lanes = terrain.lanes;
    request.boss_cells = boss.possible_cells;
    request.boss_movement_waypoints = boss.movement_waypoints;
    request.defended_chain_names = { "克莱门莎", "归溟幽灵鲨", "斯卡蒂" };
    request.target_admissible = [&](const auto& target) {
        return sequence_deployment(current, target, 1500).complete;
    };
    const auto first_waypoint = boss.movement_waypoints.front();
    assert((first_waypoint == BoardCell { 9, 1 }));
    assert(!boss_attack_overlaps_cell(current.front(), first_waypoint));
    assert(!terrain_allows_deployment("m03", first_waypoint, true, true));
    const auto plan = plan_egir_formation(units, request);
    assert(plan.found && plan.core == "克莱门莎" && plan.boss_core_early_basic_attack);
    assert(plan.attacking_core_separate_from_chain && plan.chain.size() >= 2);
    assert((plan.units.front().cell == BoardCell { 8, 1 }) && plan.units.front().facing == 'E');
    assert(boss_attack_overlaps_cell(plan.units.front(), first_waypoint));
    assert(std::ranges::none_of(plan.conditional_consumption.victims, [](const auto& victim) {
        return victim.id == "克莱门莎";
    }));
    assert(plan.evaluations <= request.evaluation_budget);
    const auto compatible_sequence = request.target_admissible;
    request.target_admissible = [&](const auto& target) {
        return !boss_attack_overlaps_cell(target.front(), first_waypoint) && compatible_sequence(target);
    };
    const auto late_contact = plan_egir_formation(units, request);
    assert(late_contact.found && late_contact.core == "克莱门莎" && !late_contact.boss_core_early_basic_attack);
    assert(!late_contact.attacking_core_separate_from_chain && late_contact.boss_core_movement_waypoints > 0);
    assert(late_contact.evaluations <= request.evaluation_budget);
}

static void verify_egir_pipe_opening_respects_registered_edge()
{
    using namespace asst::spa;
    const auto terrain = terrain_layout_model("m06", true).value();
    auto units = egir_replay_field(
        "m06",
        {
            { "乌尔比安", { 7, 4 }, 'E', EgirIntent::Relay, true },
            { "幽灵鲨", { 9, 4 }, 'E', EgirIntent::Relay, true },
            { "归溟幽灵鲨", { 8, 4 }, 'N', EgirIntent::Relay, true, true, false, true },
            { "斯卡蒂", { 8, 2 }, 'E', EgirIntent::Relay, true },
            { "歌蕾蒂娅", { 6, 2 }, 'N', EgirIntent::Relay, true },
            { "水月", { 8, 3 }, 'E', EgirIntent::Relay, true },
            { "浊心斯卡蒂", { 7, 2 }, 'N', EgirIntent::ProtectedSupport, false, true, true },
            { "魔王", { 6, 3 }, 'E', EgirIntent::ProtectedSupport, false, true, true },
        },
        true);
    std::vector<DeploymentUnit> current;
    for (auto& unit : units) {
        unit.preferred_boss_output = unit.deployment.damage_output && unit.core_priority >= 4;
        current.push_back(unit.deployment);
    }
    EgirFormationContext request;
    request.pact_active = true;
    request.home = { 2, 4 };
    request.lanes = terrain.lanes;
    request.stationary_boss = true;
    request.boss_cells = estimate_stationary_boss_edge_footprint(terrain.buildable, { 10, 3 }, true);
    request.target_admissible = [&](const auto& target) {
        return sequence_deployment(current, target, 1500).complete;
    };
    const auto plan = plan_egir_formation(units, request);
    assert(plan.found && plan.core == "乌尔比安" && plan.boss_core_early_basic_attack);
    assert(!egir_marked_for_consumption(plan.conditional_consumption, plan.core));
    assert(std::ranges::any_of(request.boss_cells, [&](const auto& cell) {
        return boss_attack_overlaps_cell(plan.units.front(), cell);
    }));
}

int main()
{
#ifdef _WIN32
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    using namespace asst::spa;
    verify_egir_keeps_fixed_duplicate_fronts_clear();
    verify_egir_air_cover_preserves_the_chain();
    verify_egir_moving_boss_has_early_main_output();
    verify_egir_pipe_opening_respects_registered_edge();
    assert(valid_run_count(1) && valid_run_count(99'999));
    assert(!valid_run_count(0) && !valid_run_count(100'000));
    json::value batch_result = json::object { { "return_home_verified", true },
                                              { "result_text_verified", true },
                                              { "contradictory", false },
                                              { "result_completed", false },
                                              { "result_interrupted", true } };
    assert(settled_run_returned(batch_result)); // A failed game counts once, not as a win.
    batch_result["result_completed"] = true;
    assert(!settled_run_returned(batch_result));
    batch_result["result_interrupted"] = false;
    batch_result["return_home_verified"] = false;
    assert(!settled_run_returned(batch_result));
    const auto fresh = fresh_run_parameters(
        json::object { { "mode", "quick" },
                       { "difficulty", -1 },
                       { "roster", json::array { "stale" } },
                       { "registered_grid", "stale" },
                       { "promotion_pending", "stale" },
                       { "selected_strategy_id", "stale" },
                       { "shop_level", 6 },
                       { "strategy_id", "band_mech" },
                       { "run_count", 99'999 } });
    assert(fresh.get("run_count", 0) == 1 && fresh.get("mode", std::string()) == "quick");
    assert(fresh.at("roster").as_array().empty() && !fresh.contains("registered_grid"));
    assert(
        !fresh.contains("promotion_pending") && !fresh.contains("selected_strategy_id") &&
        !fresh.contains("shop_level"));
    assert(fresh.get("strategy_id", std::string()) == "band_mech");
    const std::vector<TextObservation> spectator { { "返回战场", .99, 25, 188 },
                                                   { "回合", .99, 450, 20 },
                                                   { "准备就绪", .99, 1130, 112 },
                                                   { "剩余可放置角色：0", .99, 1090, 460 } };
    assert(observe_page(spectator, {}).page == Page::Spectating);
    assert(observe_page({ { "取消准备", .99, 1130, 110 } }, {}).page == Page::ReadyWaiting);
    assert(observe_page({ { "取消准备", .6, 1130, 110 } }, {}).page != Page::ReadyWaiting);
    for (int difficulty = 1; difficulty <= 20; ++difficulty) {
        const auto mode = season_mode_pact_rules("independent", difficulty);
        assert(mode && mode->id == "mode_single_" + std::to_string(difficulty));
        const bool inactive_egir =
            std::find(mode->inactive.begin(), mode->inactive.end(), "阿戈尔") != mode->inactive.end();
        const bool active_egir = std::find(mode->active.begin(), mode->active.end(), "阿戈尔") != mode->active.end();
        assert(inactive_egir == (difficulty <= 4) && active_egir == (difficulty >= 5));
    }
    assert(!season_mode_pact_rules("independent", 0));
    assert(!season_mode_pact_rules("independent", 21));
    assert(!season_mode_pact_rules("unknown", 14));
    const auto quick_mode = season_mode_pact_rules("quick", 1);
    assert(
        quick_mode &&
        std::find(quick_mode->inactive.begin(), quick_mode->inactive.end(), "阿戈尔") != quick_mode->inactive.end());
    const auto joint_standard = season_mode_pact_rules("joint", 1);
    const auto joint_danger = season_mode_pact_rules("joint", 2);
    assert(joint_standard && joint_standard->id == "mode_multi_funny" && joint_standard->inactive.size() == 8);
    assert(joint_danger && joint_danger->id == "mode_multi_normal" && joint_danger->inactive.empty());
    assert(!season_mode_pact_rules("joint", 5));
    const auto low_mode_bans = effective_mode_pact_bans("independent", 3, { "炎" }, { "谢拉格", "炎" });
    assert(std::count(low_mode_bans.begin(), low_mode_bans.end(), "炎") == 1);
    assert(std::find(low_mode_bans.begin(), low_mode_bans.end(), "阿戈尔") != low_mode_bans.end());
    const auto high_mode_bans = effective_mode_pact_bans("independent", 14, { "炎" }, { "谢拉格", "炎" });
    assert((high_mode_bans == std::vector<std::string> { "炎", "谢拉格" }));
    assert((effective_mode_pact_bans("independent", 0, {}, { "阿戈尔" }) == std::vector<std::string> { "阿戈尔" }));
    const std::vector<std::string> panel_names { "幽灵鲨", "歌蕾蒂娅" };
    assert(operator_panel_identity({ { "幽灵鲨", .99, 2, 185 } }, panel_names) == "幽灵鲨");
    assert(
        operator_panel_identity({ { "歌蕾蒂娅", .99, 2, 185 }, { "幽灵鲨", .99, 80, 275 } }, panel_names) ==
        "歌蕾蒂娅");
    assert(!operator_panel_identity({ { "幽灵鲨", .89, 2, 185 } }, panel_names));
    assert(!operator_panel_identity({ { "幽灵鲨", std::numeric_limits<double>::quiet_NaN(), 2, 185 } }, panel_names));
    assert(!operator_panel_identity({ { "Unknown", .99, 2, 185 } }, panel_names));
    assert(!operator_panel_identity({ { "幽灵鲨", .99, 2, 150 } }, panel_names));
    assert(!operator_panel_identity({ { "幽灵鲨", .99, 2, 185 }, { "歌蕾蒂娅", .99, 2, 205 } }, panel_names));
    assert(operator_panel_identity({ { "幽灵鲨", .99, 2, 185 }, { "幽灵鲨", .98, 2, 185 } }, panel_names) == "幽灵鲨");
    assert(
        operator_panel_identity({ { "幽灵", .999806, 15, 184 }, { "鲨", .993617, 54, 180 } }, panel_names) == "幽灵鲨");
    assert(!operator_panel_identity({ { "幽灵", .99, 15, 184 } }, panel_names));
    assert(!operator_panel_identity({ { "幽灵", .99, 15, 184 }, { "鲨", .99, 54, 202 } }, panel_names));
    assert(!operator_panel_identity({ { "幽灵", .99, 15, 184 }, { "鲨", .89, 54, 180 } }, panel_names));
    const std::vector<std::string> mech_panel_names { "“暴躁铁皮”", "幽灵鲨" };
    assert(operator_panel_identity({ { "暴躁铁皮", .999557, 23, 184 } }, mech_panel_names) == "“暴躁铁皮”");
    assert(!operator_panel_identity({ { "暴躁铁皮", .999557, 23, 184 } }, { "幽灵鲨" }));
    assert(!operator_panel_identity({ { "暴躁铁皮", .89, 23, 184 } }, mech_panel_names));
    assert(!operator_panel_identity({ { "暴躁铁皮", .999557, 23, 145 } }, mech_panel_names));
    assert(!operator_panel_identity({ { "暴躁铁皮", .99, 23, 184 }, { "幽灵鲨", .99, 2, 205 } }, mech_panel_names));
    // Actual selected-panel OCR: normal Skadi LV1, promoted Chestnut LV50,
    // promoted Specter the Unchained LV60. Digits need the separate LV ROI.
    const std::vector<std::string> form_names { "斯卡蒂", "褐果", "归溟幽灵鲨", "幽灵鲨" };
    const auto normal_skadi =
        observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "1", .994948, 111, 213 } }, form_names);
    assert(normal_skadi && !normal_skadi->elite && normal_skadi->training_level == 1);
    const auto elite_chestnut =
        observe_operator_card({ { "褐果", .99, 2, 185 }, { "50", .99626, 111, 213 } }, form_names);
    assert(elite_chestnut && elite_chestnut->elite && elite_chestnut->training_level == 50);
    const std::vector<std::string> promotion_panel_names { "摆渡人", "卡达" };
    std::vector<TextObservation> truncated_promotion_title { { "摆渡", .999911, 14, 179 }, { "50", .996, 115, 217 } };
    assert(!observe_operator_card(truncated_promotion_title, promotion_panel_names));
    const auto retained_promotion = observe_operator_card(truncated_promotion_title, promotion_panel_names, "摆渡人");
    assert(retained_promotion && retained_promotion->name == "摆渡人" && retained_promotion->elite);
    truncated_promotion_title.push_back({ "卡达", .98, 14, 180 });
    assert(!observe_operator_card(truncated_promotion_title, promotion_panel_names, "摆渡人"));
    const auto elite_shadow =
        observe_operator_card({ { "归溟幽灵鲨", .99, 2, 185 }, { "60", .999835, 111, 213 } }, form_names);
    assert(elite_shadow && elite_shadow->elite);
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "17", .99, 111, 213 } }, form_names));
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "1", .89, 111, 213 } }, form_names));
    const std::vector<std::string> wilderness_names { "荒芜拉普兰德" };
    const std::vector<TextObservation> wilderness_level { { "荒芜拉普兰德", .999860, 18, 185 },
                                                          { "v1", .933968, 103, 215 },
                                                          { "1", .813255, 114, 217 } };
    assert(!observe_operator_card(wilderness_level, wilderness_names));
    const auto substantiated_wilderness =
        corroborate_initial_operator_card(wilderness_level, { "1", .93048, 113, 210 }, wilderness_names);
    assert(substantiated_wilderness && !substantiated_wilderness->elite);
    assert(!corroborate_initial_operator_card(wilderness_level, { "1", .89, 113, 210 }, wilderness_names));
    assert(!corroborate_initial_operator_card(wilderness_level, { "17", .96, 113, 210 }, wilderness_names));
    // Confirmed bench names on N12 R12 carried ambiguous word-model levels.
    const std::vector<std::string> bench_sale_form_names { "卡涅利安", "森蚺" };
    const std::vector<TextObservation> carnelian_level = { { "卡涅利安", .999935, 16, 181 },
                                                           { "v1", .883442, 103, 214 },
                                                           { "7", .569518, 114, 216 } };
    const std::vector<TextObservation> eunectes_level = { { "森蚺", .995854, 14, 182 },
                                                          { "1.1", .771921, 103, 211 },
                                                          { "1.", .996487, 113, 212 } };
    const TextObservation strong_one { "1", .95, 113, 210 };
    assert(!observe_operator_card(carnelian_level, bench_sale_form_names));
    assert(!observe_operator_card(eunectes_level, bench_sale_form_names));
    assert(corroborate_initial_operator_card(carnelian_level, strong_one, bench_sale_form_names));
    assert(corroborate_initial_operator_card(eunectes_level, strong_one, bench_sale_form_names));
    assert(!corroborate_initial_operator_card(eunectes_level, strong_one, bench_sale_form_names, "卡涅利安"));
    assert(!corroborate_initial_operator_card(eunectes_level, { "1", .89, 113, 210 }, bench_sale_form_names));
    assert(!corroborate_initial_operator_card(eunectes_level, { "7", .96, 113, 210 }, bench_sale_form_names));
    // R9 beacon reward: the left crop joined the clipped LV label to the 1.
    const std::vector<std::string> beacon_form_names { "罗比菈塔", "斯卡蒂" };
    std::vector<TextObservation> beacon_level { { "罗比菈塔", .996499, 17, 184 },
                                                { "v1", .799838, 103, 217 },
                                                { "1", .572374, 113, 215 } };
    assert(!observe_operator_card(beacon_level, beacon_form_names));
    assert(initial_operator_level_word(beacon_level[1]));
    assert(corroborate_initial_operator_card(beacon_level, strong_one, beacon_form_names));
    assert(!corroborate_initial_operator_card(beacon_level, { "1", .89, 113, 210 }, beacon_form_names));
    assert(!corroborate_initial_operator_card(beacon_level, strong_one, beacon_form_names, "斯卡蒂"));
    beacon_level[1].x = 114;
    assert(!corroborate_initial_operator_card(beacon_level, strong_one, beacon_form_names));
    auto conflicting_level = wilderness_level;
    conflicting_level.push_back({ "60", .98, 112, 212 });
    assert(!corroborate_initial_operator_card(conflicting_level, { "1", .96, 113, 210 }, wilderness_names));
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "1", .99, 111, 270 } }, form_names));
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "LV1", .99, 111, 213 } }, form_names));
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "O1", .99, 111, 213 } }, form_names));
    assert(!observe_operator_card({ { "斯卡蒂", .99, 2, 185 }, { "0", .99, 111, 213 } }, form_names));
    assert(!observe_operator_card({ { "1", .99, 111, 213 } }, form_names));
    assert(!observe_operator_card(
        { { "斯卡蒂", .99, 2, 185 }, { "归溟幽灵鲨", .99, 2, 185 }, { "1", .99, 111, 213 } },
        form_names));
    assert(!observe_operator_card(
        { { "斯卡蒂", .99, 2, 185 }, { "1", .99, 111, 213 }, { "60", .99, 111, 213 } },
        form_names));
    assert(!observe_operator_card(
        { { "斯卡蒂", .99, 2, 185 }, { "1", std::numeric_limits<double>::quiet_NaN(), 111, 213 } },
        form_names));
    const auto normal_ghost = observe_operator_card({ { "幽灵鲨", .99, 2, 185 }, { "55", .99, 111, 213 } }, form_names);
    assert(normal_ghost && !normal_ghost->elite);
    const auto elite_ghost = observe_operator_card({ { "幽灵鲨", .99, 2, 185 }, { "50", .99, 111, 213 } }, form_names);
    assert(elite_ghost && elite_ghost->elite);
    const ObservedOperatorInventory phone_before { true, { { "幽灵鲨", { 2, 1 } }, { "斯卡蒂", { 1, 0 } } } };
    const ObservedOperatorInventory phone_after { true, { { "幽灵鲨", { 0, 2 } }, { "斯卡蒂", { 1, 0 } } } };
    // Regulation 7 round 14: the paid grant opened a three-card free
    // shop before the bench could be read. The bonus is separately acquired.
    PreparationPolicy grant_with_bonus;
    grant_with_bonus.shop_level = 5;
    grant_with_bonus.bench_occupied = 9;
    grant_with_bonus.owned = { { "折桠", { 2, false, true } },
                               { "烈夏", { 2, false, false } },
                               { "乌啾", { 2, true, true, OperatorFormCounts { 1, 1 } } } };
    const auto bonus_memberships = operator_pacts();
    assert(tactical_grant_can_synthesize(grant_with_bonus, "乌萨斯", bonus_memberships));
    assert(!tactical_grant_can_synthesize(grant_with_bonus, "阿戈尔", bonus_memberships));
    assert(promotion_reward_starts_chain(grant_with_bonus, "烈夏"));
    assert(!promotion_reward_starts_chain(grant_with_bonus, "魔王"));
    assert(reconcile_promotion_reward(grant_with_bonus, "", "魔王"));
    assert(grant_with_bonus.bench_occupied == 10);
    ObservedOperatorInventory reward_baseline { true, {} };
    for (const auto& [name, owned] : grant_with_bonus.owned) {
        reward_baseline.members.emplace(name, *owned_form_counts(owned));
    }
    auto after_ursus_bonus = reward_baseline;
    after_ursus_bonus.members.at("烈夏") = { 0, 1 };
    const auto paid_synthesis = verify_pact_recruitment_delta(reward_baseline, after_ursus_bonus, "乌萨斯", 1);
    assert(paid_synthesis.verified && paid_synthesis.promoted_operators == std::vector<std::string> { "烈夏" });
    reward_baseline.members.erase("魔王");
    assert(!verify_pact_recruitment_delta(reward_baseline, after_ursus_bonus, "乌萨斯", 1).verified);
    const auto promoted_phone = verify_pact_recruitment_delta(phone_before, phone_after, "阿戈尔", 1);
    assert(promoted_phone.verified);
    assert((promoted_phone.gained_initial_operators == std::vector<std::string> { "幽灵鲨" }));
    assert((promoted_phone.promoted_operators == std::vector<std::string> { "幽灵鲨" }));
    const ObservedOperatorInventory elite_only { true, { { "幽灵鲨", { 0, 1 } } } };
    const ObservedOperatorInventory mixed_forms { true, { { "幽灵鲨", { 1, 1 } } } };
    assert(verify_pact_recruitment_delta(elite_only, mixed_forms, "阿戈尔", 1).verified);
    const ObservedOperatorInventory double_phone_after { true, { { "幽灵鲨", { 1, 2 } }, { "斯卡蒂", { 1, 0 } } } };
    const auto double_phone = verify_pact_recruitment_delta(phone_before, double_phone_after, "阿戈尔", 2);
    assert(double_phone.verified && double_phone.gained_initial_operators.size() == 2);
    assert(double_phone.promoted_operators.size() == 1);
    const ObservedOperatorInventory two_names_after { true, { { "幽灵鲨", { 0, 2 } }, { "斯卡蒂", { 2, 0 } } } };
    assert(verify_pact_recruitment_delta(phone_before, two_names_after, "阿戈尔", 2).verified);
    const ObservedOperatorInventory empty_phone_inventory { true, {} };
    const ObservedOperatorInventory astesia_promoted { true, { { "星极", { 0, 1 } } } };
    assert(verify_pact_recruitment_delta(empty_phone_inventory, astesia_promoted, "奇迹", 2).verified);
    assert(!verify_pact_recruitment_delta(empty_phone_inventory, astesia_promoted, "阿戈尔", 2).verified);
    auto incomplete_phone = phone_after;
    incomplete_phone.complete = false;
    assert(!verify_pact_recruitment_delta(phone_before, incomplete_phone, "阿戈尔", 1).verified);
    assert(!verify_pact_recruitment_delta(incomplete_phone, phone_after, "阿戈尔", 1).verified);
    assert(!verify_pact_recruitment_delta(phone_before, phone_before, "阿戈尔", 1).verified);
    assert(!verify_pact_recruitment_delta(phone_after, phone_before, "阿戈尔", 1).verified);
    assert(!verify_pact_recruitment_delta(phone_before, phone_after, "阿戈尔", 2).verified);
    assert(!verify_pact_recruitment_delta(phone_before, phone_after, "", 1).verified);
    assert(!verify_pact_recruitment_delta(phone_before, phone_after, "阿戈尔", 0).verified);
    assert(!verify_pact_recruitment_delta(phone_before, phone_after, "阿戈尔", 3).verified);
    auto unresolved_phone = phone_after;
    unresolved_phone.members["幽灵鲨"] = { 3, 1 };
    assert(!verify_pact_recruitment_delta(phone_before, unresolved_phone, "阿戈尔", 1).verified);
    auto deleted_unrelated = phone_after;
    deleted_unrelated.members.erase("斯卡蒂");
    assert(!verify_pact_recruitment_delta(phone_before, deleted_unrelated, "阿戈尔", 1).verified);
    auto invalid_phone = phone_after;
    invalid_phone.members["幽灵鲨"].initial = -1;
    assert(!verify_pact_recruitment_delta(phone_before, invalid_phone, "阿戈尔", 1).verified);
    OwnedOperator exact_mixed;
    assert(set_owned_form_counts(exact_mixed, { 2, 1 }));
    assert(exact_mixed.copies == 3 && exact_mixed.elite);
    assert(add_initial_copies(exact_mixed));
    assert(exact_mixed.copies == 4 && owned_form_counts(exact_mixed)->initial == 3);
    assert(promote_initial_copies(exact_mixed, 3));
    assert(exact_mixed.copies == 2 && owned_form_counts(exact_mixed)->initial == 0);
    assert(owned_form_counts(exact_mixed)->elite == 2);
    std::map<std::string, OwnedOperator> recounted_roster { { "幽灵鲨", { 1, true, true } },
                                                            { "斯卡蒂", { 2, false, true } },
                                                            { "水月", { 2, false, false } },
                                                            { "安哲拉", { 1, false, false } },
                                                            { "空弦", { 1, false, false } } };
    // Two of three initial Ghost bodies occupied the field before synthesis.
    // Two remaining deployed bodies and seven total bodies imply five bench
    // bodies; subtracting two bench copies during synthesis would claim four.
    assert(bench_population_from_roster(recounted_roster, 2) == 5);
    assert(!bench_population_from_roster(recounted_roster, 8));
    assert(!bench_population_from_roster(recounted_roster, -1));
    assert(!bench_population_from_roster(recounted_roster, 9));
    recounted_roster["幽灵鲨"] = { 2, true, true };
    assert(!bench_population_from_roster(recounted_roster, 2));
    recounted_roster["幽灵鲨"].known_physical_copies = 2;
    assert(bench_population_from_roster(recounted_roster, 2) == 6);
    recounted_roster["幽灵鲨"] = { 19, true, true };
    assert(!bench_population_from_roster(recounted_roster, 2));
    const std::map<std::string, OwnedOperator> full_beacon_exchange {
        { "斯卡蒂", { 1, true, true } },
        { "安哲拉", { 9, false, false } },
        { "水月", { 8, false, false } },
        { "锡人", { 1, false, false } },
    };
    assert(!bench_population_from_roster(full_beacon_exchange, 8));
    assert(bench_population_from_roster(full_beacon_exchange, 8, "锡人") == 10);
    assert(!bench_population_from_roster(full_beacon_exchange, 7, "锡人"));
    assert(!bench_population_from_roster(full_beacon_exchange, 8, "斯卡蒂"));
    assert(!bench_population_from_roster(full_beacon_exchange, 8, "克莱门莎"));
    const std::map<std::string, OperatorFormCounts> provisional_exchange {
        { "斯卡蒂", { 0, 1 } },
        { "锡人", { 1, 0 } },
        { "铸铁", { 1, 0 } },
        { "幽灵鲨", { 2, 0 } },
    };
    auto read_after_exchange = provisional_exchange;
    read_after_exchange.erase("锡人");
    const auto exact_exchange = verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "锡人", false);
    assert(exact_exchange && exact_exchange->consumed == "锡人" && exact_exchange->recovered_initial.empty());
    read_after_exchange.at("斯卡蒂").initial = 1;
    const auto recovered_exchange = verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "锡人", true);
    assert(
        recovered_exchange && recovered_exchange->consumed == "锡人" &&
        recovered_exchange->recovered_initial == "斯卡蒂");
    assert(!verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "锡人", false));
    assert(!verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "铸铁", true));
    assert(!verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "", true));
    ++read_after_exchange.at("幽灵鲨").initial;
    assert(!verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "锡人", true));
    --read_after_exchange.at("幽灵鲨").initial;
    read_after_exchange.at("斯卡蒂") = { 0, 2 };
    assert(!verify_beacon_roster_delta(provisional_exchange, read_after_exchange, "锡人", true));
    assert(!promote_initial_copies(exact_mixed, 3));
    assert(!add_initial_copies(exact_mixed, 0));
    assert(!set_owned_form_counts(exact_mixed, { -1, 1 }));
    assert(exact_mixed.copies == 2 && owned_form_counts(exact_mixed)->elite == 2);
    OwnedOperator legacy_ambiguous { 2, true, true };
    assert(!owned_form_counts(legacy_ambiguous));
    assert(!add_initial_copies(legacy_ambiguous));
    assert(!promote_initial_copies(legacy_ambiguous, 3));
    auto mixed_row = owned_operator_snapshot("幽灵鲨", exact_mixed);
    assert(mixed_row.at("initial_copies").as_integer() == 0);
    assert(mixed_row.at("elite_copies").as_integer() == 2);
    assert(mixed_row.at("physical_copies").as_integer() == 2);
    OwnedOperator restored_forms;
    assert(restore_owned_operator(mixed_row, restored_forms));
    assert(restored_forms.copies == 2 && owned_form_counts(restored_forms)->elite == 2);
    assert(restore_owned_operator(owned_operator_snapshot("幽灵鲨", legacy_ambiguous), restored_forms));
    assert(restored_forms.copies == 2 && !owned_form_counts(restored_forms));
    assert(restore_owned_operator(
        json::object { { "initial_copies", 0 }, { "elite", true }, { "deployed", true } },
        restored_forms));
    assert(restored_forms.copies == 1 && owned_form_counts(restored_forms)->elite == 1);
    for (const auto& bad_row : std::vector<json::value> {
             json::array {},
             json::object { { "initial_copies", 1 }, { "elite", true } },
             json::object { { "initial_copies", -1 }, { "elite", false }, { "deployed", false } },
             json::object { { "initial_copies", 1.5 }, { "elite", false }, { "deployed", false } },
             json::object { { "initial_copies", "1" }, { "elite", false }, { "deployed", false } },
             json::object { { "initial_copies", 1 },
                            { "elite_copies", true },
                            { "elite", true },
                            { "deployed", false } },
             json::object { { "initial_copies", 1 }, { "elite_copies", 1 }, { "elite", false }, { "deployed", false } },
             json::object { { "initial_copies", 0 }, { "elite", false }, { "deployed", true } },
             json::object { { "initial_copies", 1 },
                            { "elite_copies", 1 },
                            { "physical_copies", 1 },
                            { "elite", true },
                            { "deployed", false } },
             json::object { { "initial_copies", 1 },
                            { "elite_copies", 1 },
                            { "form_counts_known", false },
                            { "elite", true },
                            { "deployed", false } },
             json::object { { "initial_copies", 20 },
                            { "elite_copies", 1 },
                            { "elite", true },
                            { "deployed", false } } }) {
        assert(!restore_owned_operator(bad_row, restored_forms));
        assert(restored_forms.copies == 1 && owned_form_counts(restored_forms)->elite == 1);
    }
    invalid_phone.members["幽灵鲨"] = { 0, 19 };
    assert(!verify_pact_recruitment_delta(phone_before, invalid_phone, "阿戈尔", 1).verified);
    invalid_phone.members["unknown"] = { 1, 0 };
    assert(!verify_pact_recruitment_delta(phone_before, invalid_phone, "阿戈尔", 1).verified);
    // Several configured carry candidates used to be labeled protected at
    // once, so a valid Ghost -> dollkeeper -> Skadi chain raised false alarms.
    std::vector<EgirEntity> current_egir_roles {
        { "ghost", "幽灵鲨", { 3, 4 }, 'E', true, 1, EgirIntent::Core, 100, 2 },
        { "dollkeeper", "归溟幽灵鲨", { 4, 4 }, 'E', true, 4, EgirIntent::Core, 200, 2 },
        { "skadi", "斯卡蒂", { 5, 4 }, 'E', true, 3, EgirIntent::Core, 300, 2 }
    };
    assert(!project_egir_mark_closure(current_egir_roles, true).problems.empty());
    assert(designate_egir_output(current_egir_roles) == "ghost");
    assert(current_egir_roles[1].intent == EgirIntent::Relay && current_egir_roles[2].intent == EgirIntent::Relay);
    assert(project_egir_mark_closure(current_egir_roles, true).problems.empty());
    current_egir_roles.push_back({ "terminal", "克莱门莎", { 2, 4 }, 'E', true, 6, EgirIntent::Relay, 500, 2 });
    assert(designate_egir_output(current_egir_roles) == "terminal");
    assert(current_egir_roles.front().intent == EgirIntent::Relay);
    assert(project_egir_mark_closure(current_egir_roles, true).problems.empty());
    current_egir_roles.push_back({ "terminal-copy", "克莱门莎", { 7, 3 }, 'E', true, 6, EgirIntent::Relay, 500, 2 });
    assert(!designate_egir_output(current_egir_roles));
    assert(std::none_of(current_egir_roles.begin(), current_egir_roles.end(), [](const auto& unit) {
        return unit.intent == EgirIntent::Core;
    }));
    auto dollkeeper_only = std::vector<EgirEntity> { current_egir_roles[1] };
    assert(!designate_egir_output(dollkeeper_only));
    std::vector<EgirEntity> r10_chain {
        { "幽灵鲨#3.4", "幽灵鲨", { 3, 4 }, 'E', true, 1, EgirIntent::Relay, 390, 2 },
        { "斯卡蒂#4.4", "斯卡蒂", { 4, 4 }, 'E', true, 3, EgirIntent::Relay, 842, 1 },
        { "乌尔比安#5.4", "乌尔比安", { 5, 4 }, 'E', true, 5, EgirIntent::Relay, 1317, 2 },
    };
    const std::vector<DeploymentUnit> r10_target {
        { .id = "幽灵鲨", .cell = { 3, 4 }, .facing = 'E' },
        { .id = "斯卡蒂", .cell = { 4, 4 }, .facing = 'E' },
        { .id = "乌尔比安", .cell = { 5, 4 }, .facing = 'E' },
    };
    assert(designate_egir_output(r10_chain) == "乌尔比安#5.4");
    assert(egir_output_on_reached_target(r10_chain, r10_target, "幽灵鲨") == "幽灵鲨#3.4");
    assert(r10_chain[2].intent == EgirIntent::Relay);
    assert(project_egir_mark_closure(r10_chain, true).problems.empty());
    r10_chain[1].facing = 'N';
    assert(!egir_output_on_reached_target(r10_chain, r10_target, "幽灵鲨"));
    r10_chain[1].facing = '\0';
    assert(!egir_output_on_reached_target(r10_chain, r10_target, "幽灵鲨"));
    r10_chain[1].facing = 'E';
    r10_chain[1].cell = { 4, 3 };
    assert(!egir_output_on_reached_target(r10_chain, r10_target, "幽灵鲨"));
    // An executable Egir target has its own growth/core/material objective.
    // A ready target must be stable instead of inviting another rearrangement.
    std::vector<EgirPlacementUnit> egir_placement;
    const std::vector<EgirEntity> egir_placement_entities {
        { "Ghost", "Ghost", { 5, 4 }, 'W', true, 1, EgirIntent::Core, 100, 2 },
        { "Gladiia", "Gladiia", { 3, 4 }, 'N', true, 2, EgirIntent::Relay, 200, 1 },
        { "Skadi", "Skadi", { 4, 4 }, 'E', true, 3, EgirIntent::Relay, 300, 2 },
        { "Donor", "Donor", { 6, 4 }, 'W', false, 6, EgirIntent::Material, 400, 3 },
        { "Medic", "Medic", { 3, 3 }, 'E', false, 2, EgirIntent::ProtectedSupport, 80, 1 }
    };
    for (const auto& entity : egir_placement_entities) {
        EgirPlacementUnit input;
        input.entity = entity;
        auto& unit = input.deployment;
        unit.id = entity.id;
        unit.cell = entity.cell;
        unit.facing = entity.facing;
        unit.block_count = entity.block_count.value();
        unit.frontline = entity.id != "Medic";
        unit.healer = entity.id == "Medic";
        unit.damage_output = !unit.healer;
        unit.range_known = true;
        unit.local_range = unit.healer ? std::vector<BoardCell> { { 0, -1 }, { 1, -1 } }
                                       : std::vector<BoardCell> { { 0, 0 }, { 1, 0 } };
        for (int col = 3; col <= 9; ++col) {
            unit.placement_cells.emplace_back(col, 4);
        }
        if (unit.healer) {
            unit.placement_cells.push_back(entity.cell);
        }
        input.core_priority = entity.id == "Ghost" ? 10 : 1;
        input.expendable_material = entity.id == "Donor";
        input.same_row_recruitment_members = entity.id == "Gladiia" ? 3 : 0;
        egir_placement.push_back(std::move(input));
    }
    EgirFormationContext egir_request;
    egir_request.pact_active = true;
    egir_request.home = { 2, 4 };
    egir_request.lanes = { { "upper",
                             { { 9, 1 },
                               { 8, 1 },
                               { 7, 1 },
                               { 6, 1 },
                               { 5, 1 },
                               { 5, 2 },
                               { 5, 3 },
                               { 5, 4 },
                               { 4, 4 },
                               { 3, 4 },
                               { 2, 4 } } },
                           { "lower",
                             { { 9, 4 }, { 8, 4 }, { 7, 4 }, { 6, 4 }, { 5, 4 }, { 4, 4 }, { 3, 4 }, { 2, 4 } } } };
    const auto egir_target = plan_egir_formation(egir_placement, egir_request);
    assert(egir_target.input_complete && egir_target.found && !egir_target.current_season_semantics_verified);
    assert(egir_target.core == "Ghost" && egir_target.chain.size() == 4 && egir_target.chain.back() == "Donor");
    assert((egir_target.units.front().cell == BoardCell { 3, 4 }));
    assert(egir_target.conditional_consumption.conditional_unique_target_layers == 11);
    assert(egir_target.conditional_consumption.problems.empty());
    assert(range_covers(egir_target.units.back(), egir_target.units.front().cell));
    // A non-Egir ranged unit can cover the contact from its registered tile
    // even if its previous facing aims away from both approaches.
    auto egir_with_ranged_support = egir_placement;
    EgirPlacementUnit support;
    support.entity = { "Ranged", "Ranged", { 5, 2 }, 'N', false, 1, EgirIntent::ProtectedSupport, 100, 1 };
    support.deployment.id = support.entity.id;
    support.deployment.cell = support.entity.cell;
    support.deployment.facing = support.entity.facing;
    support.deployment.damage_output = true;
    support.deployment.range_known = true;
    support.deployment.local_range = { { 2, 0 } };
    support.deployment.placement_cells = { { 5, 2 }, { 6, 4 } };
    egir_with_ranged_support.push_back(support);
    const auto ranged_plan = plan_egir_formation(egir_with_ranged_support, egir_request);
    assert(ranged_plan.found && ranged_plan.chain == egir_target.chain);
    assert(ranged_plan.units.back().cell == support.deployment.cell);
    assert(ranged_plan.units.back().facing == 'S');
    assert(range_covers(ranged_plan.units.back(), { 5, 4 }));
    // Current failure: a dollkeeper relay outranked Ghost, leaving Ghost at
    // the red entrance. An explicit head prefix must survive that priority
    // conflict, extend beyond the first three, and refuse an unsafe fallback.
    auto ordered_egir = egir_placement;
    ordered_egir[1].core_priority = 1000;
    auto ordered_request = egir_request;
    ordered_request.defended_chain_prefix = { "Ghost", "Gladiia", "Skadi" };
    const auto ordered_plan = plan_egir_formation(ordered_egir, ordered_request);
    assert(ordered_plan.found && ordered_plan.core == "Ghost");
    assert((ordered_plan.chain == std::vector<std::string> { "Ghost", "Gladiia", "Skadi", "Donor" }));
    for (size_t index = 0; index < 3; ++index) {
        assert((ordered_plan.units[index].cell == BoardCell(3 + static_cast<int>(index), 4)));
        assert(ordered_plan.units[index].facing == 'E');
    }
    auto blocked_anchor = ordered_request;
    blocked_anchor.target_admissible = [](const auto&) {
        return false;
    };
    assert(!plan_egir_formation(ordered_egir, blocked_anchor).found);
    // M04's road ends after the second home-adjacent tile. The preferred
    // third member is reachable by turning north, not by occupying a gap.
    auto bent_egir = egir_placement;
    const std::vector<BoardCell> bent_initial { { 4, 4 }, { 5, 3 }, { 6, 3 }, { 7, 3 }, { 3, 3 } };
    for (size_t i = 0; i < bent_egir.size(); ++i) {
        auto& unit = bent_egir[i];
        unit.entity.cell = unit.deployment.cell = bent_initial[i];
        unit.entity.facing = unit.deployment.facing = 'E';
        unit.deployment.placement_cells.clear();
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 11; ++col) {
                if (terrain_allows_deployment("m04", { col, row }, unit.deployment.frontline)) {
                    unit.deployment.placement_cells.emplace_back(col, row);
                }
            }
        }
    }
    auto bent_request = egir_request;
    bent_request.lanes = terrain_layout_model("m04")->lanes;
    for (const std::string name : { "Ghost", "Gladiia", "Skadi" }) {
        assert(append_egir_defended_name(bent_request.defended_chain_names, bent_egir, name, bent_request.home));
    }
    const auto bent_plan = plan_egir_formation(bent_egir, bent_request);
    assert(bent_plan.found && bent_plan.core == "Ghost" && bent_plan.chain.size() == 4);
    assert((bent_plan.units[0].cell == BoardCell(3, 4)) && bent_plan.units[0].facing == 'E');
    assert((bent_plan.units[1].cell == BoardCell(4, 4)) && bent_plan.units[1].facing == 'N');
    assert((bent_plan.units[2].cell == BoardCell(4, 3)));
    assert(bent_plan.conditional_consumption.problems.empty());
    std::vector<DeploymentUnit> bent_current;
    for (const auto& unit : bent_egir) {
        bent_current.push_back(unit.deployment);
    }
    const auto bent_sequence = sequence_deployment(bent_current, bent_plan.units, 1500);
    assert(bent_sequence.complete && bent_sequence.steps.size() <= 16);
    auto mirrored_bent = bent_egir;
    auto mirrored_bent_request = bent_request;
    mirrored_bent_request.home.first = 10 - mirrored_bent_request.home.first;
    mirrored_bent_request.chain_facing = 'W';
    mirrored_bent_request.defended_chain_names.clear();
    for (auto& unit : mirrored_bent) {
        unit.entity.cell.first = 10 - unit.entity.cell.first;
        unit.deployment.cell = unit.entity.cell;
        unit.entity.facing = unit.deployment.facing = 'W';
        for (auto& cell : unit.deployment.placement_cells) {
            cell.first = 10 - cell.first;
        }
    }
    for (auto& lane : mirrored_bent_request.lanes) {
        for (auto& cell : lane.path) {
            cell.first = 10 - cell.first;
        }
    }
    for (const std::string name : { "Ghost", "Gladiia", "Skadi" }) {
        assert(append_egir_defended_name(
            mirrored_bent_request.defended_chain_names,
            mirrored_bent,
            name,
            mirrored_bent_request.home,
            'W'));
    }
    const auto mirrored_bent_plan = plan_egir_formation(mirrored_bent, mirrored_bent_request);
    assert(mirrored_bent_plan.found && mirrored_bent_plan.core == "Ghost");
    assert((mirrored_bent_plan.units[0].cell == BoardCell(7, 4)) && mirrored_bent_plan.units[0].facing == 'W');
    assert((mirrored_bent_plan.units[1].cell == BoardCell(6, 4)) && mirrored_bent_plan.units[1].facing == 'N');
    auto duplicate_bent = bent_egir;
    duplicate_bent[1].entity.cell = duplicate_bent[1].deployment.cell = { 8, 3 };
    duplicate_bent[2].entity.cell = duplicate_bent[2].deployment.cell = { 5, 3 };
    duplicate_bent[2].deployment.movable = false;
    auto fixed_corner_skadi = duplicate_bent[2];
    fixed_corner_skadi.entity.id = fixed_corner_skadi.deployment.id = "Skadi-corner-copy";
    fixed_corner_skadi.entity.cell = fixed_corner_skadi.deployment.cell = { 4, 3 };
    duplicate_bent.push_back(fixed_corner_skadi);
    auto duplicate_bent_request = bent_request;
    duplicate_bent_request.defended_chain_names.clear();
    for (const std::string name : { "Ghost", "Gladiia", "Skadi" }) {
        assert(append_egir_defended_name(
            duplicate_bent_request.defended_chain_names,
            duplicate_bent,
            name,
            duplicate_bent_request.home));
    }
    const auto duplicate_bent_plan = plan_egir_formation(duplicate_bent, duplicate_bent_request);
    assert(duplicate_bent_plan.found && duplicate_bent_plan.core == "Ghost");
    assert(duplicate_bent_plan.chain[2] == "Skadi-corner-copy");
    assert((duplicate_bent_plan.units[2].cell == BoardCell(5, 3)));
    assert((duplicate_bent_plan.units.back().cell == BoardCell(4, 3)));
    assert(duplicate_bent_plan.conditional_consumption.distinct_egir_members == 3);
    std::vector<DeploymentUnit> duplicate_bent_current;
    for (const auto& unit : duplicate_bent) {
        duplicate_bent_current.push_back(unit.deployment);
    }
    const auto duplicate_bent_sequence = sequence_deployment(duplicate_bent_current, duplicate_bent_plan.units, 1500);
    assert(duplicate_bent_sequence.complete && duplicate_bent_sequence.steps.size() <= 16);
    assert(
        std::none_of(duplicate_bent_sequence.steps.begin(), duplicate_bent_sequence.steps.end(), [](const auto& step) {
            return step.unit == "Skadi" || step.unit == "Skadi-corner-copy";
        }));
    // R8 live: two fixed Skadi copies were outside the preferred third
    // cell. Requiring the first copy there rejected every Ghost/relay chain.
    auto fixed_duplicate_egir = ordered_egir;
    fixed_duplicate_egir[2].entity.cell = fixed_duplicate_egir[2].deployment.cell = { 5, 3 };
    fixed_duplicate_egir[2].deployment.placement_cells.push_back({ 5, 3 });
    fixed_duplicate_egir[2].deployment.movable = false;
    auto duplicate_skadi = fixed_duplicate_egir[2];
    duplicate_skadi.entity.id = duplicate_skadi.deployment.id = "Skadi-copy";
    duplicate_skadi.entity.cell = duplicate_skadi.deployment.cell = { 7, 4 };
    fixed_duplicate_egir.push_back(duplicate_skadi);
    const DeploymentStep face_copy { DeploymentStepKind::Face, "Skadi-copy", "", { 7, 4 }, { 7, 4 }, 'N' };
    const auto physical_face = egir_field_step(face_copy, fixed_duplicate_egir);
    assert(physical_face && physical_face->unit == "Skadi" && physical_face->from == duplicate_skadi.entity.cell);
    auto wrong_copy = face_copy;
    wrong_copy.from = wrong_copy.to = fixed_duplicate_egir[2].entity.cell;
    assert(!egir_field_step(wrong_copy, fixed_duplicate_egir));
    auto move_copy = face_copy;
    move_copy.kind = DeploymentStepKind::Move;
    move_copy.to = { 6, 4 };
    assert(!egir_field_step(move_copy, fixed_duplicate_egir));
    const DeploymentStep swap_into_copy { DeploymentStepKind::Swap, "Ghost", "Skadi-copy", { 3, 4 }, { 7, 4 }, 'E' };
    assert(!egir_field_step(swap_into_copy, fixed_duplicate_egir));

    auto fixed_request = ordered_request;
    fixed_request.defended_chain_prefix.clear();
    assert(append_egir_defended_member(fixed_request.defended_chain_prefix, fixed_duplicate_egir, "Ghost", { 2, 4 }));
    assert(append_egir_defended_member(fixed_request.defended_chain_prefix, fixed_duplicate_egir, "Gladiia", { 2, 4 }));
    assert(!append_egir_defended_member(fixed_request.defended_chain_prefix, fixed_duplicate_egir, "Skadi", { 2, 4 }));
    const auto fixed_plan = plan_egir_formation(fixed_duplicate_egir, fixed_request);
    assert(fixed_plan.found && fixed_plan.core == "Ghost");
    assert((fixed_plan.units.front().cell == BoardCell(3, 4)));
    assert((fixed_plan.units[2].cell == BoardCell(5, 3)));
    assert((fixed_plan.units.back().cell == BoardCell(7, 4)));
    assert(fixed_plan.conditional_consumption.problems.empty());
    auto terminal_output = ordered_egir.front();
    terminal_output.entity.id = terminal_output.entity.name = terminal_output.deployment.id = "Terminal";
    terminal_output.entity.cell = terminal_output.deployment.cell = { 7, 4 };
    terminal_output.entity.facing = terminal_output.deployment.facing = 'E';
    terminal_output.core_priority = 2000;
    ordered_egir.front().entity.intent = EgirIntent::Relay;
    ordered_egir.push_back(terminal_output);
    ordered_request.defended_chain_prefix = { "Terminal", "Gladiia", "Skadi", "Ghost" };
    const auto terminal_plan = plan_egir_formation(ordered_egir, ordered_request);
    assert(terminal_plan.found && terminal_plan.core == "Terminal");
    assert((terminal_plan.units.back().cell == BoardCell(3, 4)) && terminal_plan.units.back().facing == 'E');
    assert((terminal_plan.chain == std::vector<std::string> { "Terminal", "Gladiia", "Skadi", "Ghost", "Donor" }));
    auto boss_short_chain = ordered_egir;
    for (auto& unit : boss_short_chain) {
        std::erase(unit.deployment.placement_cells, BoardCell(9, 4));
    }
    boss_short_chain.back().required_cell = BoardCell(7, 4);
    auto boss_prefix_request = ordered_request;
    boss_prefix_request.stationary_boss = true;
    boss_prefix_request.boss_cells = { { 8, 4 } };
    const auto boss_prefix_plan = plan_egir_formation(boss_short_chain, boss_prefix_request);
    assert(
        boss_prefix_plan.found && boss_prefix_plan.core == "Terminal" &&
        !boss_prefix_plan.attacking_core_separate_from_chain);
    assert(boss_prefix_plan.chain.front() == "Terminal" && boss_prefix_plan.chain.size() == 2);
    auto doll_only_head = egir_placement;
    for (auto& input : doll_only_head) {
        input.eligible_chain_head = false;
    }
    assert(!plan_egir_formation(doll_only_head, egir_request).found);
    auto egir_alternate_request = egir_request;
    egir_alternate_request.target_admissible = [](const auto& units) {
        return units.front().cell != BoardCell(3, 4);
    };
    const auto egir_alternate = plan_egir_formation(egir_placement, egir_alternate_request);
    assert(egir_alternate.found && egir_alternate.units.front().cell != BoardCell(3, 4));
    egir_alternate_request.target_admissible = [](const auto&) {
        return false;
    };
    assert(!plan_egir_formation(egir_placement, egir_alternate_request).found);
    auto unreachable_preferred_core = egir_placement;
    unreachable_preferred_core.front().entity.cell = { 9, 4 };
    unreachable_preferred_core.front().entity.facing = 'E';
    unreachable_preferred_core.front().deployment.cell = { 9, 4 };
    unreachable_preferred_core.front().deployment.facing = 'E';
    unreachable_preferred_core.front().deployment.movable = false;
    unreachable_preferred_core.front().deployment.placement_cells = { { 9, 4 } };
    const auto fallback_core = plan_egir_formation(unreachable_preferred_core, egir_request);
    assert(fallback_core.found && fallback_core.core != "Ghost");
    assert(fallback_core.evaluations <= egir_request.evaluation_budget);
    for (size_t index = 0; index < egir_placement.size(); ++index) {
        egir_placement[index].deployment = egir_target.units[index];
        egir_placement[index].entity.cell = egir_target.units[index].cell;
        egir_placement[index].entity.facing = egir_target.units[index].facing;
    }
    const auto egir_stable = plan_egir_formation(egir_placement, egir_request);
    assert(egir_stable.found && egir_stable.changed_units == 0);
    const auto egir_no_input = sequence_deployment(egir_target.units, egir_stable.units);
    assert(egir_no_input.complete && egir_no_input.steps.empty());
    auto secondary_output = egir_placement;
    auto side_source = egir_placement[1];
    side_source.entity.id = side_source.entity.name = side_source.deployment.id = "SideOutput";
    side_source.entity.cell = side_source.deployment.cell = { 4, 2 };
    side_source.entity.facing = side_source.deployment.facing = 'E';
    side_source.deployment.placement_cells = { { 4, 2 } };
    side_source.deployment.frontline = false;
    side_source.deployment.local_range = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 } };
    side_source.core_priority = 0;
    side_source.same_row_recruitment_members = 0;
    secondary_output.push_back(side_source);
    auto side_donor = side_source;
    side_donor.entity.id = side_donor.entity.name = side_donor.deployment.id = "SideDonor";
    side_donor.entity.cell = side_donor.deployment.cell = { 5, 2 };
    side_donor.entity.facing = side_donor.deployment.facing = 'N';
    side_donor.deployment.placement_cells = { { 5, 2 } };
    side_donor.deployment.movable = side_donor.deployment.damage_output = false;
    secondary_output.push_back(side_donor);
    auto secondary_request = egir_request;
    secondary_request.lanes.front().path = { { 9, 2 }, { 8, 2 }, { 7, 2 }, { 6, 2 }, { 5, 2 },
                                             { 5, 3 }, { 5, 4 }, { 4, 4 }, { 3, 4 }, { 2, 4 } };
    const auto secondary_plan = plan_egir_formation(secondary_output, secondary_request);
    assert(secondary_plan.found && secondary_plan.units[5].facing == 'E');
    const auto side_consumption = std::find_if(
        secondary_plan.conditional_consumption.sources.begin(),
        secondary_plan.conditional_consumption.sources.end(),
        [](const auto& source) { return source.source == "SideOutput"; });
    assert(side_consumption != secondary_plan.conditional_consumption.sources.end());
    assert(
        std::find(side_consumption->marked_targets.begin(), side_consumption->marked_targets.end(), "SideDonor") !=
        side_consumption->marked_targets.end());
    auto egir_guarded = egir_placement;
    egir_guarded[3].entity.intent = EgirIntent::ProtectedSupport;
    const auto egir_protected = plan_egir_formation(egir_guarded, egir_request);
    assert(egir_protected.found && egir_protected.chain.size() == 3);
    for (const auto& victim : egir_protected.conditional_consumption.victims) {
        assert(victim.id != "Donor" && victim.id != "Medic");
    }
    auto egir_immovable = egir_placement;
    egir_immovable[0].deployment.movable = false;
    egir_immovable[0].deployment.facing = egir_immovable[0].entity.facing = 'W';
    assert(!plan_egir_core_chain(egir_immovable, egir_request, "Ghost").found);
    const auto fixed_core_fallback = plan_egir_formation(egir_immovable, egir_request);
    assert(fixed_core_fallback.found && fixed_core_fallback.core != "Ghost");
    assert(fixed_core_fallback.units.front().cell == egir_immovable.front().entity.cell);
    assert(fixed_core_fallback.units.front().facing == 'W');
    for (auto& unit : egir_immovable) {
        unit.deployment.movable = false;
        unit.deployment.facing = unit.entity.facing = 'W';
    }
    assert(!plan_egir_formation(egir_immovable, egir_request).found);
    auto egir_missing_identity = egir_placement;
    egir_missing_identity[1].entity.id = egir_missing_identity[0].entity.id;
    assert(!plan_egir_formation(egir_missing_identity, egir_request).input_complete);
    auto egir_tiny_budget = egir_request;
    egir_tiny_budget.evaluation_budget = 1;
    const auto egir_bounded = plan_egir_formation(egir_placement, egir_tiny_budget);
    assert(egir_bounded.evaluations == 1 && egir_bounded.budget_exhausted);
    auto egir_boss = egir_request;
    egir_boss.stationary_boss = true;
    assert(!plan_egir_formation(egir_placement, egir_boss).input_complete);
    egir_boss.boss_cells = { { 7, 4 } };
    const auto egir_boss_target = plan_egir_formation(egir_placement, egir_boss);
    assert(egir_boss_target.found && range_covers(egir_boss_target.units.front(), { 7, 4 }));
    // A stationary boss can favor keeping a fast attacker over passing its
    // slightly higher attack stat to the head. Both layouts have two attackers.
    auto weighted_head = egir_placement[0];
    weighted_head.entity.cell = weighted_head.deployment.cell = { 5, 4 };
    weighted_head.entity.facing = weighted_head.deployment.facing = 'E';
    weighted_head.deployment.placement_cells = { { 5, 4 } };
    weighted_head.required_facing = 'E';
    auto fast_relay = egir_placement[1];
    fast_relay.entity.cell = fast_relay.deployment.cell = { 6, 4 };
    fast_relay.entity.facing = fast_relay.deployment.facing = 'N';
    fast_relay.entity.base_attack = 450;
    fast_relay.deployment.placement_cells = { { 6, 4 }, { 7, 4 } };
    fast_relay.deployment.local_range = { { 0, 0 } };
    fast_relay.required_facing = 'N';
    auto slow_relay = egir_placement[2];
    slow_relay.entity.cell = slow_relay.deployment.cell = { 7, 4 };
    slow_relay.entity.facing = slow_relay.deployment.facing = 'N';
    slow_relay.entity.base_attack = 420;
    slow_relay.deployment.placement_cells = fast_relay.deployment.placement_cells;
    slow_relay.deployment.local_range = fast_relay.deployment.local_range;
    slow_relay.required_facing = 'N';
    auto weighted_boss = egir_boss;
    weighted_boss.boss_cells = { { 6, 4 }, { 7, 4 } };
    const auto unweighted_plan =
        plan_egir_core_chain({ weighted_head, fast_relay, slow_relay }, weighted_boss, weighted_head.entity.id);
    assert(unweighted_plan.found && unweighted_plan.chain.back() == fast_relay.entity.id);
    assert(unweighted_plan.stationary_boss_basic_attack_weight == 0.0);
    weighted_head.deployment.basic_attack_weight = 100;
    fast_relay.deployment.basic_attack_weight = 450;
    slow_relay.deployment.basic_attack_weight = 105;
    const auto weighted_plan =
        plan_egir_core_chain({ weighted_head, fast_relay, slow_relay }, weighted_boss, weighted_head.entity.id);
    assert(weighted_plan.found && weighted_plan.chain.back() == slow_relay.entity.id);
    assert(weighted_plan.boss_opening_surviving_attackers == unweighted_plan.boss_opening_surviving_attackers);
    assert(std::abs(weighted_plan.stationary_boss_basic_attack_weight - 970.0) < 0.001);

    // N12 hidden Cocoon: the head faces west from the western edge of the
    // projected footprint. Its own cell overlaps, but only an east-facing
    // attack extends toward the estimated spawn in this row.
    auto hidden_head = weighted_head;
    hidden_head.entity.cell = hidden_head.deployment.cell = { 8, 3 };
    hidden_head.entity.facing = hidden_head.deployment.facing = 'W';
    hidden_head.deployment.placement_cells = { { 8, 3 } };
    hidden_head.deployment.local_range = { { 0, 0 }, { 1, 0 } };
    hidden_head.required_facing.reset();
    auto hidden_relay = fast_relay;
    hidden_relay.entity.cell = hidden_relay.deployment.cell = { 7, 3 };
    hidden_relay.deployment.placement_cells = { { 7, 3 }, { 9, 3 } };
    auto hidden_cocoon = egir_boss;
    hidden_cocoon.boss_cells = estimate_five_by_three_boss_footprint({ 10, 3 });
    hidden_cocoon.estimated_stationary_boss_spawn = { { 10, 3 } };
    const auto hidden_forward_plan = plan_egir_formation({ hidden_head, hidden_relay }, hidden_cocoon);
    assert(hidden_forward_plan.found && hidden_forward_plan.core == hidden_head.entity.id &&
           hidden_forward_plan.boss_core_early_basic_attack);
    assert(hidden_forward_plan.units.front().facing == 'E' && range_covers(hidden_forward_plan.units.front(), { 9, 3 }));
    hidden_head.required_facing = 'W';
    const auto overlap_only = plan_egir_formation({ hidden_head, hidden_relay }, hidden_cocoon);
    assert(overlap_only.found && !overlap_only.boss_core_early_basic_attack);
    assert(overlap_only.boss_opening_surviving_attackers == 1);

    auto egir_with_protected_output = egir_placement;
    auto boss_support = side_source;
    boss_support.entity.egir_member = false;
    boss_support.entity.intent = EgirIntent::ProtectedSupport;
    boss_support.deployment.local_range = { { 1, 0 } };
    boss_support.deployment.placement_cells = { { 4, 2 }, { 6, 2 } };
    boss_support.preferred_boss_output = true;
    egir_with_protected_output.push_back(boss_support);
    auto opening_egir_boss = egir_boss;
    opening_egir_boss.stationary_boss = false;
    opening_egir_boss.boss_opening_only = true;
    opening_egir_boss.lanes.clear();
    opening_egir_boss.boss_cells.push_back({ 7, 2 });
    const auto boss_support_plan = plan_egir_formation(egir_with_protected_output, opening_egir_boss);
    assert(boss_support_plan.found && boss_support_plan.boss_priority_attackers == 2);
    assert(boss_support_plan.units.back().cell == BoardCell(6, 2) && boss_support_plan.units.back().facing == 'E');
    // A surviving off-chain attacker without the configured carry flag also
    // gets an opening pose, and delayed skill range is not an opening hit.
    auto off_chain_boss_roster = egir_with_protected_output;
    off_chain_boss_roster.back().preferred_boss_output = false;
    const auto off_chain_opening = plan_egir_formation(off_chain_boss_roster, opening_egir_boss);
    assert(off_chain_opening.found && off_chain_opening.boss_priority_attackers == 1);
    assert((off_chain_opening.units.back().cell == BoardCell { 6, 2 }));
    assert(off_chain_opening.units.back().facing == 'E');
    const int opening_with_basic_attack = off_chain_opening.boss_opening_surviving_attackers;
    assert(opening_with_basic_attack >= 2);
    off_chain_boss_roster.back().deployment.boss_skill_attack_range = { { 1, 0 } };
    off_chain_boss_roster.back().deployment.local_range = { { 0, 0 } };
    const auto off_chain_skill_only = plan_egir_formation(off_chain_boss_roster, opening_egir_boss);
    assert(off_chain_skill_only.found && off_chain_skill_only.units.back().facing == 'E');
    assert(off_chain_skill_only.boss_opening_surviving_attackers == opening_with_basic_attack - 1);

    // The protected attacker should cover the part of the route missed by the
    // head. A relay about to be consumed does not fill a coverage gap.
    auto route_head = egir_placement.front();
    route_head.entity.cell = route_head.deployment.cell = { 5, 4 };
    route_head.entity.facing = route_head.deployment.facing = 'E';
    route_head.deployment.placement_cells = { { 5, 4 } };
    auto route_relay = egir_placement[1];
    route_relay.entity.cell = route_relay.deployment.cell = { 6, 4 };
    route_relay.entity.facing = route_relay.deployment.facing = 'E';
    route_relay.required_facing = 'E';
    route_relay.deployment.placement_cells = { { 6, 4 } };
    route_relay.deployment.local_range = { { 2, 0 } };
    auto route_support = boss_support;
    route_support.entity.cell = route_support.deployment.cell = { 6, 3 };
    route_support.entity.facing = route_support.deployment.facing = 'S';
    route_support.deployment.placement_cells = { { 6, 3 } };
    auto complementary_route = opening_egir_boss;
    complementary_route.boss_opening_only = false;
    complementary_route.boss_cells = { { 9, 4 } };
    complementary_route.boss_movement_waypoints = { { 6, 4 }, { 7, 3 }, { 8, 4 } };
    const auto complementary_plan =
        plan_egir_core_chain({ route_head, route_relay, route_support }, complementary_route, "Ghost");
    assert(complementary_plan.found && complementary_plan.units.back().facing == 'E');
    assert(egir_marked_for_consumption(complementary_plan.conditional_consumption, route_relay.entity.id));
    assert(!egir_marked_for_consumption(complementary_plan.conditional_consumption, route_support.entity.id));
    assert(complementary_plan.boss_core_movement_waypoints == 1);
    assert(complementary_plan.boss_surviving_attackers_movement_waypoints == 2);
    assert(complementary_plan.conditional_consumption.victims.size() == 1);
    assert(complementary_plan.conditional_consumption.victims.front().id == route_relay.entity.id);
    auto independent_attacker = egir_placement;
    auto clem_attacker = independent_attacker.front();
    clem_attacker.entity.id = clem_attacker.entity.name = clem_attacker.deployment.id = "Clementia";
    clem_attacker.entity.cell = clem_attacker.deployment.cell = { 7, 4 };
    clem_attacker.entity.facing = clem_attacker.deployment.facing = 'E';
    clem_attacker.entity.tier = 6;
    clem_attacker.deployment.placement_cells = { { 7, 4 }, { 7, 3 } };
    const auto clem_window = conditional_skill_attack_window("克莱门莎", false, 120);
    assert(clem_window.possible && clem_window.first_activation_seconds == 13 && clem_window.active_seconds == 48);
    clem_attacker.deployment.local_range.assign(clem_window.attack_range.begin(), clem_window.attack_range.end());
    clem_attacker.core_priority = 100;
    independent_attacker.push_back(clem_attacker);
    auto separate_boss = egir_boss;
    separate_boss.boss_cells = { { 9, 3 }, { 10, 3 } };
    separate_boss.boss_cells_are_alternatives = true;
    const auto separate_plan = plan_egir_formation(independent_attacker, separate_boss);
    assert(
        separate_plan.found && separate_plan.core == "Clementia" && separate_plan.attacking_core_separate_from_chain);
    assert((separate_plan.units.back().cell == BoardCell { 7, 3 }) && separate_plan.units.back().facing == 'E');
    assert(separate_plan.chain.front() != "Clementia");
    auto observed_boss_area = separate_boss;
    observed_boss_area.boss_cells = { { 8, 1 }, { 9, 1 }, { 8, 3 }, { 9, 3 } };
    observed_boss_area.boss_cells_are_alternatives = false;
    const auto region_plan = plan_egir_formation(independent_attacker, observed_boss_area);
    assert(region_plan.found && region_plan.core == "Clementia");
    observed_boss_area.boss_cells_are_alternatives = true;
    assert(!plan_egir_formation(independent_attacker, observed_boss_area).found);
    for (const auto& victim : separate_plan.conditional_consumption.victims) {
        assert(victim.id != "Clementia");
    }
    independent_attacker.back().deployment.local_range = { { 0, 0 }, { 1, 0 } };
    assert(!plan_egir_formation(independent_attacker, separate_boss).found);
    assert(!conditional_skill_attack_window("克莱门莎", false, 10).possible);
    assert(!conditional_skill_attack_window("乌尔比安", false, 120).possible);
    SeasonCombatStats basic_weight_fixture {};
    basic_weight_fixture.attack = 1000;
    basic_weight_fixture.attack_interval = 2;
    assert(season_basic_attack_weight(basic_weight_fixture, "band_weakness", true) == 672);
    assert(season_basic_attack_weight(basic_weight_fixture, "band_weakness", false) == 500);
    assert(season_basic_attack_weight(basic_weight_fixture, "", true) == 500);
    assert(season_basic_attack_weight(basic_weight_fixture, "band_evolve", true) == 500);
    const auto ursus_bonus = season_primary_damage_bonuses("乌萨斯", 168);
    assert(ursus_bonus.attack_basis_points == 16'100);
    verify_boss_native_replacement_damage();
    verify_estimated_stationary_boss_coverage();
    assert(season_primary_damage_bonuses("炎", 126).attack_basis_points == 13'640);
    assert(season_primary_damage_bonuses("乌萨斯", -1).attack_basis_points == 0);
    assert(season_primary_damage_bonuses("乌萨斯", 1000).attack_basis_points == 0);
    assert(season_primary_damage_bonuses("阿戈尔", 168).attack_basis_points == 0);
    assert(season_basic_attack_weight(basic_weight_fixture, "", false, ursus_bonus) == 1305);
    assert(season_basic_attack_weight(basic_weight_fixture, "band_weakness", true, ursus_bonus) == 1513);
    const auto leithanien_bonus = season_primary_damage_bonuses("莱塔尼亚", 156);
    assert(leithanien_bonus.attack_basis_points == 18'600);
    assert(leithanien_bonus.outgoing_damage_basis_points == 0);
    assert(season_basic_attack_weight(basic_weight_fixture, "band_evolve", false, leithanien_bonus) == 1430);
    assert(season_primary_damage_bonuses("莱塔尼亚", 0).attack_basis_points == 3000);
    const auto kjerag_bonus = season_primary_damage_bonuses("谢拉格", 93);
    assert(kjerag_bonus.attack_basis_points == 0);
    assert(kjerag_bonus.outgoing_damage_basis_points == 2500);
    assert(season_primary_damage_bonuses("谢拉格", -1).outgoing_damage_basis_points == 0);
    assert(season_primary_damage_bonuses("谢拉格", 999).outgoing_damage_basis_points == 2500);
    assert(season_primary_damage_bonuses("卡西米尔", 20).attack_basis_points == 0);
    assert(season_primary_damage_bonuses("卡西米尔", 20, 3).attack_basis_points == 6000);
    assert(season_primary_damage_bonuses("卡西米尔", 20, 4).attack_basis_points == 7000);
    assert(season_primary_damage_bonuses("卡西米尔", 999, 8).attack_basis_points == 16'000);
    assert(season_primary_damage_bonuses("卡西米尔", 20, 9).attack_basis_points == 0);
    const auto victoria_bonus = season_victoria_damage_bonuses(129, 3, 1);
    assert(victoria_bonus.attack_basis_points == 0 && victoria_bonus.outgoing_damage_basis_points == 12'820);
    assert(season_basic_attack_weight(basic_weight_fixture, "", false, victoria_bonus) == 1141);
    const auto victoria_six = season_victoria_damage_bonuses(129, 6, 2);
    assert(victoria_six.attack_basis_points == 8000 && victoria_six.outgoing_damage_basis_points == 12'820);
    assert(season_victoria_damage_bonuses(129, 5, 2).attack_basis_points == 0);
    assert(season_victoria_damage_bonuses(129, 6, 0).outgoing_damage_basis_points == 0);
    assert(season_victoria_damage_bonuses(129, 2, 1).outgoing_damage_basis_points == 0);
    assert(season_victoria_damage_bonuses(-1, 3, 1).outgoing_damage_basis_points == 0);
    assert(season_basic_attack_weight(basic_weight_fixture, "band_evolve", true, kjerag_bonus) == 625);
    basic_weight_fixture.attack = 400;
    assert(season_basic_attack_weight(basic_weight_fixture, "band_weakness", true, kjerag_bonus) == 336);
    basic_weight_fixture.attack_interval = 0;
    assert(season_basic_attack_weight(basic_weight_fixture, "band_weakness", true) == 0);
    // R14 m06: layer count is a health bonus, so a boss attacker must prefer
    // inherited attack over a larger count of off-chain growth victims.
    std::vector<EgirPlacementUnit> m06_boss_units;
    const std::vector<std::pair<std::string, BoardCell>> m06_boss_roster {
        { "乌尔比安", { 3, 4 } }, { "克莱门莎", { 6, 3 } }, { "哈洛德", { 5, 2 } },     { "夏栎", { 9, 4 } },
        { "安哲拉", { 6, 4 } },   { "幽灵鲨", { 4, 4 } },   { "归溟幽灵鲨", { 7, 4 } }, { "斯卡蒂", { 5, 4 } }
    };
    const auto m06_pacts = operator_pacts();
    for (const auto& [name, cell] : m06_boss_roster) {
        const auto stats = season_combat_stats(name, false);
        assert(stats);
        EgirPlacementUnit input;
        const auto& pacts = m06_pacts.at(name);
        const bool egir = std::find(pacts.begin(), pacts.end(), "阿戈尔") != pacts.end();
        const bool healer = name == "哈洛德";
        input.entity.id = input.entity.name = input.deployment.id = name;
        input.entity.cell = input.deployment.cell = cell;
        input.entity.facing = input.deployment.facing = 'E';
        input.entity.egir_member = egir;
        input.entity.intent = healer ? EgirIntent::ProtectedSupport : egir ? EgirIntent::Relay : EgirIntent::Material;
        input.entity.base_attack = stats->attack;
        input.entity.block_count = stats->block_count;
        const auto fact = std::find_if(OperatorCatalogue.begin(), OperatorCatalogue.end(), [&](const auto& item) {
            return item.name == name;
        });
        assert(fact != OperatorCatalogue.end());
        input.entity.tier = fact->tier;
        input.expendable_material = !egir && !healer;
        input.eligible_chain_head = egir && name != "归溟幽灵鲨";
        input.core_priority = name == "克莱门莎" ? 100 : name == "乌尔比安" ? 90 : 1;
        auto& unit = input.deployment;
        unit.healer = healer;
        unit.frontline = egir && name != "安哲拉";
        unit.damage_output = !healer;
        unit.range_known = true;
        unit.block_count = stats->block_count;
        unit.local_range.assign(stats->basic_range.begin(), stats->basic_range.end());
        if (name == "克莱门莎") {
            const auto skill = conditional_skill_attack_window(name, false, 120);
            unit.local_range.insert(unit.local_range.end(), skill.attack_range.begin(), skill.attack_range.end());
        }
        for (int row = 0; row <= 4; ++row) {
            for (int col = 0; col <= 10; ++col) {
                if (terrain_allows_deployment("m06", { col, row }, unit.frontline, true)) {
                    unit.placement_cells.emplace_back(col, row);
                }
            }
        }
        m06_boss_units.push_back(input);
    }
    EgirFormationContext m06_boss_request;
    m06_boss_request.pact_active = true;
    m06_boss_request.stationary_boss = true;
    m06_boss_request.home = { 2, 4 };
    m06_boss_request.boss_cells = { { 10, 3 } };
    m06_boss_request.lanes = terrain_layout_model("m06", true)->lanes;
    m06_boss_request.defended_chain_prefix = { "克莱门莎", "归溟幽灵鲨", "斯卡蒂", "安哲拉", "乌尔比安", "幽灵鲨" };
    const auto m06_boss_plan = plan_egir_formation(m06_boss_units, m06_boss_request);
    std::cerr << "M06 boss plan found=" << m06_boss_plan.found << " core=" << m06_boss_plan.core
              << " evaluations=" << m06_boss_plan.evaluations << " reason=" << m06_boss_plan.reason << '\n';
    assert(
        m06_boss_plan.found && m06_boss_plan.core == "克莱门莎" && !m06_boss_plan.attacking_core_separate_from_chain);
    const auto m06_attack = std::find_if(
        m06_boss_plan.conditional_consumption.sources.begin(),
        m06_boss_plan.conditional_consumption.sources.end(),
        [](const auto& source) { return source.source == "克莱门莎"; });
    assert(m06_attack != m06_boss_plan.conditional_consumption.sources.end() && m06_attack->inherited_base_attack);
    assert(
        *m06_attack->inherited_base_attack >=
        season_combat_stats("乌尔比安", false)->attack + season_combat_stats("斯卡蒂", false)->attack);
    // A moving boss can start outside everyone's range and enter the
    // field later along a known route. Keep the chain aimed at that route.
    auto moving_egir_boss = m06_boss_request;
    moving_egir_boss.stationary_boss = false;
    moving_egir_boss.boss_cells = { { 0, 0 } };
    moving_egir_boss.boss_movement_waypoints = { { 10, 3 }, { 9, 3 } };
    const auto moving_egir_plan = plan_egir_formation(m06_boss_units, moving_egir_boss);
    std::cerr << "Moving M06 boss plan found=" << moving_egir_plan.found << " core=" << moving_egir_plan.core
              << " evaluations=" << moving_egir_plan.evaluations
              << " route coverage=" << moving_egir_plan.boss_core_movement_waypoints
              << " reason=" << moving_egir_plan.reason << '\n';
    assert(
        moving_egir_plan.found && moving_egir_plan.core == "克莱门莎" &&
        moving_egir_plan.boss_core_movement_waypoints > 0);
    moving_egir_boss.boss_cells_are_alternatives = true;
    assert(!plan_egir_formation(m06_boss_units, moving_egir_boss).found);
    // A mirrored boss board needs a west-facing output and food chain.
    // This is a logical planner test, not camera registration or coop proof.
    auto mirrored_m06_units = m06_boss_units;
    const auto mirror_facing = [](char facing) {
        return facing == 'E' ? 'W' : facing == 'W' ? 'E' : facing;
    };
    for (auto& unit : mirrored_m06_units) {
        unit.entity.cell.first = 10 - unit.entity.cell.first;
        unit.deployment.cell = unit.entity.cell;
        unit.entity.facing = mirror_facing(unit.entity.facing);
        unit.deployment.facing = mirror_facing(unit.deployment.facing);
        for (auto& cell : unit.deployment.placement_cells) {
            cell.first = 10 - cell.first;
        }
    }
    auto mirrored_m06_request = m06_boss_request;
    mirrored_m06_request.home.first = 10 - mirrored_m06_request.home.first;
    for (auto& lane : mirrored_m06_request.lanes) {
        for (auto& cell : lane.path) {
            cell.first = 10 - cell.first;
        }
    }
    for (auto& cell : mirrored_m06_request.boss_cells) {
        cell.first = 10 - cell.first;
    }
    const auto mirrored_m06_plan = plan_egir_formation(mirrored_m06_units, mirrored_m06_request);
    assert(
        mirrored_m06_plan.found && mirrored_m06_plan.core == "克莱门莎" &&
        !mirrored_m06_plan.attacking_core_separate_from_chain);
    const auto mirrored_core =
        std::find_if(mirrored_m06_plan.units.begin(), mirrored_m06_plan.units.end(), [](const auto& unit) {
            return unit.id == "克莱门莎";
        });
    assert(mirrored_core != mirrored_m06_plan.units.end() && mirrored_core->facing == 'W');
    auto vertical_egir = egir_placement;
    vertical_egir.pop_back(); // The four physical chain members only.
    for (size_t i = 0; i < vertical_egir.size(); ++i) {
        auto& unit = vertical_egir[i];
        unit.entity.cell = unit.deployment.cell = { 5, 1 + static_cast<int>(i) };
        unit.entity.facing = unit.deployment.facing = 'N';
        unit.deployment.placement_cells.clear();
        for (int row = 0; row < 5; ++row) {
            unit.deployment.placement_cells.emplace_back(5, row);
        }
    }
    vertical_egir.front().required_cell = BoardCell(5, 3);
    auto vertical_request = egir_request;
    vertical_request.stationary_boss = true;
    vertical_request.boss_cells = { { 5, 2 } };
    const auto north_chain = plan_egir_formation(vertical_egir, vertical_request);
    assert(north_chain.found && north_chain.core == "Ghost" && north_chain.units.front().facing == 'N');
    assert(north_chain.chain.size() == 4 && !north_chain.attacking_core_separate_from_chain);
    for (auto& unit : vertical_egir) {
        unit.entity.cell.second = 4 - unit.entity.cell.second;
        unit.deployment.cell = unit.entity.cell;
        unit.entity.facing = unit.deployment.facing = 'S';
    }
    vertical_egir.front().required_cell = BoardCell(5, 1);
    const auto south_chain = plan_egir_formation(vertical_egir, vertical_request);
    assert(south_chain.found && south_chain.core == "Ghost" && south_chain.units.front().facing == 'S');
    assert(south_chain.chain.size() == 4 && !south_chain.attacking_core_separate_from_chain);
    // Both directions overlap the observed attackable area, but the west
    // chain inherits three donors. Finding an east candidate first must not
    // prevent comparison with the stronger cardinal alternative.
    auto two_direction_egir = egir_placement;
    two_direction_egir.pop_back();
    for (size_t i = 0; i < two_direction_egir.size(); ++i) {
        auto& unit = two_direction_egir[i];
        unit.entity.cell = unit.deployment.cell = { i == 0 ? 6 : 2 + static_cast<int>(i), 3 };
        unit.entity.facing = unit.deployment.facing = 'E';
        unit.deployment.placement_cells.clear();
        for (int col = 3; col <= 7; ++col) {
            unit.deployment.placement_cells.emplace_back(col, 3);
        }
    }
    two_direction_egir.front().required_cell = BoardCell(6, 3);
    auto two_direction_request = vertical_request;
    two_direction_request.boss_cells = { { 6, 3 } };
    const auto stronger_west = plan_egir_formation(two_direction_egir, two_direction_request);
    assert(stronger_west.found && stronger_west.core == "Ghost" && stronger_west.units.front().facing == 'W');
    assert(stronger_west.chain.size() == 4 && !stronger_west.attacking_core_separate_from_chain);
    assert(season_default_skill("乌尔比安", false)->self_movement);
    assert(!default_skill_holds_position("乌尔比安", false));
    assert(!default_skill_holds_position("乌尔比安", true));
    assert(default_skill_holds_position("幽灵鲨", false));
    assert(!default_skill_holds_position("unidentified", false));
    auto relocating_head = egir_placement;
    relocating_head.front().deployment.holds_position = false;
    assert(!plan_egir_core_chain(relocating_head, egir_request, "Ghost").found);
    const auto stationary_fallback = plan_egir_formation(relocating_head, egir_request);
    assert(stationary_fallback.found && stationary_fallback.core != "Ghost");
    assert(SeasonDefaultSkills.size() == 286);
    assert(advertised_boss_family({ { "假想敌：管", .99, 1000, 370 } }) == "假想敌：管");
    assert(!advertised_boss_family({ { "管", .99, 1000, 370 } }));
    assert(!advertised_boss_family({ { "假想敌：管", .89, 1000, 370 } }));
    assert(!advertised_boss_family({ { "假想敌：管", .99, 100, 370 } }));
    assert(!advertised_boss_family({ { "假想敌：管", .99, 1000, 370 }, { "假想敌：铳", .99, 1000, 400 } }));
    // N12 R14 enemy details show a normal leader and explanatory hidden-core text.
    const std::vector<TextObservation> fin_preview { { "休息一下", .99, 631, 25 },
                                                     { "领袖", .98, 800, 85 },
                                                     { "假想敌：鳍", .99, 862, 122 },
                                                     { "隐秘核心", .99, 874, 277 } };
    assert(enemy_preview_boss_family(fin_preview) == "假想敌：鳍");
    assert(!enemy_preview_round(fin_preview));
    auto numbered_preview = fin_preview;
    numbered_preview.push_back({ "回合", .99, 448, 25 });
    numbered_preview.push_back({ "14", .99, 489, 23 });
    const auto normal_preview_round = enemy_preview_round(numbered_preview);
    assert(normal_preview_round && normal_preview_round->number == 14 && !normal_preview_round->hidden);
    auto conflicting_preview = numbered_preview;
    conflicting_preview.push_back({ "11", .96, 506, 23 });
    assert(!enemy_preview_round(conflicting_preview));
    auto misplaced_preview = numbered_preview;
    misplaced_preview.back().x = 700;
    assert(!enemy_preview_round(misplaced_preview));
    auto hidden_preview = numbered_preview;
    hidden_preview.back().text = "??";
    assert(!enemy_preview_round(hidden_preview));
    hidden_preview.push_back({ "规程等级12", .95, 110, 25 });
    const auto hidden_preview_round = enemy_preview_round(hidden_preview);
    assert(hidden_preview_round && hidden_preview_round->number == HiddenCoreRound && hidden_preview_round->hidden);
    hidden_preview.push_back({ "15", .99, 489, 23 });
    assert(!enemy_preview_round(hidden_preview));
    numbered_preview.back().text = "15";
    const auto numbered_fifteenth = enemy_preview_round(numbered_preview);
    assert(numbered_fifteenth && numbered_fifteenth->number == HiddenCoreRound && !numbered_fifteenth->hidden);
    auto split_preview = fin_preview;
    split_preview[2].text = "假想敌";
    split_preview.push_back({ "：鳍", .99, 919, 124 });
    assert(enemy_preview_boss_family(split_preview) == "假想敌：鳍");
    auto ordinary_preview = fin_preview;
    ordinary_preview[1].text = "精英";
    assert(!enemy_preview_boss_family(ordinary_preview));
    auto boss_mentioned_in_description = fin_preview;
    boss_mentioned_in_description[2].y = 300;
    assert(!enemy_preview_boss_family(boss_mentioned_in_description));
    auto ambiguous_preview = fin_preview;
    ambiguous_preview.push_back({ "假想敌：管", .99, 970, 124 });
    assert(!enemy_preview_boss_family(ambiguous_preview));
    auto wrong_view = fin_preview;
    wrong_view[0].text = "作战结束";
    assert(!enemy_preview_boss_family(wrong_view));
    const auto pipe_boss = boss_objective("假想敌：管", { 2, 4 }, 14);
    assert(pipe_boss.known && pipe_boss.stationary_route && !pipe_boss.variant_known);
    assert((pipe_boss.possible_cells == std::vector<BoardCell> { { 9, 3 }, { 10, 3 } }));
    const auto normal_pipe = boss_objective("假想敌：管", { 2, 4 }, 14, false);
    assert(normal_pipe.variant_known && normal_pipe.maximum_declared_hp == 2'520'000);
    assert((normal_pipe.possible_cells == std::vector<BoardCell> { { 10, 3 } }));
    assert(!boss_objective("假想敌：鳍", { 2, 4 }, 14).stationary_route);
    assert(!boss_objective("Unknown", { 2, 4 }, 14).known);
    assert(current_hidden_boss_enemy("enemy_9021_acduml_2"));
    assert(!current_hidden_boss_enemy("enemy_9021_acduml"));
    assert(season_combat_stats("拜松", false)->block_count == 3);
    assert(season_combat_stats("幽灵鲨", false)->block_count == 2);
    assert(season_combat_stats("幽灵鲨", true)->block_count == 3);
    assert(season_combat_stats("“暴躁铁皮”", false)->equipment_slots == 4);
    assert(season_combat_stats("“暴躁铁皮”", true)->equipment_slots == 6);
    assert(
        season_location_type("“暴躁铁皮”", asst::battle::LocationType::Invalid) == asst::battle::LocationType::Melee);
    assert(season_location_type("蓝毒", asst::battle::LocationType::Ranged) == asst::battle::LocationType::Ranged);
    assert(season_combat_stats("真理", false)->level == 60);
    assert(season_combat_stats("真理", false)->max_hp == 991);
    const auto istina_basic_range = season_combat_stats("真理", false)->basic_range;
    assert(istina_basic_range.size() == 12);
    assert(
        std::find(istina_basic_range.begin(), istina_basic_range.end(), std::pair { -1, 1 }) !=
        istina_basic_range.end());
    assert(!season_combat_stats("Unknown operator", false));
    DeploymentUnit capacity_tank;
    capacity_tank.id = "Bison";
    capacity_tank.cell = { 2, 0 };
    capacity_tank.frontline = true;
    capacity_tank.block_count = season_combat_stats("拜松", false)->block_count;
    capacity_tank.placement_cells = { { 2, 0 }, { 2, 2 } };
    auto capacity_duelist = capacity_tank;
    capacity_duelist.id = "Jack";
    capacity_duelist.cell = { 2, 2 };
    capacity_duelist.block_count = 1;
    DeploymentUnit capacity_medic;
    capacity_medic.id = "Medic";
    capacity_medic.cell = { 0, 1 };
    capacity_medic.healer = capacity_medic.range_known = true;
    capacity_medic.local_range = { { 2, 1 }, { 2, -1 } };
    capacity_medic.movable = false;
    capacity_medic.placement_cells = { capacity_medic.cell };
    auto capacity_output = capacity_medic;
    capacity_output.id = "Output";
    capacity_output.cell = { 1, 1 };
    capacity_output.healer = false;
    capacity_output.damage_output = true;
    capacity_output.local_range = { { 2, 1 }, { 3, 1 }, { 2, -1 }, { 3, -1 } };
    capacity_output.placement_cells = { capacity_output.cell };
    const std::vector<DeploymentLane> capacity_lanes {
        { "upper", { { 4, 0 }, { 3, 0 }, { 2, 0 }, { 1, 0 }, { 0, 0 } }, 2, 2, 1 },
        { "lower", { { 4, 2 }, { 3, 2 }, { 2, 2 }, { 1, 2 }, { 0, 2 } }, 2, 2, 2 }
    };
    const std::vector<BoardCell> capacity_legal { { 2, 0 }, { 2, 2 }, { 0, 1 }, { 1, 1 } };
    const std::vector<DeploymentUnit> capacity_board { capacity_tank,
                                                       capacity_duelist,
                                                       capacity_medic,
                                                       capacity_output };
    const auto capacity_before = review_deployment(capacity_board, capacity_lanes, capacity_legal);
    assert(capacity_before.static_constraints_met && capacity_before.unique_route_block_capacity == 4);
    assert(capacity_before.balanced_block_capacity == 30);
    const auto capacity_plan = propose_deployment(capacity_board, capacity_lanes, capacity_legal, 1000);
    assert(capacity_plan.improved && capacity_plan.blocking_capacity_improvement == 30);
    assert((capacity_plan.units.front().cell == BoardCell { 2, 2 }));
    capacity_tank.cell = { 2, 1 };
    const std::vector<DeploymentLane> shared_capacity_lanes {
        { "upper", { { 4, 0 }, { 3, 0 }, { 2, 0 }, { 2, 1 }, { 1, 1 }, { 0, 1 } }, 2, 2, 1 },
        { "lower", { { 4, 2 }, { 3, 2 }, { 2, 2 }, { 2, 1 }, { 1, 1 }, { 0, 1 } }, 2, 2, 2 }
    };
    const auto shared_capacity = review_deployment({ capacity_tank }, shared_capacity_lanes, { { 2, 1 } });
    assert(shared_capacity.complete && shared_capacity.unique_route_block_capacity == 3);
    assert(shared_capacity.lanes[0].block_capacity == 3 && shared_capacity.lanes[1].block_capacity == 3);
    assert(shared_capacity.balanced_block_capacity == 60); // Three shared slots, never six.
    auto moving_tank = capacity_tank;
    moving_tank.holds_position = false;
    const auto vacated_capacity = review_deployment({ moving_tank }, shared_capacity_lanes, { { 2, 1 } });
    assert(vacated_capacity.complete && !vacated_capacity.static_constraints_met);
    assert(vacated_capacity.unique_route_block_capacity == 0 && vacated_capacity.balanced_block_capacity == 0);
    assert(moving_tank.block_count == capacity_tank.block_count); // Physical consumption value is preserved.

    const DeploymentUnit choke { .id = "Front",
                                 .cell = { 6, 0 },
                                 .block_count = 3,
                                 .frontline = true,
                                 .placement_cells = { { 6, 0 } },
                                 .movable = false };
    const BoardCell nearby_intercept { 4, 0 };
    const BoardCell distant_intercept { 2, 0 };
    const DeploymentUnit overflow_blocker { .id = "Reserve",
                                   .cell = distant_intercept,
                                   .block_count = 2,
                                   .frontline = true,
                                   .placement_cells = { distant_intercept, nearby_intercept } };
    const DeploymentUnit lane_medic { .id = "Lane medic",
                                      .cell = { 3, 1 },
                                      .healer = true,
                                      .range_known = true,
                                      .local_range = { { 1, 1 }, { 3, 1 } },
                                      .placement_cells = { { 3, 1 } },
                                      .movable = false };
    const DeploymentUnit lane_attacker { .id = "Lane attacker",
                                         .cell = { 4, 1 },
                                         .damage_output = true,
                                         .range_known = true,
                                         .local_range = { { 0, 1 }, { 2, 1 }, { 3, 1 }, { 4, 1 } },
                                         .placement_cells = { { 4, 1 } },
                                         .movable = false };
    const std::vector<DeploymentLane> overflow_lane {
        { "ground", { { 8, 0 }, { 7, 0 }, { 6, 0 }, { 5, 0 }, { 4, 0 }, { 3, 0 }, { 2, 0 }, { 1, 0 } }, 4 }
    };
    const std::vector<BoardCell> overflow_cells { choke.cell,
                                                  distant_intercept,
                                                  nearby_intercept,
                                                  lane_medic.cell,
                                                  lane_attacker.cell };
    const std::vector<DeploymentUnit> isolated_reserve { choke, overflow_blocker, lane_medic, lane_attacker };
    const auto initial_overflow = review_deployment(isolated_reserve, overflow_lane, overflow_cells);
    assert(initial_overflow.static_constraints_met && !initial_overflow.lanes.front().has_supported_reserve);
    const auto compact_plan =
        propose_deployment(isolated_reserve, overflow_lane, overflow_cells, 1000, {}, {}, {}, {}, 1, {}, true);
    assert(compact_plan.units[1].cell == nearby_intercept && compact_plan.supported_reserve_lanes_improvement == 1);
    assert(compact_plan.blocking_capacity_improvement == 0 && compact_plan.score_improvement == 0);
    const auto compact_sequence = sequence_deployment(isolated_reserve, compact_plan.units);
    assert(compact_sequence.steps.size() == 1 && deployment_change_worth_input(compact_plan, compact_sequence));

    // Keep a two-block gate fallback behind an established frontline after
    // a leak, even where advancing that backup would improve local support.
    assert(initial_overflow.lanes.front().has_gate_reserve);
    assert(!initial_overflow.lanes.front().has_single_block_gate_guard);
    const auto hold_gate = [&](const auto& units) {
        return propose_deployment(
            units,
            overflow_lane,
            overflow_cells,
            1000,
            {},
            {},
            {},
            {},
            2,
            {},
            true,
            {},
            {},
            true);
    };
    const auto fallback_held = hold_gate(isolated_reserve);
    assert(fallback_held.units[1].cell == distant_intercept && !fallback_held.gate_reserve_acquired);
    assert(!review_deployment(compact_plan.units, overflow_lane, overflow_cells).lanes.front().has_gate_reserve);
    const auto fallback_acquired = hold_gate(compact_plan.units);
    assert(fallback_acquired.units[1].cell == distant_intercept && fallback_acquired.gate_reserve_acquired);
    assert(deployment_change_worth_input(
        fallback_acquired,
        sequence_deployment(compact_plan.units, fallback_acquired.units)));

    auto weak_gate_reserve = compact_plan.units;
    weak_gate_reserve[1].block_count = 1;
    const auto weak_gate_review = review_deployment(weak_gate_reserve, overflow_lane, overflow_cells);
    assert(weak_gate_review.lanes.front().has_supported_reserve);
    assert(weak_gate_review.lanes.front().supported_reserve_block_capacity == 1);
    assert(
        review_deployment(compact_plan.units, overflow_lane, overflow_cells)
            .lanes.front()
            .supported_reserve_block_capacity == 2);
    // A verified one-block operator holds the final tile, leaving the
    // three-block operator at the first contact.
    auto gate_board = compact_plan.units;
    gate_board[1].block_count = 1;
    const auto favor_old_reserve_position = [&](const auto& candidate) {
        return candidate[1].cell == nearby_intercept ? 1200 : 0;
    };
    const auto gate_plan = propose_deployment(
        gate_board,
        overflow_lane,
        overflow_cells,
        1000,
        {},
        {},
        {},
        favor_old_reserve_position,
        1,
        {},
        true);
    assert(gate_plan.gate_guard_lanes_improvement == 1);
    assert(gate_plan.units[0].cell == choke.cell && gate_plan.units[1].cell == distant_intercept);
    const auto gate_sequence = sequence_deployment(gate_board, gate_plan.units);
    assert(gate_sequence.steps.size() == 1 && deployment_change_worth_input(gate_plan, gate_sequence));
    const auto guarded_gate_review = review_deployment(gate_plan.units, overflow_lane, overflow_cells);
    assert(guarded_gate_review.lanes.front().has_single_block_gate_guard);
    assert(guarded_gate_review.lanes.front().nominal_gate_guard_cell == distant_intercept);
    const auto unguarded_gate_review = review_deployment(gate_board, overflow_lane, overflow_cells);
    assert(replacement_first_gate_guard_value(unguarded_gate_review, guarded_gate_review) == 1500);
    assert(replacement_first_gate_guard_value(guarded_gate_review, guarded_gate_review) == 0);
    // A one-block replacement can take an occupied backup position, then
    // move to the empty exit approach with the original frontline intact.
    const auto projected_gate_value = [&](const auto& units, const auto& ground_cells) {
        return replacement_vacant_gate_guard_value(
            unguarded_gate_review,
            review_deployment(units, overflow_lane, overflow_cells),
            units,
            overflow_lane,
            overflow_cells,
            ground_cells);
    };
    assert(projected_gate_value(gate_board, overflow_cells) == 1500);
    assert(projected_gate_value(gate_board, std::vector<BoardCell> { nearby_intercept }) == 0);
    auto immovable_gate_candidate = gate_board;
    immovable_gate_candidate[1].movable = false;
    assert(projected_gate_value(immovable_gate_candidate, overflow_cells) == 0);
    assert(projected_gate_value(compact_plan.units, overflow_cells) == 0);
    auto weakened_gate_review = guarded_gate_review;
    --weakened_gate_review.balanced_block_capacity;
    assert(replacement_first_gate_guard_value(unguarded_gate_review, weakened_gate_review) == 0);
    auto only_gate_blocker = gate_plan.units;
    only_gate_blocker.erase(only_gate_blocker.begin());
    assert(
        !review_deployment(only_gate_blocker, overflow_lane, overflow_cells).lanes.front().has_single_block_gate_guard);
    auto mobile_gate_guard = gate_plan.units;
    mobile_gate_guard[1].holds_position = false;
    assert(
        !review_deployment(mobile_gate_guard, overflow_lane, overflow_cells).lanes.front().has_single_block_gate_guard);
    const auto gate_boss_plan =
        propose_deployment(gate_board, overflow_lane, overflow_cells, 1000, {}, { { 8, 0 } }, {}, {}, 1, {}, true);
    assert(gate_boss_plan.gate_guard_lanes_improvement == 0);
    assert(gate_boss_plan.units[1].cell == nearby_intercept);

    {
        const std::vector<DeploymentLane> lanes {
            { "ground", { { 8, 4 }, { 7, 4 }, { 6, 4 }, { 5, 4 }, { 4, 4 }, { 3, 4 }, { 2, 4 } } }
        };
        const std::vector<BoardCell> legal { { 3, 4 }, { 4, 4 }, { 6, 4 }, { 4, 3 } };
        const std::vector<DeploymentUnit> field {
            { .id = "frontline",
              .cell = { 4, 4 },
              .block_count = 3,
              .frontline = true,
              .placement_cells = { { 4, 4 }, { 6, 4 } } },
            { .id = "gate",
              .cell = { 3, 4 },
              .block_count = 1,
              .frontline = true,
              .placement_cells = { { 3, 4 } },
              .movable = false },
            { .id = "support", .cell = { 4, 3 }, .placement_cells = { { 4, 3 } }, .movable = false }
        };
        const auto staggered = propose_deployment(field, lanes, legal, 128, {}, {}, {}, {}, 1, {}, true, {}, {}, true);
        assert(staggered.input_complete && staggered.units[0].cell == BoardCell(6, 4));
        assert(staggered.units[1].cell == field[1].cell && staggered.ground_splash_backup_improvement == 1);
        assert(review_deployment(staggered.units, lanes, legal).lanes.front().has_single_block_gate_guard);
        assert(deployment_change_worth_input(staggered, sequence_deployment(field, staggered.units)));
    }

    // N12 m06: Lappland's chevron was obscured at the blue gate, but Fang
    // could take the tile while Lappland joined the established front.
    auto occupied_gate = gate_board;
    occupied_gate[1].id = "历阵锐枪芬";
    occupied_gate.push_back(
        { .id = "拉普兰德",
          .cell = distant_intercept,
          .block_count = 2,
          .frontline = true,
          .placement_cells = { distant_intercept, nearby_intercept },
          .facing_known = false });
    const auto swap_gate = [&](int inputs) {
        return propose_deployment(occupied_gate, overflow_lane, overflow_cells, 1000, {}, {}, {}, {}, inputs, {}, true);
    };
    const auto gate_swap = swap_gate(2);
    const auto gate_swap_inputs = sequence_deployment(occupied_gate, gate_swap.units);
    assert(gate_swap.gate_guard_lanes_improvement == 1);
    assert(gate_swap.units[0].cell == choke.cell && gate_swap.units[1].cell == distant_intercept);
    assert(gate_swap.units.back().cell == nearby_intercept && gate_swap.units.back().facing_known);
    assert(gate_swap_inputs.steps.size() == 2 && gate_swap_inputs.steps[0].kind == DeploymentStepKind::Swap);
    assert(gate_swap_inputs.steps[1].kind == DeploymentStepKind::Face);
    assert(deployment_change_worth_input(gate_swap, gate_swap_inputs));
    assert(swap_gate(1).gate_guard_lanes_improvement == 0);
    occupied_gate.back().movable = false;
    assert(swap_gate(2).gate_guard_lanes_improvement == 0);

    // Moving a medic off the gate and a blocker onto it needs both turns.
    // Either half of the swap would lose verified healing or flight coverage.
    {
        const BoardCell support_cell { 4, 1 };
        const std::vector<DeploymentUnit> field { choke,
                                                  { .id = "Gate guard",
                                                    .cell = support_cell,
                                                    .facing = 'N',
                                                    .block_count = 1,
                                                    .frontline = true,
                                                    .damage_output = true,
                                                    .range_known = true,
                                                    .local_range = { { 1, 0 } },
                                                    .placement_cells = { support_cell, distant_intercept },
                                                    .can_attack_air = true },
                                                  { .id = "Gate medic",
                                                    .cell = distant_intercept,
                                                    .healer = true,
                                                    .range_known = true,
                                                    .local_range = { { 4, 0 }, { -1, 2 } },
                                                    .placement_cells = { distant_intercept, support_cell } } };
        const std::vector<BoardCell> legal { choke.cell, support_cell, distant_intercept };
        const std::array<BoardCell, 4> flight { BoardCell { 5, 0 }, { 4, 0 }, { 3, 0 }, { 1, 0 } };
        const AirRoutes air_routes { flight };
        const auto propose_guard = [&](int inputs) {
            return propose_deployment(
                field,
                overflow_lane,
                legal,
                256,
                {},
                {},
                {},
                {},
                inputs,
                {},
                true,
                {},
                air_routes);
        };
        assert(review_air_routes(field, air_routes).uncovered_exits == 0);
        assert(!review_deployment(field, overflow_lane, legal).lanes.front().healers.empty());
        assert(propose_guard(1).gate_guard_lanes_improvement == 0);
        const auto proposal = propose_guard(2);
        assert(proposal.gate_guard_lanes_improvement == 1);
        assert(proposal.units[0].cell == choke.cell);
        assert(proposal.units[1].cell == distant_intercept && proposal.units[1].facing == 'E');
        assert(proposal.units[2].cell == support_cell && proposal.units[2].facing == 'S');
        assert(review_air_routes(proposal.units, air_routes).uncovered_exits == 0);
        assert(!review_deployment(proposal.units, overflow_lane, legal).lanes.front().healers.empty());
        const auto sequence = sequence_deployment(field, proposal.units);
        assert(deployment_input_steps_with_facing_repairs(sequence) == 2);
        assert(deployment_change_worth_input(proposal, sequence));
    }

    auto unsupported_reserve = compact_plan.units;
    unsupported_reserve[2].local_range = { { 3, 1 } };
    assert(!review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    assert(review_deployment(unsupported_reserve, overflow_lane, overflow_cells, lane_medic)
               .lanes.front()
               .has_supported_reserve);
    unsupported_reserve = compact_plan.units;
    unsupported_reserve[3].local_range = { { 2, 1 }, { 3, 1 }, { 4, 1 } };
    assert(!review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    unsupported_reserve = compact_plan.units;
    unsupported_reserve[1].holds_position = false;
    assert(!review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    unsupported_reserve = compact_plan.units;
    unsupported_reserve[3].holds_position = false;
    assert(!review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    unsupported_reserve[0].damage_output = true;
    unsupported_reserve[0].range_known = true;
    unsupported_reserve[0].local_range = { { 0, 0 }, { -2, 0 } };
    assert(!review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    unsupported_reserve[3].holds_position = true;
    assert(review_deployment(unsupported_reserve, overflow_lane, overflow_cells).lanes.front().has_supported_reserve);
    // The m10 N12 R12 board met static constraints with only one blocker
    // per ingress. Trial the already-owned elite Estelle as a shared reserve.
    const auto m10_round12 = terrain_layout_model("m10");
    assert(m10_round12 && m10_round12->lanes.size() == 2);
    verify_recorded_regular_wave_defence();
    verify_regulation_air_route_geometry();
    const auto season_unit = [](const std::string& name, BoardCell cell, char facing, PlacementRole role, bool elite) {
        const auto stats = season_combat_stats(name, elite);
        assert(stats);
        return DeploymentUnit { .id = name,
                                .cell = cell,
                                .facing = facing,
                                .block_count = stats->block_count,
                                .frontline = role == PlacementRole::Frontline,
                                .damage_output = role != PlacementRole::Healer,
                                .healer = role == PlacementRole::Healer,
                                .range_known = true,
                                .local_range = { stats->basic_range.begin(), stats->basic_range.end() } };
    };
    std::vector<DeploymentUnit> m10_formation {
        season_unit("伊桑", { 5, 3 }, 'N', PlacementRole::Ranged, false),
        season_unit("卡涅利安", { 3, 4 }, 'E', PlacementRole::Ranged, false),
        season_unit("地灵", { 5, 2 }, 'S', PlacementRole::Ranged, false),
        season_unit("森蚺", { 4, 2 }, 'E', PlacementRole::Frontline, false),
        season_unit("泡泡", { 6, 4 }, 'E', PlacementRole::Frontline, true),
        season_unit("瑰盐", { 4, 3 }, 'E', PlacementRole::Healer, false),
        season_unit("空弦", { 5, 4 }, 'N', PlacementRole::Ranged, false),
        season_unit("鸿雪", { 4, 4 }, 'E', PlacementRole::Ranged, false),
    };
    const auto m10_before = review_deployment(m10_formation, m10_round12->lanes, m10_round12->buildable);
    assert(
        m10_before.static_constraints_met && !m10_before.lanes[0].has_supported_reserve &&
        !m10_before.lanes[1].has_supported_reserve);
    auto estelle_reserve = season_unit("艾丝黛尔", { 5, 4 }, 'E', PlacementRole::Frontline, true);
    estelle_reserve.facing_known = false;
    estelle_reserve.range_known = false;
    estelle_reserve.damage_output = false;
    m10_formation[6] = std::move(estelle_reserve);
    const auto m10_after = review_deployment(m10_formation, m10_round12->lanes, m10_round12->buildable);
    assert(m10_after.complete && m10_after.lanes[1].blocker == "泡泡");
    assert(m10_after.lanes[1].has_supported_reserve && !m10_after.lanes[1].healers.empty());
    assert(m10_after.lanes[0].first_block_capacity == m10_before.lanes[0].first_block_capacity);
    const auto boss_without_overflow_priority = propose_deployment(
        isolated_reserve,
        overflow_lane,
        overflow_cells,
        1000,
        {},
        { { 8, 0 } },
        {},
        {},
        1,
        {},
        true);
    assert(boss_without_overflow_priority.supported_reserve_lanes_improvement == 0);
    // Boss placement can move the idle blocker out of the blue-gate area
    // without awarding points for an ordinary-wave reserve line.
    assert(boss_without_overflow_priority.units[1].cell == nearby_intercept);
    const std::vector<BoardCell> overflow_boss_cells { { 8, 0 } };
    assert(
        stationary_boss_attack_weight(boss_without_overflow_priority.units, overflow_boss_cells) >=
        stationary_boss_attack_weight(isolated_reserve, overflow_boss_cells));

    {
        const std::vector<BoardCell> cells { { 3, 0 }, { 2, 0 }, { 1, 0 }, { 2, 1 } };
        const std::vector<DeploymentLane> lane {
            { "junction", { { 4, 0 }, { 3, 0 }, { 2, 0 }, { 1, 0 }, { 0, 0 } }, 1, 1 }
        };
        DeploymentUnit weedy { .id = "温蒂", .cell = { 3, 0 }, .block_count = 2, .frontline = true };
        weedy.placement_cells = { { 3, 0 }, { 2, 0 } };
        auto saria = weedy;
        saria.id = "塞雷娅";
        saria.cell = { 2, 0 };
        saria.block_count = 3;
        DeploymentUnit medic { .id = "治疗", .cell = { 2, 1 }, .healer = true, .range_known = true };
        medic.local_range = { { 0, 1 }, { 1, 1 } };
        medic.placement_cells = { medic.cell };
        medic.movable = false;
        DeploymentUnit sniper { .id = "输出", .cell = { 1, 0 }, .damage_output = true, .range_known = true };
        sniper.local_range = { { 3, 0 } };
        sniper.placement_cells = { sniper.cell };
        sniper.movable = false;
        const std::vector<DeploymentUnit> start { weedy, saria, medic, sniper };
        assert(review_deployment(start, lane, cells).static_constraints_met);
        const auto junction_plan = propose_deployment(start, lane, cells, 200, {}, {}, {}, [](const auto& units) {
            return units[1].cell == BoardCell { 2, 0 } ? 1800 : 0;
        });
        assert(junction_plan.found && junction_plan.first_block_capacity_improvement == 1);
        assert(junction_plan.blocking_capacity_improvement == 0);
        assert(junction_plan.units[1].cell == weedy.cell);
        assert(deployment_change_worth_input(junction_plan, sequence_deployment(start, junction_plan.units)));
    }

    {
        const std::vector<BoardCell> cells { { 4, 0 }, { 3, 0 }, { 2, 0 }, { 1, 1 }, { 3, 1 } };
        const std::vector<DeploymentLane> lanes {
            { "approach", { { 5, 0 }, { 4, 0 }, { 3, 0 }, { 2, 0 }, { 1, 0 }, { 0, 0 } }, 1, 1 }
        };
        DeploymentUnit existing { .id = "野鬃", .cell = { 3, 0 }, .block_count = 1, .frontline = true };
        DeploymentUnit incoming {
            .id = "拜松",
            .cell = { 2, 0 },
            .block_count = 3,
            .frontline = true,
            .placement_cells = { { 2, 0 }, { 3, 0 }, { 4, 0 } },
        };
        const auto contact = propose_initial_deployment({ existing }, incoming, lanes, cells);
        assert(contact.input_complete && contact.improved && contact.first_block_capacity_improvement == 2);
        assert(contact.units.front().cell == existing.cell && contact.units.front().facing == existing.facing);
        assert((contact.units.back().cell == BoardCell { 4, 0 }));

        incoming.id = existing.id;
        const auto second_copy = propose_initial_deployment({ existing }, incoming, lanes, cells);
        assert(second_copy.input_complete && second_copy.improved);
        assert(second_copy.units.front().id == existing.id && second_copy.units.back().id != existing.id);
        assert(second_copy.units.back().cell == contact.units.back().cell);

        const DeploymentUnit damage {
            .id = "卡达",
            .cell = { 1, 1 },
            .damage_output = true,
            .range_known = true,
            .local_range = { { 1, 1 } },
            .placement_cells = { { 1, 1 }, { 3, 1 } },
            .basic_attack_weight = 300,
        };
        const auto covered = propose_initial_deployment(contact.units, damage, lanes, cells);
        assert(covered.input_complete && covered.improved && covered.weakest_lane_attack_weight_improvement > 0);
        assert(covered.units[0].cell == existing.cell && covered.units[1].cell == contact.units.back().cell);
        assert((covered.units.back().cell == BoardCell { 3, 1 }));

        // No blocker or healer is present on a caster-only opening board.
        auto lone_caster = damage;
        lone_caster.facing = 'W';
        const auto undefended = review_deployment({ lone_caster }, lanes, cells);
        assert(undefended.complete && !undefended.static_constraints_met);
        assert(undefended.lanes.front().blocker.empty() && undefended.weakest_lane_attack_weight == 0);
        const auto caster_opening = propose_initial_deployment({}, lone_caster, lanes, cells);
        assert(caster_opening.input_complete && caster_opening.improved);
        assert(caster_opening.weakest_lane_attack_weight_improvement > 0);
        const auto firing_approach = review_deployment(caster_opening.units, lanes, cells);
        assert(firing_approach.lanes.front().blocker.empty() && !firing_approach.static_constraints_met);
        assert(firing_approach.weakest_lane_attack_weight > 0);
        assert(firing_approach.lanes.front().damage_support == std::vector<std::string> { "卡达" });

        // N12 m03 R1 could only afford two copies of Indigo from the shop's attackers.
        const auto caster_map = terrain_layout_model("m03");
        const auto indigo_stats = season_combat_stats("深靛", false);
        assert(caster_map && indigo_stats);
        const auto caster_lanes = active_preparation_lanes(*caster_map, 1);
        const DeploymentUnit upper_indigo {
            .id = "深靛",
            .cell = { 6, 1 },
            .facing = 'S',
            .damage_output = true,
            .range_known = true,
            .local_range = { indigo_stats->basic_range.begin(), indigo_stats->basic_range.end() },
            .placement_cells = { { 6, 1 }, { 4, 4 } },
            .basic_attack_weight = season_basic_attack_weight(*indigo_stats, "band_fang", false),
        };
        const auto indigo_plan = propose_initial_deployment({}, upper_indigo, caster_lanes, caster_map->buildable);
        assert(indigo_plan.input_complete && indigo_plan.improved);
        assert((indigo_plan.units.back().cell == BoardCell { 4, 4 }) && indigo_plan.units.back().facing == 'E');
    }

    std::vector<EgirEntity> egir_chain {
        { "core", "Ghost", { 3, 4 }, 'E', true, 1, EgirIntent::Core, 100, 2, 10'000, 4500 },
        { "relay1", "Gladiia", { 4, 4 }, 'E', true, 2, EgirIntent::Relay, 200, 1, 6000, 4500 },
        { "relay2", "Skadi", { 5, 4 }, 'E', true, 3, EgirIntent::Relay, 300, 2, 6000, 4500 },
        { "material", "Donor", { 6, 4 }, 'W', false, 6, EgirIntent::Material, 400, 3, 6000, 4500 }
    };
    const auto egir_projection = project_egir_mark_closure(egir_chain, true);
    assert(egir_projection.complete && !egir_projection.current_season_semantics_verified);
    assert(egir_projection.distinct_egir_members == 3 && egir_projection.base_six_member_revive_limit == 0);
    assert(egir_projection.sources.front().source == "core");
    assert(egir_projection.sources.front().marked_targets.size() == 3);
    assert(egir_projection.sources.front().inherited_base_attack == 900);
    assert(egir_projection.sources.front().inherited_block_count == 6);
    assert(egir_projection.conditional_unique_target_layers == 11);
    assert(egir_projection.victims[0].marks == 1 && egir_projection.victims[0].defeated == false);
    assert(egir_projection.victims[1].marks == 2 && egir_projection.victims[1].defeated == true);
    assert(egir_projection.victims[2].marks == 3 && egir_projection.victims[2].defeated == true);
    egir_chain[2].damage_per_mark.reset();
    assert(!project_egir_mark_closure(egir_chain, true).victims[1].defeated.has_value());
    egir_chain[2].base_attack.reset();
    assert(!project_egir_mark_closure(egir_chain, true).sources.front().inherited_base_attack);
    egir_chain[1].facing = 0;
    assert(!project_egir_mark_closure(egir_chain, true).complete);
    assert(project_egir_mark_closure(egir_chain, false).conditional_unique_target_layers == 0);
    auto egir_cycle = std::vector<EgirEntity>(egir_chain.begin(), egir_chain.begin() + 2);
    egir_cycle[1].facing = 'W';
    const auto mutual_consumption = project_egir_mark_closure(egir_cycle, true);
    assert(mutual_consumption.complete && mutual_consumption.sources[0].marked_targets.size() == 1);
    assert(mutual_consumption.sources[1].marked_targets.empty());
    egir_cycle[1].name = egir_cycle[0].name;
    assert(project_egir_mark_closure(egir_cycle, true).distinct_egir_members == 1);
    egir_cycle[1].intent = EgirIntent::Core;
    assert(!project_egir_mark_closure(egir_cycle, true).problems.empty());
    auto six_egir_entities = egir_chain;
    six_egir_entities[1].facing = 'E';
    six_egir_entities.push_back({ "fifth", "Mizuki", { 7, 4 }, 'E', true, 4 });
    six_egir_entities.push_back({ "sixth", "Ulpianus", { 8, 4 }, 'E', true, 5 });
    six_egir_entities.push_back({ "seventh", "Clementia", { 9, 4 }, 'E', true, 6 });
    assert(project_egir_mark_closure(six_egir_entities, true).base_six_member_revive_limit == 3);
    const auto egir_bench_rule =
        project_egir_mark_closure(six_egir_entities, true, EgirSixMemberRule::ReplaceFromBench);
    assert(
        egir_bench_rule.base_six_member_revive_limit == 0 && egir_bench_rule.six_member_bench_replacement_limit == 3);
    auto harmony_egir = std::vector<EgirEntity>(six_egir_entities.begin(), six_egir_entities.begin() + 3);
    harmony_egir[2].name = "Harmony";
    harmony_egir[2].counts_for_literal_egir_milestone = false;
    const auto harmony_projection = project_egir_mark_closure(harmony_egir, true);
    assert(harmony_projection.distinct_egir_members == 2 && harmony_projection.sources.size() == 3);
    assert(equipment_added_pacts({ "阿戈尔重刃" }).empty());
    assert(equipment_added_pacts({ "变形同构体" }).empty());
    assert(equipment_added_pacts({ "阿戈尔重刃", "不屈弹射器" }).empty());
    assert((equipment_added_pacts({ "变形同构体", "阿戈尔重刃" }, true) == std::vector<std::string> { "阿戈尔" }));
    assert((equipment_added_pacts({ "进阶阿戈尔重刃", "变形同构体" }, true) == std::vector<std::string> { "阿戈尔" }));
    assert(equipment_added_pacts({ "变形同构体", "未知装备" }).empty());
    // Transferred Surtr retains both original pacts and becomes the third Egir.
    const auto transferred_surtr = evaluate_formation(
        { { "幽灵鲨", true, {}, false },
          { "安哲拉", true, {}, false },
          { "史尔特尔", true, equipment_added_pacts({ "变形同构体", "阿戈尔重刃" }, true), false } },
        operator_pacts(),
        pact_requirements(),
        { "阿戈尔", "突袭", "不屈" });
    assert(transferred_surtr.distinct_members.at("阿戈尔") == 3);
    assert(transferred_surtr.distinct_members.at("突袭") == 1);
    assert(transferred_surtr.distinct_members.at("不屈") == 1);
    assert(
        std::find(transferred_surtr.active_pacts.begin(), transferred_surtr.active_pacts.end(), "阿戈尔") !=
        transferred_surtr.active_pacts.end());
    const std::vector<TextObservation> settling_bench_title { { "至简", .821679, 13, 182 },
                                                              { "X", .919717, 63, 218 },
                                                              { "LV1", .931393, 93, 216 } };
    assert(bench_title_needs_settle(settling_bench_title, "至简"));
    // Random recruitment knows the catalogue, but has no expected bench title.
    assert(bench_title_needs_settle(settling_bench_title, {}, { "至简", "折桠" }));
    assert(!bench_title_needs_settle(settling_bench_title, {}, { "折桠" }));
    assert(!bench_title_needs_settle(settling_bench_title, "折桠", { "至简" }));
    // Actual D4 R4 held field title. The first read warrants resampling
    // the held panel but does not authorize a swap by itself.
    const std::vector<TextObservation> settling_held_bison { { "拜松", .881764, 13, 183 } };
    assert(!operator_panel_identity(settling_held_bison, { "拜松" }));
    assert(bench_title_needs_settle(settling_held_bison, "拜松"));
    assert(!bench_title_needs_settle(settling_held_bison, "深靛"));
    assert(!bench_title_needs_settle(settling_bench_title, "折桠"));
    assert(!bench_title_needs_settle({ { "至简", .821679, 13, 700 } }, "至简"));
    assert(!operator_panel_identity(settling_bench_title, { "至简" }));
    assert(operator_panel_identity({ { "至简", .938272, 13, 183 } }, { "至简" }) == "至简");
    const TextObservation full_bench_toast { "干员已满，无法继续调度干员", .98, 495, 490 };
    assert(bench_capacity_warning(full_bench_toast));
    assert(!bench_capacity_warning({ full_bench_toast.text, .98, 495, 654 }));
    assert(!bench_capacity_warning({ "装备区已达上限，无法完成购买", .98, 495, 490 }));
    const TextObservation full_equipment_toast { "装备已满，无法继续购买装备", .98, 506, 489 };
    assert(equipment_capacity_warning(full_equipment_toast));
    assert(!bench_capacity_warning(full_equipment_toast));
    const std::string overflow_message = "当前存在无法放置的单位，在休整期结束时将被清空";
    assert(bench_overflow_warning({ overflow_message, .99, 454, 491 }));
    assert(bench_overflow_warning({ overflow_message, .99, 453, 663 }));
    assert(bench_overflow_warning({ "当前存在无法放置的单位，", .999847, 453, 491 }));
    assert(!bench_overflow_warning({ "当前存在无法放置的单位，", .90, 453, 491 }));
    assert(!bench_overflow_warning({ "当前存在无法放置的单位，", .999847, 453, 570 }));
    assert(!bench_overflow_warning({ overflow_message, .80, 454, 491 }));
    assert(!bench_overflow_warning({ overflow_message, .99, 454, 570 }));
    assert(!bench_overflow_warning(full_bench_toast));
    assert(!bench_capacity_warning({ overflow_message, .99, 454, 491 }));
    assert(!equipment_capacity_warning(full_bench_toast));
    assert(!equipment_capacity_warning({ full_equipment_toast.text, .98, 506, 654 }));
    const TextObservation shared_purchase_toast { "整备区已达上限，无法完成购买", .999900, 532, 489 };
    assert(!bench_capacity_warning(shared_purchase_toast));
    assert(!equipment_capacity_warning(shared_purchase_toast));
    assert(selected_purchase_capacity_warning(shared_purchase_toast, true));
    assert(selected_purchase_capacity_warning(shared_purchase_toast, false));
    assert(selected_purchase_capacity_warning({ "装备区已达上限，无法完成购买", .98, 495, 490 }, true));
    assert(!selected_purchase_capacity_warning({ "干员已满，无法继续调度干员", .99, 532, 489 }, true));
    assert(!selected_purchase_capacity_warning({ shared_purchase_toast.text, .99, 532, 655 }, true));
    assert(!selected_purchase_capacity_warning(full_equipment_toast, false));
    assert(selected_purchase_unavailable({ { "无法购买", .97, 330, 655 } }, 4));
    assert(!selected_purchase_unavailable({ { "无法购买", .97, 330, 655 } }, 3));
    assert(!selected_purchase_unavailable({ { "无法购买", .97, 330, 655 }, { "确认购买", .98, 334, 655 } }, 4));
    assert(!selected_purchase_unavailable({ { "无法购买", .97, 330, 655 }, { "确认购买", .98, 645, 655 } }, 4));
    assert(!purchase_confirmation_control({}, 2));
    assert(purchase_confirmation_control({ { "确认购买", .99, 640, 655 } }, 2));
    assert(!purchase_confirmation_control({ { "确认购买", .99, 960, 655 } }, 2));
    assert(!purchase_confirmation_control({ { "确认购买", .50, 640, 655 } }, 2));
    assert(!purchase_confirmation_control({ { "确认购买", .99, 640, 655 }, { "确认购买", .99, 645, 658 } }, 2));
    // R4 live regression: the first free-card tap missed; the fallback only
    // selected the reward panel. Only its subsequently visible button can
    // confirm the reward and reconcile the consumed source copies.
    assert(!promotion_confirmation_control({ { "深巡", .99, 646, 664 } }, "深巡", 2));
    assert(!promotion_confirmation_control({ { "确认购买", .99, 649, 657 } }, "深巡", 2));
    assert(promotion_confirmation_control({ { "深巡", .99, 14, 182 }, { "确认购买", .99, 649, 657 } }, "深巡", 2));
    assert(!promotion_confirmation_control({ { "伺夜", .99, 14, 182 }, { "确认购买", .99, 649, 657 } }, "深巡", 2));
    assert(!promotion_confirmation_control({ { "深巡", .99, 14, 182 }, { "确认购买", .99, 970, 657 } }, "深巡", 2));
    // Archived D1 R13 OCR: the exact short title was below the global 0.90
    // threshold on consecutive reward-confirmation frames.
    const std::vector<TextObservation> dusk_confirmation { { "夕", .716468, 12, 180 },
                                                           { "攻击范围", .999975, 126, 296 },
                                                           { "确认购买", .99, 649, 657 } };
    assert(!promotion_confirmation_control(dusk_confirmation, "夕", 2));
    assert(promotion_short_title_confirmation(dusk_confirmation, "夕", 2));
    const std::vector<TextObservation> d3_dusk_confirmation { { "夕", .574863, 12, 180 },
                                                              { "攻击范围", .999954, 125, 293 },
                                                              { "确认购买", .999993, 810, 657 } };
    assert(promotion_short_title_confirmation(d3_dusk_confirmation, "夕", 1));
    assert(operator_title_contains_rank_artifact({ { "余M", .952801, 10, 181 } }, "余"));
    // The first two D5 bench reads merged Haruka with the rank icon. The
    // wider panel read before dismissal returned an exact, confident title.
    const std::vector<TextObservation> merged_haruka { { "遥M", .731340, 7, 178 }, { "LV 1", .833068, 94, 216 } };
    assert(operator_title_contains_rank_artifact(merged_haruka, "遥"));
    assert(!operator_panel_identity(merged_haruka, { "遥", "余" }));
    assert(single_operator_title_candidate(merged_haruka, { "遥", "余" }) == "遥");
    assert(!single_operator_title_candidate(merged_haruka, { "余" }));
    auto conflicting_haruka = merged_haruka;
    conflicting_haruka.push_back({ "余", .98, 12, 184 });
    assert(!single_operator_title_candidate(conflicting_haruka, { "遥", "余" }));
    assert(!single_operator_title_candidate({ { "遥M", .69, 7, 178 } }, { "遥" }));
    assert(!operator_title_contains_rank_artifact({ { "遥M", .69, 7, 178 } }, "遥"));
    assert(operator_panel_identity({ { "遥", .998723, 12, 182 } }, { "遥", "余" }) == "遥");
    // Same-frame OCR from the R6 held drag successfully read both parts of the name.
    const std::vector<TextObservation> held_harold { { "哈洛", .997717, 13, 184 }, { "德", .999087, 56, 186 } };
    assert(operator_panel_identity(held_harold, { "哈洛德" }) == "哈洛德");
    assert(!operator_panel_identity(held_harold, { "异客" }));
    assert(!operator_panel_identity({ held_harold.front() }, { "哈洛德" }));
    assert(!operator_title_contains_rank_artifact({ { "余烬", .99, 10, 181 } }, "余"));
    assert(!operator_title_contains_rank_artifact({ { "余M", .95, 12, 665 } }, "余"));
    assert(!operator_title_contains_rank_artifact({ { "余M", .95, 10, 181 }, { "黍", .98, 10, 187 } }, "余"));
    const std::vector<TextObservation> weak_dusk { { "夕", .749195, 12, 181 }, { "LV 1", .836404, 94, 216 } };
    const std::vector<TextObservation> settled_dusk { { "夕", .897747, 14, 182 }, { "LV", .999747, 94, 217 } };
    assert(!operator_panel_identity(weak_dusk, { "夕", "余" }));
    assert(!operator_panel_identity(settled_dusk, { "夕", "余" }));
    assert(single_operator_title_candidate(weak_dusk, { "夕", "余" }) == "夕");
    assert(single_operator_title_candidate(settled_dusk, { "夕", "余" }) == "夕");
    assert(!single_operator_title_candidate(weak_dusk, { "余" }));
    assert(!single_operator_title_candidate({ { "夕", .75, 12, 181 }, { "余", .89, 14, 182 } }, { "夕", "余" }));
    assert(single_operator_title_confidence(weak_dusk, "夕") == .749195);
    assert(single_operator_title_confidence(settled_dusk, "夕") == .897747);
    const auto dusk_title = single_operator_title_confidence(settled_dusk, "夕");
    const auto incomplete_dusk_title = single_operator_title_confidence(weak_dusk, "夕");
    assert(repeated_single_operator_title(dusk_title, dusk_title));
    assert(repeated_single_operator_title(incomplete_dusk_title, dusk_title));
    assert(!repeated_single_operator_title(incomplete_dusk_title, incomplete_dusk_title));
    assert(!repeated_single_operator_title(dusk_title, single_operator_title_confidence(settled_dusk, "余")));
    assert(!single_operator_title_confidence(weak_dusk, "余"));
    assert(!single_operator_title_confidence({ { "夕", .897, 14, 665 } }, "夕"));
    assert(!single_operator_title_confidence({ { "夕", .897, 14, 182 }, { "余", .98, 13, 182 } }, "夕"));

    assert(!promotion_short_title_confirmation(d3_dusk_confirmation, "夕", 2));

    assert(!promotion_short_title_confirmation(dusk_confirmation, "夕", 0));
    assert(!promotion_short_title_confirmation(dusk_confirmation, "令", 2));
    auto conflicting_dusk_confirmation = dusk_confirmation;
    conflicting_dusk_confirmation.emplace_back(TextObservation { "令", .86, 14, 182 });
    assert(!promotion_short_title_confirmation(conflicting_dusk_confirmation, "夕", 2));
    conflicting_dusk_confirmation = dusk_confirmation;
    conflicting_dusk_confirmation.erase(conflicting_dusk_confirmation.begin() + 1);
    assert(!promotion_short_title_confirmation(conflicting_dusk_confirmation, "夕", 2));
    const auto engagement_map = terrain_layout_model("m06");
    assert(engagement_map);
    const auto junction = engagement_junction(engagement_map->lanes);
    assert((junction == BoardCell { 7, 4 }));
    for (int opening_round : { 1, 2, 3 }) {
        const auto opening_lanes = active_preparation_lanes(*engagement_map, opening_round);
        assert(opening_lanes.size() == 1);
        assert((opening_lanes.front().path.front() == BoardCell { 10, 4 }));
        assert(
            std::find(opening_lanes.front().path.begin(), opening_lanes.front().path.end(), BoardCell { 7, 4 }) !=
            opening_lanes.front().path.end());
    }
    assert(active_preparation_lanes(*engagement_map, 4).size() == 2);
    assert(active_preparation_lanes(*engagement_map, 0).size() == 2);
    assert(engagement_map->lanes.size() == 2); // Future junction planning retains both routes.
    const std::vector<GridPlacementCell> engagement_cells { { 9, 4, 900, 440 },
                                                            { 7, 4, 740, 440 },
                                                            { 6, 3, 660, 370 },
                                                            { 8, 1, 820, 230 } };
    const auto front_preferences =
        engagement_placement_preferences(PlacementRole::Frontline, engagement_cells, engagement_map->lanes, {});
    const auto chosen_front = choose_role_placement(
        PlacementRole::Frontline,
        { { 900, 440 }, { 740, 440 } },
        {},
        {},
        nullptr,
        front_preferences);
    assert((chosen_front == std::pair { 740, 440 }));
    const std::vector<BoardCell> two_lane_range { { 1, -1 }, { 1, 0 }, { 1, 1 }, { 2, -1 }, { 2, 0 }, { 2, 1 } };
    const auto ranged_preferences = engagement_placement_preferences(
        PlacementRole::Ranged,
        engagement_cells,
        engagement_map->lanes,
        two_lane_range);
    char engagement_direction = '\0';
    const auto chosen_ranged = choose_role_placement(
        PlacementRole::Ranged,
        { { 660, 370 }, { 820, 230 } },
        {},
        two_lane_range,
        &engagement_direction,
        ranged_preferences,
        true);
    assert((chosen_ranged == std::pair { 660, 370 }));
    assert(engagement_direction == 'E');
    assert(
        engagement_position_value(PlacementRole::Ranged, { 6, 3 }, '\0', two_lane_range, engagement_map->lanes) == 0);
    DeploymentUnit merge_blocker;
    merge_blocker.id = "merge-blocker";
    merge_blocker.cell = { 9, 4 };
    merge_blocker.frontline = true;
    merge_blocker.block_count = 2;
    merge_blocker.placement_cells = { { 9, 4 }, { 7, 4 } };
    const auto merge_proposal = propose_deployment(
        { merge_blocker },
        engagement_map->lanes,
        engagement_map->buildable,
        100,
        [&](const std::vector<DeploymentUnit>& units) {
            return engagement_position_value(
                PlacementRole::Frontline,
                units.front().cell,
                units.front().facing,
                {},
                engagement_map->lanes);
        });
    assert(merge_proposal.input_complete && merge_proposal.improved);
    assert((merge_proposal.units.front().cell == BoardCell { 7, 4 }));
    assert(!engagement_junction({ engagement_map->lanes.front() }));
    assert(
        engagement_placement_preferences(PlacementRole::Ranged, engagement_cells, engagement_map->lanes, {}).empty());
    assert((bench_source_probe_order({ 700, 780, 860 }, 1279) == std::vector<std::size_t> { 2, 1, 0 }));
    assert((bench_source_probe_order({ 700, 780, 860 }, 780) == std::vector<std::size_t> { 1, 0, 2 }));
    assert((bench_source_probe_order({ 700, 780, 860 }) == std::vector<std::size_t> { 0, 1, 2 }));
    assert((bench_source_probe_order({ 842, 923 }, 0) == std::vector<std::size_t> { 0, 1 }));
    assert(bench_source_probe_order({}, 923).empty());
    const std::vector<int> n12_round_nine_bench { 358, 438, 519, 600, 681, 761, 842, 923 };
    const auto recent_inventory_probe = bench_source_probe_order(n12_round_nine_bench, 681);
    assert(recent_inventory_probe.front() == 4 && recent_inventory_probe.size() == n12_round_nine_bench.size());
    const OwnedOperator double_elite { 2, true, true, OperatorFormCounts { 0, 2 } };
    const OwnedOperator elite_with_spare_initial { 2, true, true, OperatorFormCounts { 1, 1 } };
    const OwnedOperator legacy_unknown_elite_copies { 2, true, true };
    assert(replacement_outgoing_identity_trackable({ 1, true, true }, 1));
    assert(replacement_outgoing_identity_trackable({ 2, false, true }, 2));
    assert(replacement_outgoing_identity_trackable(double_elite, 2));
    assert(!replacement_outgoing_identity_trackable(double_elite, 1));
    assert(!replacement_outgoing_identity_trackable(elite_with_spare_initial, 2));
    assert(!replacement_outgoing_identity_trackable(legacy_unknown_elite_copies, 2));
    assert(!replacement_outgoing_identity_trackable({ 2, false, true }, 1));
    assert(!replacement_outgoing_identity_trackable({ 1, true, false }, 0));
    assert(!replacement_outgoing_identity_trackable({}, 0));
    assert(elite_copy_available_for_replacement(double_elite, 1));
    assert(!elite_copy_available_for_replacement(double_elite, 0));
    assert(!elite_copy_available_for_replacement(double_elite, 2));
    assert(!elite_copy_available_for_replacement(elite_with_spare_initial, 1));
    assert(!elite_copy_available_for_replacement(legacy_unknown_elite_copies, 1));
    // A dollkeeper is a ground relay, not a guaranteed interceptor. Keep
    // Ghost guarding both routes while replacing an off-route ranged filler.
    std::vector<ReplacementMember> doll_relay_field {
        { "幽灵鲨", PlacementRole::Frontline, { "阿戈尔" }, 4000, 470, 438, true },
        { "斯卡蒂", PlacementRole::Frontline, { "阿戈尔" }, 4000, 555, 438, true },
        { "安哲拉", PlacementRole::Ranged, { "阿戈尔" }, 4000, 555, 368, true },
        { "空弦", PlacementRole::Ranged, { "精准" }, 100, 720, 438, true }
    };
    for (auto& member : doll_relay_field) {
        member.route_membership_registered = true;
    }
    doll_relay_field.front().terrain_routes = { "upper", "lower" };
    ReplacementMember doll_relay { "归溟幽灵鲨", PlacementRole::Frontline, { "阿戈尔" }, 2000 };
    assert(!choose_replacement("阿戈尔", doll_relay_field, { doll_relay }).found);
    doll_relay.reliable_blocker = false;
    const auto insert_doll_relay = choose_replacement("阿戈尔", doll_relay_field, { doll_relay });
    assert(insert_doll_relay.found && insert_doll_relay.outgoing == "空弦");
    assert(!replacement_blocks_ground(doll_relay));
    auto sole_blocker_field = doll_relay_field;
    for (std::size_t index = 1; index < sole_blocker_field.size(); ++index) {
        sole_blocker_field[index].replaceable = false;
    }
    sole_blocker_field.front().value = 0;
    assert(!choose_replacement("阿戈尔", sole_blocker_field, { doll_relay }).found);
    auto reciprocal_field = doll_relay_field;
    reciprocal_field.back().name = "夏栎";
    reciprocal_field.back().pacts = { "助力" };
    reciprocal_field.back().value = 0;
    auto reciprocal_doll = doll_relay;
    reciprocal_doll.value = 2500;
    const auto full_context_value = [](const auto& lineup) {
        auto recomputed = lineup;
        for (auto& unit : recomputed) {
            // Reproduce the live helper whose value was positive only in
            // the context where it was still benched, not after insertion.
            if (unit.name == "夏栎") {
                unit.value = 0;
            }
            else if (unit.name == "归溟幽灵鲨") {
                unit.value = 2500;
            }
        }
        return replacement_lineup_value(recomputed, "阿戈尔");
    };
    const auto forward_once =
        choose_replacement("阿戈尔", reciprocal_field, { reciprocal_doll }, {}, full_context_value);
    assert(forward_once.found && forward_once.outgoing == "夏栎");
    auto reciprocal_helper = reciprocal_field.back();
    reciprocal_helper.value = 4000;
    reciprocal_doll.x = reciprocal_helper.x;
    reciprocal_doll.y = reciprocal_helper.y;
    reciprocal_doll.replaceable = true;
    reciprocal_doll.route_membership_registered = true;
    reciprocal_field.back() = reciprocal_doll;
    assert(choose_replacement("阿戈尔", reciprocal_field, { reciprocal_helper }).found);
    assert(!choose_replacement("阿戈尔", reciprocal_field, { reciprocal_helper }, {}, full_context_value).found);
    auto first_relay_field = doll_relay_field;
    first_relay_field[0].egir_material_tier = 1;
    first_relay_field[1].egir_material_tier = 3;
    first_relay_field[2].egir_material_tier = 3;
    first_relay_field.back().value = 0;
    first_relay_field.back().terrain_routes = { "lower" };
    auto spare_skadi = first_relay_field[1];
    auto first_doll = doll_relay;
    first_doll.value = 480;
    first_doll.egir_material_tier = 4;
    const auto first_relay_choice = choose_replacement("阿戈尔", first_relay_field, { spare_skadi, first_doll });
    assert(first_relay_choice.found && first_relay_choice.incoming == "归溟幽灵鲨");
    assert(replacement_primary_members(first_relay_field, "阿戈尔") == 3);
    const auto collapsed_counter =
        observe_deployment_counter({ { "剩余可放置角色：4", .99, 1105, 460 }, { "3", .99, 1255, 380 } });
    assert(collapsed_counter.value == 4 && collapsed_counter.label_y == 460 && !collapsed_counter.contradictory);
    const auto split_counter = observe_deployment_counter(
        { { "剩余可放置角色：", .99, 1105, 460 }, { "4", .99, 1255, 460 }, { "3", .99, 1255, 380 } });
    assert(split_counter.value == 4 && split_counter.label_y == 460);
    assert(!observe_deployment_counter({ { "3", .99, 1255, 380 } }).value);
    assert(
        observe_deployment_counter({ { "剩余可放置角色：4", .99, 1105, 460 }, { "3", .99, 1255, 460 } }).contradictory);
    const std::vector<PactHudAnchor> layer_anchors { { "精准", 440, 129 }, { "伊比利亚", 520, 130 } };
    const auto hud_layers = observe_pact_layer_numbers(
        layer_anchors,
        { { "123", .99, 439, 105 }, { "500", .97, 522, 106 }, { "9", .99, 500, 20 } });
    assert(hud_layers.at("精准") == 123 && hud_layers.at("伊比利亚") == 500 && hud_layers.size() == 2);
    assert(observe_pact_layer_numbers(layer_anchors, { { "500", .80, 522, 106 } }).empty());
    assert(observe_pact_layer_numbers(layer_anchors, { { "5O0", .99, 522, 106 } }).empty());
    assert(observe_pact_layer_numbers(layer_anchors, { { "500", .99, 522, 130 } }).empty());
    assert(observe_pact_layer_numbers({}, { { "500", .99, 522, 106 } }).empty());
    assert(observe_pact_layer_numbers(layer_anchors, { { "500", .99, 522, 106 }, { "5", .99, 522, 106 } }).empty());
    assert(observe_pact_layer_numbers({ { "精准", 440, 129 }, { "精准", 520, 130 } }, { { "50", .99, 440, 106 } })
               .empty());
    assert(observe_pact_layer_numbers({ { "精准", 440, 129 }, { "迅捷", 475, 130 } }, { { "50", .99, 455, 106 } })
               .empty());
    // The round-11 expanded shop repeats Aegir and several secondary pacts.
    // Only genuine top-bar duplicates may invalidate the visible 56 layers.
    const auto expanded_shop_layers = observe_pact_layer_numbers(
        { { "阿戈尔", 380, 115 },
          { "灵巧", 460, 113 },
          { "聚合", 780, 111 },
          { "阿戈尔", 320, 623 },
          { "聚合", 480, 623 },
          { "精准", 640, 623 },
          { "不屈", 800, 640 } },
        { { "56", .999992, 380, 99 }, { "0", .99, 460, 99 }, { "3", .99, 380, 530 } });
    assert(
        expanded_shop_layers.size() == 2 && expanded_shop_layers.at("阿戈尔") == 56 &&
        expanded_shop_layers.at("灵巧") == 0);
    assert(observe_pact_layer_numbers({ { "阿戈尔", 380, 623 } }, { { "56", .99, 380, 99 } }).empty());
    // Live R11 rendered 51 while detector OCR confidently returned 5. A
    // disagreeing full-counter read must leave the layer unknown.
    assert(
        observe_pact_layer_numbers({ { "阿戈尔", 379, 115 } }, { { "5", .999960, 377, 100 }, { "51", .99, 379, 98 } })
            .empty());
    PreparationPolicy free_reward_policy;
    free_reward_policy.dynamic_decision_mode = true;
    free_reward_policy.primary_pact = "阿戈尔";
    free_reward_policy.bench_occupied = 10;
    const auto reward_pacts = operator_pacts();
    const auto primary_reward =
        rank_promotion_rewards(free_reward_policy, { "隐德来希", "Mon3tr", "克莱门莎" }, reward_pacts);
    assert(primary_reward.size() == 3 && primary_reward.front().name == "克莱门莎");
    free_reward_policy.owned["克莱门莎"] = { 1, true, true };
    const auto elite_duplicate_reward =
        rank_promotion_rewards(free_reward_policy, { "克莱门莎", "Mon3tr", "浊心斯卡蒂" }, reward_pacts);
    assert(elite_duplicate_reward.front().name == "浊心斯卡蒂");
    free_reward_policy.primary_pact = "炎";
    free_reward_policy.owned = { { "星极", { 1, false, true } } };
    const auto chain_reward = rank_promotion_rewards(free_reward_policy, { "角峰", "星极", "泡泡" }, reward_pacts);
    assert(chain_reward.front().name == "星极");
    const std::vector<ShopOffer> synthesis_hand { { "薇薇安娜", 0, 2 }, { "艾丽妮", 0, 1 }, { "贝洛内", 0, 0 } };
    assert(is_promotion_reward_hand(synthesis_hand));
    auto regular_hand = synthesis_hand;
    regular_hand[0].price = 4;
    assert(!is_promotion_reward_hand(regular_hand));
    regular_hand = synthesis_hand;
    regular_hand[0].right_slot = 1;
    assert(!is_promotion_reward_hand(regular_hand));
    regular_hand = synthesis_hand;
    regular_hand.push_back({ "奥尔佳", 3, 3 });
    assert(!is_promotion_reward_hand(regular_hand));
    assert(promotion_reward_starts_chain(free_reward_policy, "星极"));
    assert(!promotion_reward_starts_chain(free_reward_policy, "角峰"));
    PromotionConfirmationRetry reward_retry;
    assert(!reward_retry.observe(true));
    assert(!reward_retry.observe(false));
    assert(!reward_retry.observe(true));
    assert(reward_retry.observe(true));
    assert(reward_retry.used() && !reward_retry.observe(true));
    assert(ordinary_promotion_receipt_matches(13, 13, 4, 2, true));
    assert(ordinary_promotion_receipt_matches(13, 13, 2, 2, true));
    assert(!ordinary_promotion_receipt_matches(13, 13, 1, 2, true));
    assert(!ordinary_promotion_receipt_matches(13, 13, 4, -1, true));
    assert(!ordinary_promotion_receipt_matches(13, 13, std::nullopt, 2, true));
    assert(!ordinary_promotion_receipt_matches(14, 13, 4, 2, true));
    assert(!ordinary_promotion_receipt_matches(std::nullopt, 13, 4, 2, true));
    assert(!ordinary_promotion_receipt_matches(13, 13, 4, 2, false));
    assert(!reward_retry.observe(false));
    assert(!reward_retry.observe(true) && !reward_retry.observe(true));
    assert(promotion_reward_chain_observed(true, true, 3, { "角峰", "星极", "泡泡" }, { "伺夜", "忍冬", "空弦" }));
    assert(!promotion_reward_chain_observed(true, true, 3, { "角峰", "星极", "泡泡" }, { "泡泡", "星极", "角峰" }));
    assert(!promotion_reward_chain_observed(true, false, 3, { "角峰", "星极", "泡泡" }, { "伺夜", "忍冬", "空弦" }));
    assert(!promotion_reward_chain_observed(false, true, 3, { "角峰", "星极", "泡泡" }, { "伺夜", "忍冬", "空弦" }));
    assert(!promotion_reward_chain_observed(true, true, 1, { "角峰", "星极", "泡泡" }, { "伺夜", "忍冬", "空弦" }));
    free_reward_policy.owned.clear();
    free_reward_policy.early_board_scores = { { "褐果", 900 }, { "角峰", 500 }, { "泡泡", 500 } };
    assert(rank_promotion_rewards(free_reward_policy, { "角峰", "褐果", "泡泡" }, reward_pacts).front().name == "褐果");
    free_reward_policy.dynamic_decision_mode = false;
    assert(rank_promotion_rewards(free_reward_policy, { "角峰", "褐果", "泡泡" }, reward_pacts).front().name == "角峰");
    assert(rank_promotion_rewards(free_reward_policy, { "未知卡", "角峰", "角峰" }, reward_pacts).size() == 1);
    const auto beacon_pacts = operator_pacts();
    assert(beacon_reward_name_corroborated("锏", 6, { "卡西米尔", "谢拉格", "莱塔尼亚" }, beacon_pacts));
    assert(!beacon_reward_name_corroborated("锏", 5, { "卡西米尔", "谢拉格", "莱塔尼亚" }, beacon_pacts));
    assert(!beacon_reward_name_corroborated("锏", 6, { "卡西米尔" }, beacon_pacts));
    assert(!beacon_reward_name_corroborated("锏", 6, { "卡西米尔", "叙拉古" }, beacon_pacts));
    assert(!beacon_reward_name_corroborated("荒芜拉普兰德", 6, { "卡西米尔", "谢拉格", "莱塔尼亚" }, beacon_pacts));
    PreparationPolicy beacon;
    beacon.dynamic_decision_mode = true;
    beacon.primary_pact = "阿戈尔";
    beacon.owned = { { "塔露拉", { 1, false, false } },
                     { "克莱门莎", { 1, false, false } },
                     { "锏", { 2, false, false } } };
    const std::set<std::string> beacon_bench { "塔露拉", "克莱门莎", "锏" };
    assert(choose_beacon_recipient(beacon, beacon_bench, reward_pacts)->name == "塔露拉");
    assert(!choose_beacon_recipient(beacon, { "克莱门莎", "锏" }, reward_pacts));
    beacon.support_pacts = { "奥术" };
    assert(!choose_beacon_recipient(beacon, beacon_bench, reward_pacts));
    beacon.support_pacts.clear();
    beacon.owned.at("塔露拉").deployed = true;
    assert(!choose_beacon_recipient(beacon, beacon_bench, reward_pacts));
    // N12 m03 R8: the bench held an equipped Bison and a Far Sight recruit.
    // After the planned replacement, Meteor became an eligible recipient.
    PreparationPolicy fang_beacon;
    fang_beacon.dynamic_decision_mode = true;
    fang_beacon.selected_strategy_id = "band_fang";
    fang_beacon.primary_pact = "莱塔尼亚";
    fang_beacon.support_pacts = { "远见" };
    fang_beacon.owned = { { "拜松", { 1, false, false } },
                          { "渡桥", { 1, false, false } },
                          { "陨星", { 1, false, true } } };
    assert(!choose_beacon_recipient(fang_beacon, { "渡桥", "陨星" }, reward_pacts));
    fang_beacon.owned.at("渡桥").deployed = true;
    fang_beacon.owned.at("陨星").deployed = false;
    const auto new_beacon_recipient = choose_beacon_recipient(fang_beacon, { "渡桥", "陨星" }, reward_pacts);
    assert(new_beacon_recipient && new_beacon_recipient->name == "陨星");
    // N12 m03 R11: Viviana's level stayed unreadable; the same beacon
    // could exchange the verified initial Specter instead.
    PreparationPolicy ursus_beacon;
    ursus_beacon.dynamic_decision_mode = true;
    ursus_beacon.primary_pact = "乌萨斯";
    ursus_beacon.selected_strategy_id = "band_fang";
    ursus_beacon.round = 11;
    ursus_beacon.support_pacts = { "突袭" };
    ursus_beacon.disabled_pacts = {
        "谢拉格", "叙拉古", "莱塔尼亚", "炎", "维多利亚", "精准", "迅捷", "助力", "奇迹", "不屈",
    };
    ursus_beacon.owned = {
        { "乌啾", { 1, true, true } },    { "塞雷娅", { 1, false, false } },   { "幽灵鲨", { 1, false, false } },
        { "折桠", { 2, false, true } },   { "泡泡", { 2, false, true } },      { "烈夏", { 1, true, true } },
        { "瑕光", { 1, false, true } },   { "真理", { 1, true, true } },       { "艾丝黛尔", { 1, true, false } },
        { "蓝毒", { 1, false, true } },   { "薇薇安娜", { 1, false, false } }, { "褐果", { 1, false, false } },
        { "赫拉格", { 1, false, true } },
    };
    const std::set<std::string> ursus_beacon_bench { "薇薇安娜", "幽灵鲨" };
    const auto best_ursus_beacon = choose_beacon_recipient(ursus_beacon, ursus_beacon_bench, beacon_pacts);
    assert(best_ursus_beacon && best_ursus_beacon->name == "薇薇安娜");
    const auto alternate_ursus_beacon =
        choose_beacon_recipient(ursus_beacon, ursus_beacon_bench, beacon_pacts, "薇薇安娜");
    assert(alternate_ursus_beacon && alternate_ursus_beacon->name == "幽灵鲨");
    const auto only_ursus_beacon = choose_beacon_recipient(ursus_beacon, { "薇薇安娜" }, beacon_pacts, "薇薇安娜");
    assert(only_ursus_beacon && only_ursus_beacon->name == "薇薇安娜");
    assert(StrategyCatalogue.size() == 61);
    const auto wrapped_bounty_titles = observe_tactical_offers(
        { { "斯·悬赏", .99, 282, 296 },
          { "大鲍勃·悬赏", .99, 626, 287 },
          { "杰斯顿·威廉姆", .99, 282, 273 },
          { "碎骨·悬赏", .99, 966, 285 },
          { "为自身下场作战添加1个杰斯顿·威廉", .99, 182, 357 },
          { "姆斯，将其击倒者获得4资金", .99, 184, 382 } });
    assert(wrapped_bounty_titles[0].title == "杰斯顿·威廉姆斯·悬赏");
    assert(wrapped_bounty_titles[1].title == "大鲍勃·悬赏" && wrapped_bounty_titles[2].title == "碎骨·悬赏");
    assert(wrapped_bounty_titles[0].description.find("悬赏") == std::string::npos);
    for (const auto& identity : strategy_identities()) {
        const auto entry = std::find_if(StrategyCatalogue.begin(), StrategyCatalogue.end(), [&](const auto& fact) {
            return fact.id == identity.band_id;
        });
        assert(entry != StrategyCatalogue.end() && entry->name == identity.name && entry->leader == identity.leader);
        assert(strategy_unlock_rule(identity.band_id));
    }
    assert(StrategyUnlockCatalogue.size() == StrategyCatalogue.size());
    const auto protect_unlock = strategy_unlock_rule("band_protect");
    assert(protect_unlock && protect_unlock->kind == StrategyUnlockKind::JointWin && protect_unlock->count == 5);
    assert(
        !strategy_available_in_mode("band_protect", "independent") &&
        strategy_available_in_mode("band_protect", "joint"));
    assert(!strategy_available_in_mode("band_mech", "quick") && strategy_available_in_mode("band_mech", "independent"));
    const auto clementia_unlock = strategy_unlock_rule("band_clementia");
    assert(
        clementia_unlock && clementia_unlock->kind == StrategyUnlockKind::SettlementRoster &&
        clementia_unlock->count == 5 && clementia_unlock->prerequisite == "阿戈尔");
    const auto gain_unlock = strategy_unlock_rule("band_gain");
    assert(
        gain_unlock && gain_unlock->kind == StrategyUnlockKind::JointDifficultyWin &&
        gain_unlock->prerequisite == "绝境模拟");
    OpeningStrategyContext opening_context;
    opening_context.mode = "quick";
    assert(!assess_opening_strategy("band_mech", opening_context).eligible);
    opening_context.mode.clear();
    assert(assess_opening_strategy("band_takecare", opening_context).eligible);
    assert(!assess_opening_strategy("band_siracusa", opening_context).eligible);
    OpeningStrategyContext joint_partial_context;
    joint_partial_context.mode = "joint";
    joint_partial_context.disabled_pacts = { "精准", "坚守" };
    joint_partial_context.observed_available_pacts = { "维多利亚", "谢拉格" };
    assert(assess_opening_strategy("band_victoria", joint_partial_context).eligible);
    assert(assess_opening_strategy("band_harold", joint_partial_context).eligible);
    assert(!assess_opening_strategy("band_egir", joint_partial_context).eligible);
    joint_partial_context.disabled_pacts.push_back("维多利亚");
    assert(!assess_opening_strategy("band_victoria", joint_partial_context).eligible);
    opening_context.pact_availability_known = true;
    assert(assess_opening_strategy("band_siracusa", opening_context).eligible);
    opening_context.disabled_pacts = { "叙拉古", "不屈" };
    assert(!assess_opening_strategy("band_siracusa", opening_context).eligible);
    const auto no_redeploy_pact = assess_opening_strategy("band_qalaisa", opening_context);
    opening_context.disabled_pacts.clear();
    assert(assess_opening_strategy("band_qalaisa", opening_context).score > no_redeploy_pact.score);
    assert(!assess_opening_strategy("unknown-strategy", opening_context).known);
    const auto uncontested_siracusa = assess_opening_strategy("band_siracusa", opening_context);
    opening_context.occupied_strategy_ids = { "band_siracusa" };
    const auto contested_siracusa = assess_opening_strategy("band_siracusa", opening_context);
    assert(contested_siracusa.eligible && contested_siracusa.score == uncontested_siracusa.score - 200);
    const auto uncontested_yan = assess_opening_strategy("band_yan2", opening_context);
    opening_context.occupied_strategy_ids.push_back("band_yan");
    const auto contested_yan = assess_opening_strategy("band_yan2", opening_context);
    assert(contested_yan.eligible && contested_yan.score == uncontested_yan.score - 200);
    opening_context.occupied_strategy_ids.pop_back();
    const auto flexible_contested = assess_opening_strategy("band_damaztic", opening_context);
    opening_context.occupied_strategy_ids.clear();
    assert(flexible_contested.score == assess_opening_strategy("band_damaztic", opening_context).score);
    assert(
        assess_opening_strategy("band_weakness", opening_context).score >
        assess_opening_strategy("band_transfer", opening_context).score);
    assert(parse_shop_toggle("收起口") == true);
    assert(parse_shop_toggle("收起 □") == true);
    assert(parse_shop_toggle("展开^") == false);
    assert(!parse_shop_toggle("请选择奖励"));
    assert(!parse_shop_toggle("干员展开技能"));
    assert(observe_shop_toggle({ "展开口", .837645, 1153, 654 }) == false);
    assert(observe_shop_toggle({ "《展开", .934216, 1151, 661 }) == false);
    assert(observe_shop_toggle({ "收起 □", .83, 1153, 655 }) == true);
    assert(!observe_shop_toggle({ "展开口", .79, 1153, 654 }));
    assert(!observe_shop_toggle({ "展开口", .99, 900, 654 }));
    assert(!observe_shop_toggle({ "《展开", .99, 900, 661 }));
    assert(!observe_shop_toggle({ "展开口", .99, 1153, 500 }));
    assert(!observe_shop_toggle({ "请选择奖励", .99, 1153, 654 }));
    assert(observe_shop_freeze({ "解冻", .999827, 1044, 446 }) == true);
    assert(observe_shop_freeze({ "冻结", .999101, 1045, 446 }) == false);
    assert(observe_shop_freeze({ "已冻结", .99, 1045, 446 }) == true);
    assert(!observe_shop_freeze({ "冻结", .99, 600, 446 }));
    assert(!observe_shop_freeze({ "冻结", .80, 1045, 446 }));
    assert(sale_credit_from_panel({ { "+1", 0.99, 750, 310 } }, 730, 355) == 1);
    assert(sale_credit_from_panel({ { "+ 4", 0.99, 750, 310 } }, 730, 355) == 4);
    assert(!sale_credit_from_panel({ { "55", 0.99, 750, 310 } }, 730, 355));
    assert(!sale_credit_from_panel({ { "+1", 0.70, 750, 310 } }, 730, 355));
    assert(!sale_credit_from_panel({ { "+1", 0.99, 1200, 510 } }, 730, 355));
    assert(!sale_credit_from_panel({ { "+1", 0.99, 750, 310 }, { "+4", 0.99, 750, 290 } }, 730, 355));
    assert(!sale_credit_from_panel({ { "+0", 0.99, 750, 310 } }, 730, 355));
    PreparationPolicy full_bench;
    full_bench.primary_pact = "莱塔尼亚";
    full_bench.shop_level = 5;
    full_bench.bench_occupied = 10;
    full_bench.owned = { { "复奏", { 1, false, false } },   { "云迹", { 1, false, false } },
                         { "星源", { 1, false, false } },   { "杰克", { 2, false, true } },
                         { "地灵", { 1, true, false } },    { "吉星", { 1, false, false } },
                         { "波登可", { 1, false, false } }, { "伊桑", { 1, false, false } },
                         { "深巡", { 1, false, false } } };
    assert(choose_full_bench_sale(full_bench) == "深巡");
    // Regulation 7 round 14 had the free Ursus command ready with ten
    // physical bench bodies. A sale should come from a single off-field body.
    PreparationPolicy ursus_command_full;
    ursus_command_full.primary_pact = "乌萨斯";
    ursus_command_full.selected_strategy_id = "band_ursus";
    ursus_command_full.primary_locked_after_activation = true;
    ursus_command_full.derive_support_pacts = true;
    ursus_command_full.boss_preparation = true;
    ursus_command_full.shop_level = 5;
    ursus_command_full.bench_occupied = 10;
    ursus_command_full.deployed_population = 8;
    ursus_command_full.disabled_pacts = { "萨尔贡", "卡西米尔", "莱塔尼亚", "谢拉格", "伊比利亚",
                                          "助力",   "灵巧",     "奇迹",     "不屈",   "奥术" };
    ursus_command_full.owned = {
        { "W", { 1, false, false } },      { "乌啾", { 1, false, true } },    { "冻河", { 1, false, true } },
        { "奥尔佳", { 1, true, true } },   { "安哲拉", { 1, false, true } },  { "寒檀", { 1, false, false } },
        { "波登可", { 1, false, false } }, { "渡桥", { 2, false, false } },   { "烈夏", { 1, true, true } },
        { "真理", { 1, false, false } },   { "空弦", { 1, false, false } },   { "维伊", { 1, false, true } },
        { "褐果", { 1, false, true } },    { "赫德雷", { 1, false, false } }, { "赫拉格", { 1, false, true } },
        { "铸铁", { 1, false, false } },   { "陨星", { 1, false, false } }
    };
    assert(!choose_full_bench_sale(ursus_command_full));
    ursus_command_full.support_pacts = { "突袭", "远见" };
    ursus_command_full.derive_support_pacts = false;
    const auto ursus_command_sale = choose_full_bench_sale(ursus_command_full);
    assert(ursus_command_sale);
    assert(!ursus_command_full.owned.at(*ursus_command_sale).deployed);
    assert(ursus_command_sale == "陨星");
    assert(choose_full_bench_sale(ursus_command_full, { "陨星", "W" }) != "真理");
    assert(choose_full_bench_sale(ursus_command_full, { "陨星", "W" }) != "渡桥");
    assert(choose_full_bench_sale(ursus_command_full, { *ursus_command_sale }) != ursus_command_sale);

    PreparationPolicy victoria_full;
    victoria_full.primary_pact = "维多利亚";
    victoria_full.primary_locked_after_activation = true;
    victoria_full.dynamic_decision_mode = true;
    victoria_full.shop_level = 6;
    victoria_full.round = 12;
    victoria_full.bench_occupied = 10;
    victoria_full.deployed_population = 8;
    auto& victoria_roster = victoria_full.owned;
    victoria_roster = { { "哈洛德", { 2, false, true } },
                        { "慕斯", { 2, false, true } },
                        { "凯瑟琳", { 2, false, true } },
                        { "涤火杰西卡", { 2, false, true } },
                        { "灰喉", { 2, false, true } } };
    assert(add_purchased_operator(victoria_roster.at("哈洛德"), true));
    const std::map<std::string, int> victoria_field { { "哈洛德", 1 },
                                                      { "慕斯", 1 },
                                                      { "凯瑟琳", 1 },
                                                      { "涤火杰西卡", 1 },
                                                      { "灰喉", 2 } };
    const std::vector<ShopOffer> victoria_shop { { "哈洛德", 3, 4 },
                                                 { "灵知", 3, 3 },
                                                 { "慕斯", 2, 2 },
                                                 { "W", 3, 1 },
                                                 { "波登可", 3, 0 } };
    const auto overflow = choose_bench_capacity_trade(victoria_full, 13, victoria_shop, victoria_field, {});
    assert(overflow && overflow->spare_initial == "凯瑟琳");
    assert(overflow->purchase.name == "哈洛德" || overflow->purchase.name == "慕斯");
    const auto mixed_target =
        choose_bench_capacity_trade(victoria_full, 13, { victoria_shop.front() }, victoria_field, {});
    assert(mixed_target && mixed_target->purchase.name == "哈洛德");
    assert(!choose_bench_capacity_trade(victoria_full, 13, victoria_shop, {}, {}));
    assert(
        !choose_bench_capacity_trade(victoria_full, 13, { { "哈洛德", 3, 4 }, { "灵知", 3, 4 } }, victoria_field, {}));
    assert(!choose_bench_capacity_trade(victoria_full, 1, victoria_shop, victoria_field, {}));
    auto victoria_capacity = victoria_full;
    victoria_capacity.owned.emplace("深巡", OwnedOperator { 1, false, false });
    victoria_capacity.full_field_offer_improvements["水灯心"] = 900;
    const auto upgrade_trade =
        choose_bench_capacity_trade(victoria_capacity, 6, { { "水灯心", 3, 4 } }, victoria_field, {});
    assert(upgrade_trade && upgrade_trade->spare_initial == "深巡" && upgrade_trade->purchase.name == "水灯心");
    auto victoria_boss_capacity = victoria_capacity;
    victoria_boss_capacity.boss_preparation = true;
    assert(!choose_bench_capacity_trade(victoria_boss_capacity, 6, { { "水灯心", 3, 4 } }, victoria_field, {}));
    victoria_boss_capacity.boss_damage_replacement_offers.insert("水灯心");
    assert(choose_bench_capacity_trade(victoria_boss_capacity, 6, { { "水灯心", 3, 4 } }, victoria_field, {}));
    assert(!choose_bench_capacity_trade(victoria_capacity, 2, { { "水灯心", 3, 4 } }, victoria_field, {}));
    victoria_capacity.full_field_offer_improvements["水灯心"] = 0;
    assert(!choose_bench_capacity_trade(victoria_capacity, 11, { { "水灯心", 3, 4 } }, victoria_field, {}));

    // Regulation 4 round 14 had a full bench, with initial spares of
    // deployed 慕斯 and 渡桥. An already-owned upgrade needs no shop offer.
    auto boss_swap_full = victoria_full;
    boss_swap_full.boss_preparation = true;
    boss_swap_full.owned = {
        { "慕斯", { 2, false, true } },  { "渡桥", { 2, false, true } },           { "卡达", { 1, false, true } },
        { "酒神", { 1, false, false } }, { "Miss.Christine", { 1, true, false } },
    };
    const std::vector<std::string> protected_exchange { "酒神", "卡达" };
    const std::map<std::string, int> verified_bodies { { "慕斯", 1 }, { "渡桥", 1 }, { "卡达", 1 } };
    assert(!choose_full_bench_sale(boss_swap_full, protected_exchange));
    assert(choose_verified_bench_spare_sale(boss_swap_full, verified_bodies, protected_exchange) == "慕斯");
    assert(choose_verified_bench_spare_sale(boss_swap_full, verified_bodies, { "酒神", "慕斯" }) == "渡桥");
    assert(!choose_verified_bench_spare_sale(boss_swap_full, {}, protected_exchange));
    assert(!choose_verified_bench_spare_sale(boss_swap_full, verified_bodies, { "慕斯", "渡桥" }));
    boss_swap_full.owned.at("慕斯").copies = 1;
    assert(choose_verified_bench_spare_sale(boss_swap_full, verified_bodies, protected_exchange) == "渡桥");
    assert(!choose_verified_bench_spare_sale(boss_swap_full, { { "慕斯", 1 }, { "渡桥", 2 } }, protected_exchange));

    // N12 m09 R14: selling the only benched Lumen broke a material promotion.
    auto iberia_mimetic = boss_swap_full;
    iberia_mimetic.primary_pact = "伊比利亚";
    iberia_mimetic.owned = { { "流明", { 2, false, true } } };
    const std::map<std::string, int> lumen_on_field { { "流明", 1 } };
    assert(choose_verified_bench_spare_sale(iberia_mimetic, lumen_on_field, {}) == "流明");
    iberia_mimetic.mimetic_material_available = true;
    assert(!choose_verified_bench_spare_sale(iberia_mimetic, lumen_on_field, {}));

    auto victoria_support = victoria_full;
    victoria_support.derive_support_pacts = true;
    victoria_support.owned = { { "Miss.Christine", { 1, false, true } }, { "白铁", { 1, false, true } },
                               { "凯瑟琳", { 1, false, true } },         { "卡达", { 1, false, false } },
                               { "拉普兰德", { 1, false, true } },       { "奥斯塔", { 1, false, true } },
                               { "铃兰", { 1, false, true } },           { "贝洛内", { 1, false, true } } };
    const auto victoria_supports = planning_support_pacts(victoria_support, {}, operator_pacts());
    assert(victoria_supports == std::vector<std::string> { "奥术" });
    ReplacementMember christine, victoria_filler, arcane_bridge;
    christine.name = "Miss.Christine";
    christine.pacts = { "维多利亚", "奥术" };
    arcane_bridge.name = "卡达";
    arcane_bridge.pacts = { "奥术" };
    victoria_filler.name = "拉普兰德";
    victoria_filler.pacts = { "叙拉古" };
    assert(
        replacement_support_pact_value({ christine, arcane_bridge }, victoria_supports, {}) >
        replacement_support_pact_value({ christine, victoria_filler }, victoria_supports, {}));
    assert(
        replacement_support_pact_value({ christine, christine }, victoria_supports, {}) ==
        replacement_support_pact_value({ christine }, victoria_supports, {}));
    victoria_support.disabled_pacts = { "奥术" };
    assert(planning_support_pacts(victoria_support, {}, operator_pacts()).empty());
    PreparationPolicy sargon_support;
    sargon_support.primary_pact = "萨尔贡";
    sargon_support.shop_level = 5;
    sargon_support.deployed_population = 8;
    sargon_support.derive_support_pacts = true;
    sargon_support.owned = { { "异客", { 1, false, false } },
                             { "卡达", { 1, false, false } },
                             { "卡涅利安", { 1, false, false } },
                             { "陨星", { 1, false, false } } };
    assert(planning_support_pacts(sargon_support, {}, operator_pacts()).empty());
    const std::vector<ReplacementMember> supported_lineup { { "异客" }, { "卡涅利安" } };
    const auto projected_supports = replacement_lineup_policy(sargon_support, supported_lineup);
    assert(!projected_supports.support_pacts.empty());
    assert(projected_supports.owned.at("异客").deployed && !sargon_support.owned.at("异客").deployed);
    assert(replacement_lineup_policy(sargon_support, { { "褐果" } }).owned.at("褐果").copies == 1);
    sargon_support.owned.at("异客").deployed = true;
    sargon_support.owned.at("卡涅利安").deployed = true;
    const auto feasible_supports = planning_support_pacts(sargon_support, {}, operator_pacts());
    assert(
        feasible_supports.size() == 1 && (feasible_supports.front() == "奥术" || feasible_supports.front() == "迅捷"));
    assert(projected_supports.support_pacts == feasible_supports);
    assert(replacement_lineup_policy(sargon_support, {}).support_pacts.empty());
    sargon_support.support_pacts = { "突袭" };
    assert(replacement_lineup_policy(sargon_support, supported_lineup).support_pacts == sargon_support.support_pacts);

    assert(!choose_bench_capacity_trade(victoria_full, 13, victoria_shop, victoria_field, { "凯瑟琳", "涤火杰西卡" }));
    victoria_full.tactical_elite_purchase_pending = true;
    assert(!choose_bench_capacity_trade(victoria_full, 13, victoria_shop, victoria_field, {}));
    // A spare outside the established lineup does not become protected just
    // because its tier equals the current shop. Keep opening flexibility.
    PreparationPolicy spare_same_tier;
    spare_same_tier.primary_pact = "莱塔尼亚";
    spare_same_tier.shop_level = 3;
    spare_same_tier.bench_occupied = 10;
    spare_same_tier.owned = { { "深巡", { 1, false, false } } };
    assert(!choose_full_bench_sale(spare_same_tier));
    spare_same_tier.primary_locked_after_activation = true;
    assert(choose_full_bench_sale(spare_same_tier) == "深巡");
    spare_same_tier.bench_occupied = 9;
    assert(!choose_full_bench_sale(spare_same_tier));
    assert(choose_full_bench_sale(spare_same_tier, {}, 1) == "深巡");
    spare_same_tier.support_pacts = { "灵巧" };
    // Explicitly protected transaction identities always take precedence.
    assert(!choose_full_bench_sale(spare_same_tier, { "深巡" }, 1));
    assert(!choose_full_bench_sale(full_bench, { "深巡", "复奏" }));
    full_bench.bench_occupied = 9;
    assert(!choose_full_bench_sale(full_bench));
    full_bench.primary_locked_after_activation = true;
    assert(choose_full_bench_sale(full_bench, {}, 1) == "深巡");
    assert(!choose_full_bench_sale(full_bench, { "深巡" }, 1));
    full_bench.primary_locked_after_activation = false;
    assert(choose_full_bench_sale(full_bench, {}, 1) == "深巡");
    PreparationPolicy activation_funding;
    activation_funding.primary_pact = "阿戈尔";
    activation_funding.bench_occupied = 1;
    activation_funding.shop_level = 1;
    activation_funding.owned = { { "幽灵鲨", { 1, false, true } },
                                 { "深巡", { 1, false, true } },
                                 { "杰克", { 1, false, false } } };
    const auto activation_catalog = operator_pacts();
    const std::vector<ShopOffer> activation_shop { { "归溟幽灵鲨", 3, 0 } };
    const auto funding = choose_funding_purchase(activation_funding, 2, activation_shop, activation_catalog);
    assert(funding && funding->offer.name == "归溟幽灵鲨" && funding->deficit == 1);
    PreparationPolicy ursus_funding;
    ursus_funding.primary_pact = "乌萨斯";
    ursus_funding.primary_locked_after_activation = true;
    ursus_funding.dynamic_decision_mode = true;
    ursus_funding.round = 6;
    ursus_funding.shop_level = 3;
    ursus_funding.bench_occupied = 2;
    ursus_funding.deployed_population = 8;
    ursus_funding.owned = { { "烈夏", { 1, false, true } }, { "折桠", { 1, false, true } } };
    ursus_funding.full_field_offer_improvements = { { "乌啾", 1800 } };
    const std::vector<ShopOffer> ursus_shop { { "乌啾", 3, 3 }, { "奥斯塔", 3, 2 }, { "凯瑟琳", 3, 1 } };
    const auto ursus_purchase = choose_funding_purchase(ursus_funding, 1, ursus_shop, activation_catalog);
    assert(ursus_purchase && ursus_purchase->offer.name == "乌啾" && ursus_purchase->deficit == 2);
    assert(choose_preparation(ursus_funding, 3, ursus_shop, activation_catalog).name == "乌啾");
    ursus_funding.owned["乌啾"] = { 1, false, true };
    ursus_funding.full_field_offer_improvements["乌啾"] = 0;
    assert(!choose_funding_purchase(ursus_funding, 1, ursus_shop, activation_catalog));
    assert(!choose_funding_purchase(ursus_funding, 1, ursus_shop, activation_catalog, 1));
    const auto coin_pair = choose_funding_purchase(ursus_funding, 1, ursus_shop, activation_catalog, 2);
    assert(coin_pair && coin_pair->offer.name == "乌啾" && coin_pair->deficit == 2);
    assert(choose_preparation(ursus_funding, 3, ursus_shop, activation_catalog).name == "乌啾");
    // Regulation 4, round 6: a fielded Pramanix and a spare Matterhorn,
    // with only two coins left when Aurora appeared.
    PreparationPolicy kjerag_funding;
    kjerag_funding.primary_pact = "谢拉格";
    kjerag_funding.selected_strategy_id = "band_dance";
    kjerag_funding.primary_locked_after_activation = true;
    kjerag_funding.dynamic_decision_mode = true;
    kjerag_funding.allow_refresh = false;
    kjerag_funding.round = 6;
    kjerag_funding.shop_level = 3;
    kjerag_funding.growth_scenario_horizon_round = 14;
    kjerag_funding.deployed_population = 8;
    kjerag_funding.bench_occupied = 1;
    kjerag_funding.owned = { { "初雪", { 1, false, true } }, { "角峰", { 2, false, true } },
                             { "灰喉", { 1, false, true } }, { "哈洛德", { 1, false, true } },
                             { "夏栎", { 1, false, true } }, { "慕斯", { 1, false, true } },
                             { "伺夜", { 1, false, true } }, { "摆渡人", { 1, false, true } } };
    kjerag_funding.full_field_offer_improvements["极光"] = 1800;
    assert(!kjerag_freeze_pair_available(kjerag_funding, true));
    assert(kjerag_recruit_completes_freeze_pair(kjerag_funding, "极光", true));
    const auto freeze_purchase = choose_funding_purchase(kjerag_funding, 2, { { "极光", 3, 0 } }, operator_pacts());
    assert(freeze_purchase && freeze_purchase->offer.name == "极光" && freeze_purchase->deficit == 1);
    assert(!choose_full_bench_sale(kjerag_funding, {}, 1));
    const auto freeze_trade =
        choose_kjerag_freeze_funding_trade(kjerag_funding, 2, *freeze_purchase, { { "角峰", 1 } }, {});
    assert(freeze_trade && freeze_trade->spare_initial == "角峰");
    assert(!choose_kjerag_freeze_funding_trade(kjerag_funding, 2, *freeze_purchase, { { "角峰", 2 } }, {}));
    assert(!choose_kjerag_freeze_funding_trade(kjerag_funding, 2, *freeze_purchase, { { "角峰", 1 } }, { "角峰" }));
    auto saving_strategy = kjerag_funding;
    saving_strategy.selected_strategy_id = "band_cannot";
    assert(!choose_kjerag_freeze_funding_trade(saving_strategy, 2, *freeze_purchase, { { "角峰", 1 } }, {}));
    kjerag_funding.full_field_offer_improvements["极光"] = 0;
    assert(!choose_kjerag_freeze_funding_trade(kjerag_funding, 2, *freeze_purchase, { { "角峰", 1 } }, {}));
    kjerag_funding.kjerag_ice_carriers.insert("夏栎");
    assert(kjerag_freeze_pair_available(kjerag_funding, true));
    assert(!kjerag_recruit_completes_freeze_pair(kjerag_funding, "极光", true));
    // D7 R11. Moving a verified 不融冰 holder to the bench removes a
    // source even if other deployed operators still form a native pair.
    auto freeze_swap = kjerag_funding;
    freeze_swap.round = 11;
    freeze_swap.kjerag_ice_carriers.clear();
    freeze_swap.kjerag_ice_carriers.insert("耶拉");
    const std::vector<ReplacementMember> freeze_lineup { { "初雪" }, { "灵知" }, { "耶拉" } };
    const auto keep_ice = replacement_lineup_policy(freeze_swap, freeze_lineup);
    const auto replace_ice = replacement_lineup_policy(freeze_swap, { { "初雪" }, { "灵知" }, { "星源" } });
    assert(kjerag_replacement_freeze_value(keep_ice) == 2400);
    assert(kjerag_replacement_freeze_value(replace_ice) == 1800);
    assert(330 + kjerag_replacement_freeze_value(replace_ice) - kjerag_replacement_freeze_value(keep_ice) < 0);
    freeze_swap.round = 14;
    assert(kjerag_replacement_freeze_value(replacement_lineup_policy(freeze_swap, freeze_lineup)) == 0);
    kjerag_funding.owned["夏栎"].deployed = false;
    assert(kjerag_recruit_completes_freeze_pair(kjerag_funding, "极光", true));
    kjerag_funding.round = 14;
    assert(!kjerag_recruit_completes_freeze_pair(kjerag_funding, "极光", true));
    auto full_bench_funding = activation_funding;
    full_bench_funding.bench_occupied = 10;
    const auto funded_slot = choose_funding_purchase(full_bench_funding, 2, activation_shop, activation_catalog);
    assert(funded_slot && funded_slot->offer.name == "归溟幽灵鲨" && funded_slot->deficit == 1);
    {
        auto pair_policy = ursus_funding;
        pair_policy.round = 11;
        pair_policy.shop_level = 5;
        pair_policy.bench_occupied = 9;
        pair_policy.owned.emplace("摆渡人", OwnedOperator { 1, false, false });
        pair_policy.owned.emplace("承曦格雷伊", OwnedOperator { 1, false, false });
        const ShopOffer winter { "怒潮凛冬", 4, 1 };
        const auto pair_purchase = choose_funding_purchase(pair_policy, 2, { winter }, activation_catalog);
        assert(pair_purchase && pair_purchase->offer.name == winter.name && pair_purchase->deficit == 2);
        assert(unique_funding_quote({ winter }, winter));
        assert(!unique_funding_quote({ winter, { "冻河", 4, 1 } }, winter));
        assert(!unique_funding_quote({ { "怒潮凛冬", 4, 0 } }, winter));
        assert(!unique_funding_quote({ { "怒潮凛冬", 3, 1 } }, winter));
        assert(choose_full_bench_sale(pair_policy, {}, 2) == "摆渡人");
        assert(choose_full_bench_sale(pair_policy, { "摆渡人" }, 2) == "承曦格雷伊");
        assert(choose_full_bench_sale(pair_policy, {}, 1, "摆渡人") == "摆渡人");
        pair_policy.owned.at("摆渡人").deployed = true;
        assert(!choose_full_bench_sale(pair_policy, {}, 1, "摆渡人"));
    }
    assert(choose_full_bench_sale(activation_funding, {}, funding->deficit) == "杰克");
    auto coin_only_funding = activation_funding;
    coin_only_funding.bench_occupied = 0;
    coin_only_funding.owned.erase("杰克");
    assert(choose_funding_purchase(coin_only_funding, 2, activation_shop, activation_catalog)->deficit == 1);
    // R10 had two verified Catherine copies, including one on the Victoria field.
    PreparationPolicy catherine_funding;
    catherine_funding.dynamic_decision_mode = true;
    catherine_funding.primary_pact = "维多利亚";
    catherine_funding.primary_locked_after_activation = true;
    catherine_funding.shop_level = 5;
    catherine_funding.round = 10;
    catherine_funding.bench_occupied = 7;
    catherine_funding.deployed_population = 8;
    catherine_funding.owned = { { "凯瑟琳", { 2, false, true } } };
    catherine_funding.verified_field_copies = { { "凯瑟琳", 1 } };
    const std::vector<ShopOffer> catherine_shop { { "凯瑟琳", 3, 2 } };
    const auto catherine_promotion = choose_funding_purchase(catherine_funding, 2, catherine_shop, operator_pacts());
    assert(catherine_promotion && catherine_promotion->offer.name == "凯瑟琳" && catherine_promotion->deficit == 1);
    catherine_funding.verified_field_copies.clear();
    assert(!choose_funding_purchase(catherine_funding, 2, catherine_shop, operator_pacts()));
    assert(!choose_funding_purchase(activation_funding, 3, activation_shop, activation_catalog));
    assert(!choose_full_bench_sale(activation_funding, { "杰克" }, funding->deficit));
    activation_funding.owned["杰克"].copies = 2;
    assert(!choose_full_bench_sale(activation_funding, {}, funding->deficit));
    activation_funding.owned.erase("深巡");
    assert(!choose_funding_purchase(activation_funding, 2, activation_shop, activation_catalog));
    activation_funding.owned["深巡"] = { 1, false, true };
    activation_funding.disabled_pacts = { "阿戈尔" };
    assert(!choose_funding_purchase(activation_funding, 2, activation_shop, activation_catalog));
    full_bench.bench_occupied = 10;
    full_bench.owned["深巡"].copies = 2;
    assert(!choose_full_bench_sale(full_bench));
    full_bench.owned["深巡"] = { 1, false, true };
    assert(!choose_full_bench_sale(full_bench));
    full_bench.owned["深巡"] = { 1, false, false };
    full_bench.carries = { "深巡" };
    assert(!choose_full_bench_sale(full_bench));
    // The round-13 live run had a full bench while the Olga/Jack swap
    // awaited verification. Reserve that pair, not every unrelated unit:
    // selling Frostleaf must still permit spending the remaining 11 funds.
    PreparationPolicy pending_swap_bench;
    pending_swap_bench.primary_pact = "乌萨斯";
    pending_swap_bench.shop_level = 6;
    pending_swap_bench.bench_occupied = 10;
    pending_swap_bench.owned = { { "乌啾", { 2, false, true } },     { "伊桑", { 1, false, false } },
                                 { "伺夜", { 1, false, false } },    { "冻河", { 1, false, true } },
                                 { "奥尔佳", { 1, false, false } },  { "承曦格雷伊", { 1, false, false } },
                                 { "折桠", { 2, false, true } },     { "杰克", { 1, true, true } },
                                 { "溯光星源", { 1, false, true } }, { "烈夏", { 2, false, true } },
                                 { "真理", { 1, false, true } },     { "维伊", { 2, false, true } },
                                 { "霜叶", { 1, false, false } } };
    const auto unrelated_sale = choose_full_bench_sale(pending_swap_bench, { "奥尔佳", "杰克" });
    assert(unrelated_sale && *unrelated_sale != "奥尔佳" && *unrelated_sale != "杰克");
    assert(!pending_swap_bench.owned.at(*unrelated_sale).deployed);
    pending_swap_bench.released_transitions = { "霜叶", "奥尔佳", "杰克" };
    assert(choose_full_bench_sale(pending_swap_bench, { "奥尔佳", "杰克" }) == "霜叶");
    // D7 round 11 waited until several more swaps before selling Lappland
    // for Kazemaru. Only an identified, still expendable release changes
    // this reviewed one-coin shortfall.
    PreparationPolicy egir_release_funding;
    egir_release_funding.primary_pact = "阿戈尔";
    egir_release_funding.primary_locked_after_activation = true;
    egir_release_funding.support_pacts = { "不屈" };
    egir_release_funding.shop_level = 5;
    egir_release_funding.bench_occupied = 8;
    egir_release_funding.owned["拉普兰德"] = { 1, false, true };
    const ShopOffer kazemaru { "风丸", 3, 1 };
    assert(!can_fund_with_released_transition(egir_release_funding, 2, kazemaru, "拉普兰德"));
    egir_release_funding.owned.at("拉普兰德").deployed = false;
    assert(!can_fund_with_released_transition(egir_release_funding, 2, kazemaru, "拉普兰德"));
    egir_release_funding.released_transitions.insert("拉普兰德");
    assert(can_fund_with_released_transition(egir_release_funding, 2, kazemaru, "拉普兰德"));
    assert(!can_fund_with_released_transition(egir_release_funding, 1, kazemaru, "拉普兰德"));
    assert(!can_fund_with_released_transition(egir_release_funding, 3, kazemaru, "拉普兰德"));
    egir_release_funding.owned.at("拉普兰德").copies = 2;
    assert(!can_fund_with_released_transition(egir_release_funding, 2, kazemaru, "拉普兰德"));

    PreparationPolicy inactive_assist_sale;
    inactive_assist_sale.primary_pact = "卡西米尔";
    inactive_assist_sale.primary_locked_after_activation = true;
    inactive_assist_sale.support_pacts = { "助力" };
    inactive_assist_sale.derive_support_pacts = false;
    inactive_assist_sale.shop_level = 6;
    inactive_assist_sale.bench_occupied = 9;
    inactive_assist_sale.owned = { { "野鬃", { 1, false, true } }, { "罗比菈塔", { 1, false, false } } };
    inactive_assist_sale.released_transitions.insert("罗比菈塔");
    assert(!choose_full_bench_sale(inactive_assist_sale, {}, 1, "罗比菈塔"));
    inactive_assist_sale.boss_preparation = true;
    assert(choose_full_bench_sale(inactive_assist_sale, {}, 1, "罗比菈塔") == "罗比菈塔");
    assert(!choose_full_bench_sale(inactive_assist_sale, { "罗比菈塔" }, 1, "罗比菈塔"));
    inactive_assist_sale.owned.emplace("夏栎", OwnedOperator { 1, false, false });
    inactive_assist_sale.released_transitions.insert("夏栎");
    assert(!choose_full_bench_sale(inactive_assist_sale, {}, 1, "夏栎"));

    auto all_reserved = pending_swap_bench;
    all_reserved.owned = { { "奥尔佳", { 1, false, false } }, { "杰克", { 1, true, true } } };
    assert(!choose_full_bench_sale(all_reserved, { "奥尔佳", "杰克" }));
    // Live D4 round 12 had no transient slot to bring the Iberian carry
    // up from a full bench. Protect both proposed exchange identities.
    PreparationPolicy iberia_full_bench;
    iberia_full_bench.primary_pact = "伊比利亚";
    iberia_full_bench.primary_locked_after_activation = true;
    iberia_full_bench.support_pacts = { "精准", "远见" };
    iberia_full_bench.shop_level = 5;
    iberia_full_bench.bench_occupied = 10;
    iberia_full_bench.owned = { { "伺夜", { 1, false, true } },   { "塞雷娅", { 1, false, false } },
                                { "夏栎", { 2, false, true } },   { "引星棘刺", { 1, false, false } },
                                { "摆渡人", { 1, false, true } }, { "旅骨", { 2, false, true } },
                                { "海沫", { 1, false, false } },  { "深靛", { 1, true, true } },
                                { "渡桥", { 1, false, true } },   { "温蒂", { 1, false, false } },
                                { "瑰盐", { 2, false, true } },   { "空弦", { 2, false, false } },
                                { "蓝毒", { 1, true, true } },    { "陨星", { 1, false, false } } };
    assert(choose_full_bench_sale(iberia_full_bench, { "引星棘刺", "摆渡人" }) == "陨星");
    assert(!choose_full_bench_sale(iberia_full_bench, { "引星棘刺", "摆渡人", "陨星", "塞雷娅" }));
    assert(normalize_bounty_title("悬赏·特异Ⅰ") == normalize_bounty_title("悬赏·特异I"));
    assert(normalize_bounty_title("悬赏·特异Ⅰ") != normalize_bounty_title("悬赏·特异Ⅱ"));
    assert(resolve_difficulty(KeepDifficulty, 9, { 1, 9, 14 }) == 9);
    assert(resolve_difficulty(MaximumDifficulty, 9, { 1, 9, 14 }) == 14);
    assert(resolve_difficulty(20, 9, { 1, 9, 14 }) == 14);
    assert(resolve_difficulty(9, 14, { 1, 9, 14 }) == 9);
    assert(resolve_difficulty(MaximumDifficulty, 1, { 1, 2, 3 }, 4) == 3);
    assert(!resolve_difficulty(20, 1, { 1, 2, 3 }, 4));
    assert(!resolve_difficulty(0, 1, { 1 }));
    assert(!resolve_difficulty(MaximumDifficulty, 1, {}));
    DifficultyTargetStability difficulty_target;
    assert(!difficulty_target.observe(5, { 995, 72, 190, 35 }));
    assert(!difficulty_target.observe(5, { 995, 200, 190, 35 })); // Scrolling continues.
    assert(difficulty_target.observe(5, { 998, 202, 185, 34 }));  // OCR jitter in a settled row.
    assert(!difficulty_target.observe(6, { 998, 202, 185, 34 }));
    difficulty_target.clear();
    assert(!difficulty_target.observe(6, { 998, 202, 185, 34 }));
    const std::vector<BountyOffer> bounties { { "flying", 2, true }, { "ground", 2, false }, { "hard", 3, false } };
    assert(choose_bounty(bounties, false) == 1);
    assert(choose_bounty({ { "flying", 1, true }, { "ground", 2, false } }, true) == 0);
    assert(choose_bounty({ { "flying", 3, true }, { "flying-weak", 2, true } }, false) == 1);
    assert(choose_bounty({ { "unknown", 0, false }, { "ground", 2, false } }, false) == 1);
    assert(choose_bounty({}, false) == -1);
    assert(bounty_reward("将其击倒者获得3资金") == 3);
    assert(!bounty_reward("获得资金"));
    assert(!bounty_reward("获得3层数"));
    const std::vector<BountyOffer> named_bosses { { "“邪魔的利刃”悬赏", 0, false, 0, 3 },
                                                  { "“复仇者”·悬赏", 0, false, 1, 4 },
                                                  { "弑君者·悬赏", 0, false, 2, 1 } };
    assert(choose_bounty(named_bosses, false) == 2);
    // The suffix I disappears in the live OCR of the middle bounty.
    const std::array<std::pair<std::string, std::string>, 3> live_bounty_cards { {
        { "悬赏·特异II", "为自身接下来两场作战添加1只“独轮车玩具”，将其击倒者获得2资金" },
        { "悬赏·损伤", "为自身接下来两场作战添加1只底海滑动者，将其击倒者获得1资金" },
        { "悬赏·损伤II", "为自身接下来两场作战添加1只骇笑看客，将其击倒者获得2资金" },
    } };
    std::vector<BountyOffer> recovered_bounties;
    for (int slot = 0; slot < static_cast<int>(live_bounty_cards.size()); ++slot) {
        const auto& [title, description] = live_bounty_cards[slot];
        recovered_bounties.push_back(
            { title,
              bounty_difficulty_from_card(title, description),
              false,
              slot,
              bounty_reward(description).value_or(-1),
              description });
    }
    assert(recovered_bounties[1].difficulty == 1);
    assert(choose_bounty(recovered_bounties, false) == 1);
    assert(bounty_difficulty_from_card("弑君者·悬赏", live_bounty_cards[1].second) == 0);
    assert(bounty_difficulty_from_card("悬赏·损伤", "将其击倒者获得1资金") == 0);
    assert(bounty_difficulty_from_card("悬赏·损伤Ⅲ", live_bounty_cards[1].second) == 3);
    assert(reacquire_bench_source({ { 277, 450 }, { 357, 450 }, { 438, 450 } }, { 357, 450 }) == 1);
    // A new leftmost candidate shifts indices; the verified slot remains.
    assert(reacquire_bench_source({ { 196, 450 }, { 277, 450 }, { 359, 452 }, { 438, 450 } }, { 357, 450 }) == 2);
    assert(reacquire_bench_source({ { 357, 450 }, { 438, 450 } }, { 357, 450 }) == 0);
    assert(!reacquire_bench_source({ { 277, 450 }, { 438, 450 } }, { 357, 450 }));
    assert(!reacquire_bench_source({ { 357, 450 }, { 361, 450 } }, { 357, 450 }));
    assert(!reacquire_bench_source({}, { 357, 450 }));
    const std::vector<std::pair<int, int>> legal_placement { { 440, 280 }, { 600, 280 }, { 760, 280 },
                                                             { 440, 440 }, { 600, 440 }, { 760, 440 } };
    const auto frontline = choose_role_placement(PlacementRole::Frontline, legal_placement, {});
    assert((frontline == std::pair { 760, 280 }));
    const std::vector<PlacementMember> upper_blocker { { 760, 280, PlacementRole::Frontline } };
    const auto lower_blocker = choose_role_placement(PlacementRole::Frontline, legal_placement, upper_blocker);
    assert((lower_blocker == std::pair { 760, 440 }));
    const auto lower_with_melee_range =
        choose_role_placement(PlacementRole::Frontline, legal_placement, upper_blocker, { { 1, 0 } });
    assert((lower_with_melee_range == std::pair { 760, 440 }));
    const auto ranged_support = choose_role_placement(PlacementRole::Ranged, legal_placement, upper_blocker);
    assert(ranged_support && ranged_support->first < frontline->first && ranged_support->second == frontline->second);
    assert(!choose_role_placement(PlacementRole::Ranged, {}, {}));
    char facing = 'E';
    const auto short_support = choose_role_placement(
        PlacementRole::Ranged,
        { { 440, 280 }, { 680, 280 }, { 760, 350 } },
        upper_blocker,
        { { 1, 0 } },
        &facing);
    assert((short_support == std::pair { 680, 280 }) && facing == 'E');
    const auto side_healer =
        choose_role_placement(PlacementRole::Healer, { { 760, 350 } }, upper_blocker, { { 1, 0 } }, &facing);
    assert(side_healer && facing == 'N');
    // Perspective changes pixel spacing. The logical grid must still favor
    // a medic whose range reaches both lane blockers over three backliners.
    const std::vector<GridPlacementCell> grid_legal { { 5, 2, 540, 310 }, { 6, 4, 720, 450 } };
    const std::vector<GridPlacementMember> grid_friends { { 6, 1, PlacementRole::Frontline, "upper" },
                                                          { 6, 3, PlacementRole::Frontline, "lower" },
                                                          { 7, 4, PlacementRole::Ranged, "back-a" },
                                                          { 8, 4, PlacementRole::Ranged, "back-b" },
                                                          { 7, 3, PlacementRole::Ranged, "back-c" } };
    const std::vector<std::pair<int, int>> grid_medic_range { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 1, 1 }, { 1, -1 } };
    const auto registered_heal =
        range_placement_preferences(PlacementRole::Healer, grid_legal, grid_friends, grid_medic_range);
    const auto both_lanes = choose_role_placement(
        PlacementRole::Healer,
        { { 540, 310 }, { 720, 450 } },
        {},
        grid_medic_range,
        &facing,
        registered_heal,
        true);
    assert((both_lanes == std::pair { 540, 310 }) && facing == 'E');
    const auto berry = season_combat_stats("褐果", false);
    assert(berry);
    const std::vector<BoardCell> berry_range(berry->basic_range.begin(), berry->basic_range.end());
    const std::vector<GridPlacementMember> berry_patients {
        { 2, 1, PlacementRole::Frontline, "拜松" },
        { 4, 2, PlacementRole::Ranged, "矩" },
        { 8, 3, PlacementRole::Frontline, "羽毛笔", 'E', false },
        { 7, 3, PlacementRole::Frontline, "赫拉格", 'E', false },
    };
    auto berry_preferences =
        range_placement_preferences(PlacementRole::Healer, { { 5, 3, 720, 450 } }, berry_patients, berry_range);
    berry_preferences.push_back({ 720, 450, 'E', 20'000 });
    assert(choose_role_placement(
        PlacementRole::Healer,
        { { 720, 450 } },
        {},
        berry_range,
        &facing,
        berry_preferences,
        true));
    assert(facing == 'W');
    assert(choose_role_placement(
        PlacementRole::Healer,
        { { 560, 420 } },
        { { 640, 350, PlacementRole::Frontline, "拜松" } },
        { { 1, 1 } },
        &facing));
    assert(facing == 'E');
    // An asymmetric local +y offset points north when facing east. Reusing
    // screen-space y directly would incorrectly favor the southern target.
    const auto asymmetric = range_placement_preferences(
        PlacementRole::Ranged,
        { { 5, 2, 540, 310 } },
        { { 6, 1, PlacementRole::Frontline, "north-east" } },
        { { 1, 1 } });
    assert(asymmetric.size() == 1 && asymmetric.front().facing == 'E');
    const auto blocked_registered = choose_role_placement(
        PlacementRole::Healer,
        { { 540, 310 }, { 720, 450 } },
        { { 540, 310, PlacementRole::Frontline, "occupied" } },
        grid_medic_range,
        &facing,
        registered_heal,
        true);
    assert((blocked_registered == std::pair { 720, 450 }));
    // Reproduce a blocker placed ahead of a short-range rear unit: prefer
    // the legal intercept cell it can cover, not the farthest visible cell.
    const std::vector<GridPlacementCell> intercept_cells { { 5, 3, 650, 400 }, { 8, 3, 900, 400 } };
    const auto supported_intercept = frontline_support_preferences(
        intercept_cells,
        { { 4, 3, PlacementRole::Ranged, "短手后排", 'E' } },
        { { "短手后排", { { 1, 0 }, { 2, 0 } } } });
    assert(
        (choose_role_placement(
             PlacementRole::Frontline,
             { { 650, 400 }, { 900, 400 } },
             {},
             {},
             &facing,
             supported_intercept) == std::pair { 650, 400 }));
    assert(facing == 'E');
    assert(
        (choose_role_placement(PlacementRole::Frontline, { { 900, 400 } }, {}, {}, &facing, supported_intercept) ==
         std::pair { 900, 400 }));
    assert(frontline_support_preferences(
               intercept_cells,
               { { 4, 3, PlacementRole::Ranged, "短手后排" } },
               { { "短手后排", { { 1, 0 } } } })
               .empty());
    assert(frontline_support_preferences(
               intercept_cells,
               { { 4, 3, PlacementRole::Healer, "治疗", 'E' } },
               { { "治疗", { { 1, 0 } } } })
               .empty());
    for (const auto& [direction, col, row] :
         std::vector<std::tuple<char, int, int>> { { 'E', 5, 3 }, { 'W', 3, 3 }, { 'N', 4, 2 }, { 'S', 4, 4 } }) {
        assert(grid_range_covers(4, 3, direction, col, row, { { 1, 0 } }));
    }
    // A spatial helper may favor the correctly facing adjacent cell, but a
    // preference cannot make an unavailable or occupied cell deployable.
    const std::vector<PlacementPreference> front_growth { { 680, 280, 'E', 1200 } };
    const auto growth_support = choose_role_placement(
        PlacementRole::Ranged,
        { { 600, 280 }, { 680, 280 }, { 600, 440 } },
        upper_blocker,
        { { 1, 0 }, { 2, 0 }, { 3, 0 } },
        &facing,
        front_growth);
    assert((growth_support == std::pair { 680, 280 }) && facing == 'E');
    assert(
        (choose_role_placement(
             PlacementRole::Ranged,
             { { 600, 280 } },
             upper_blocker,
             { { 1, 0 } },
             &facing,
             front_growth) == std::pair { 600, 280 }));
    assert(growth_recipient_offset("渡桥") == 1);
    assert(growth_profiles().at("渡桥").normal_gain == 2);
    assert(growth_profiles().at("渡桥").elite_gain == 4);
    const std::vector<DeploymentLane> straight_approach { { "lane", { { 6, 2 }, { 5, 2 }, { 4, 2 }, { 3, 2 } } } };
    const std::vector<GridPlacementMember> marksman_screen { { 4, 2, PlacementRole::Frontline, "挡路", 'E' } };
    const std::vector<BoardCell> marksman_range { { 1, 0 }, { 2, 0 }, { 3, 0 } };
    const GridPlacementMember summon_owner { 3, 2, PlacementRole::Ranged, "渡桥", 'E' };
    const std::vector<BoardCell> summon_terrain { { 4, 2 }, { 5, 2 }, { 6, 2 }, { 7, 2 }, { 2, 2 }, { 4, 3 } };
    const auto summon_targets = summon_placement_cells(
        "樱桃三号",
        summon_owner,
        marksman_range,
        summon_terrain,
        marksman_screen,
        straight_approach);
    assert((summon_targets == std::vector<BoardCell> { { 6, 2 }, { 5, 2 } }));
    assert(summon_placement_cells("机动盾牌", summon_owner, marksman_range, summon_terrain, {}, straight_approach)
               .empty());
    auto shield_owner = summon_owner;
    shield_owner.name = "涤火杰西卡";
    assert(
        (summon_placement_cells("机动盾牌", shield_owner, {}, summon_terrain, {}, straight_approach) ==
         std::vector<BoardCell> { { 4, 2 } }));
    assert(summon_placement_cells("机动盾牌", shield_owner, {}, summon_terrain, marksman_screen, straight_approach)
               .empty());
    const GridPlacementMember nightingale { 3, 2, PlacementRole::Healer, "夜莺", '\0' };
    const auto mirage_targets =
        summon_placement_cells("幻影", nightingale, {}, summon_terrain, marksman_screen, straight_approach);
    assert(deployable_summon_owner("幻影") == "夜莺");
    assert(!mirage_targets.empty() && mirage_targets.front() == BoardCell(6, 2));
    assert(std::ranges::find(mirage_targets, BoardCell(4, 2)) == mirage_targets.end());
    assert(summon_placement_cells("幻影", summon_owner, {}, summon_terrain, {}, straight_approach).empty());
    const GridPlacementMember catherine { 2, 2, PlacementRole::Frontline, "凯瑟琳", '\0' };
    const std::vector<GridPlacementMember> catherine_field { catherine,
                                                             { 3, 3, PlacementRole::Healer, "夜莺", 'E' },
                                                             { 5, 2, PlacementRole::Frontline, "摆渡人", 'E' } };
    const auto barrier_cells =
        summon_placement_cells("爬行号·防护单元", catherine, {}, summon_terrain, catherine_field, straight_approach);
    assert(deployable_summon_owner("爬行号·防护单元") == "凯瑟琳");
    assert(owns_preparation_summon("凯瑟琳"));
    assert(owns_preparation_summon("温蒂"));
    assert(!owns_preparation_summon("水灯心"));
    assert(!owns_preparation_summon("夕"));
    assert(std::ranges::find(barrier_cells, BoardCell(5, 2)) == barrier_cells.end());
    const auto barrier_targets = rank_protection_unit_targets(barrier_cells, catherine_field, straight_approach);
    assert(!barrier_targets.empty() && barrier_targets.front().cell == BoardCell(6, 2));
    assert(barrier_targets.front().facing == 'W');
    assert(rank_protection_unit_targets({ { 7, 2 } }, catherine_field, straight_approach).empty());
    auto wolf_owner = summon_owner;
    wolf_owner.name = "伺夜";
    assert(deployable_summon_owner("狼群") == "伺夜");
    assert(summon_releases_full_bench(10, 9, true));
    assert(!summon_releases_full_bench(10, 9, false));
    assert(!summon_releases_full_bench(10, 10, true));
    assert(!summon_releases_full_bench(10, 8, true));
    assert(!summon_releases_full_bench(10, std::nullopt, true));
    assert(summon_placement_cells("狼群", summon_owner, marksman_range, summon_terrain, {}, straight_approach).empty());
    assert(
        summon_placement_cells(
            "狼群",
            wolf_owner,
            marksman_range,
            summon_terrain,
            marksman_screen,
            straight_approach) == summon_targets);
    const GridPlacementMember weedy { 3, 2, PlacementRole::Frontline, "温蒂", '\0' };
    const auto cannon_targets =
        summon_placement_cells("工程蓄水炮", weedy, {}, summon_terrain, marksman_screen, straight_approach);
    assert(std::find(cannon_targets.begin(), cannon_targets.end(), BoardCell { 7, 2 }) != cannon_targets.end());
    assert(std::find(cannon_targets.begin(), cannon_targets.end(), BoardCell { 4, 2 }) == cannon_targets.end());
    assert(summon_placement_cells("工程蓄水炮", wolf_owner, {}, summon_terrain, {}, straight_approach).empty());

    const std::vector<GridPlacementMember> cannon_screen { { 5, 2, PlacementRole::Frontline, "挡路", 'E' } };
    const auto cannon_line =
        rank_water_cannon_targets({ { 3, 4 }, { 4, 2 }, { 2, 3 } }, weedy, cannon_screen, straight_approach);
    assert(cannon_line.size() == 1 && cannon_line.front().cell == BoardCell(4, 2) && cannon_line.front().facing == 'E');
    const std::vector<DeploymentLane> westward_fire { { "mirror", { { 0, 2 }, { 1, 2 }, { 2, 2 }, { 3, 2 } } } };
    const auto cannon_mirrored = rank_water_cannon_targets({ { 4, 2 } }, weedy, {}, westward_fire);
    assert(cannon_mirrored.size() == 1 && cannon_mirrored.front().facing == 'W');
    const auto desert = terrain_layout_model("m01");
    assert(desert);
    const GridPlacementMember forward_weedy { 8, 1, PlacementRole::Frontline, "温蒂", 'E' };
    const auto desert_cannon =
        rank_water_cannon_targets({ { 3, 4 }, { 8, 2 } }, forward_weedy, { forward_weedy }, desert->lanes);
    assert(
        desert_cannon.size() == 1 && desert_cannon.front().cell == BoardCell(8, 2) &&
        desert_cannon.front().facing == 'S');
    const GridPlacementMember boss_weedy { 8, 3, PlacementRole::Frontline, "温蒂", 'S' };
    const auto boss_cannons = rank_water_cannon_targets(
        { { 5, 1 }, { 8, 4 }, { 10, 3 } },
        boss_weedy,
        { boss_weedy },
        desert->lanes,
        { { 8, 2 }, { 9, 2 }, { 9, 3 } });
    assert(!boss_cannons.empty() && boss_cannons.front().cell == BoardCell(8, 4) && boss_cannons.front().facing == 'N');

    assert(deployable_summon_owner("铁钳号·原型机") == "白铁");
    assert(white_iron_summon_facing({ 4, 2 }, 'E', westward_fire) == 'W');
    assert(white_iron_summon_facing({ 4, 2 }, 'N', {}) == 'N');
    assert(white_iron_summon_facing({ 4, 2 }, '\0', {}) == '\0');
    assert(deployable_summon_owner("风雪之眼").empty());
    wolf_owner.facing = '\0';
    assert(
        summon_placement_cells("狼群", wolf_owner, marksman_range, summon_terrain, marksman_screen, straight_approach)
            .empty());
    assert(
        (summon_placement_cells(
             "狼群",
             wolf_owner,
             marksman_range,
             summon_terrain,
             marksman_screen,
             straight_approach,
             true) == std::vector<BoardCell> { { 6, 2 }, { 5, 2 }, { 2, 2 } }));
    shield_owner.facing = '\0';
    assert(
        (summon_placement_cells(
             "机动盾牌",
             shield_owner,
             {},
             summon_terrain,
             marksman_screen,
             straight_approach,
             true) == std::vector<BoardCell> { { 2, 2 } }));

    DeploymentUnit strayed_medic;
    strayed_medic.id = "褐果";
    strayed_medic.healer = true;
    strayed_medic.cell = { 1, 4 };
    strayed_medic.facing = 'S';
    strayed_medic.local_range = { { 1, 0 }, { 2, 0 } };
    DeploymentUnit lane_tank;
    lane_tank.id = "拜松";
    lane_tank.cell = { 4, 2 };
    lane_tank.frontline = true;
    lane_tank.block_count = 3;
    const auto relocate_medic = repair_healing_coverage(
        strayed_medic,
        { strayed_medic, lane_tank },
        straight_approach,
        { { 1, 4 }, { 4, 4 }, { 6, 2 } });
    assert(relocate_medic && relocate_medic->kind == DeploymentStepKind::Move);
    assert((relocate_medic->to == BoardCell { 4, 4 } && relocate_medic->facing == 'N'));
    strayed_medic.cell = { 4, 4 };
    const auto turn_medic =
        repair_healing_coverage(strayed_medic, { strayed_medic, lane_tank }, straight_approach, { strayed_medic.cell });
    assert(turn_medic && turn_medic->kind == DeploymentStepKind::Face && turn_medic->facing == 'N');
    strayed_medic.range_known = true;
    strayed_medic.facing = 'N';
    DeploymentUnit missed_ally;
    missed_ally.id = "矩";
    missed_ally.cell = { 7, 2 };
    assert(uncovered_healable_allies({ strayed_medic, lane_tank, missed_ally }) == std::vector<std::string> { "矩" });

    const auto reserve_support = solo_field_medical_support("band_amedic", 1, 0);
    const auto touch_support = solo_field_medical_support("band_amedic", 2, 1);
    const auto uncertain_support = solo_field_medical_support("band_amedic", 1, 1);
    assert(reserve_support && reserve_support->id == "预备干员-医疗");
    assert(touch_support && touch_support->id == "Touch");
    assert(uncertain_support && uncertain_support->id == "外勤医疗");
    assert(!solo_field_medical_support("band_weakness", 2, 0));
    assert(!touch_support->movable && touch_support->local_range == reserve_support->local_range);
    const std::vector<DeploymentLane> medical_support_lane {
        { "lower", { { 7, 4 }, { 6, 4 }, { 5, 4 }, { 4, 4 }, { 3, 4 }, { 2, 4 } }, 0, 1 }
    };
    auto medic_patient = lane_tank;
    medic_patient.cell = { 5, 4 };
    medic_patient.placement_cells = { { 5, 4 }, { 6, 4 } };
    const auto with_touch =
        review_deployment({ medic_patient }, medical_support_lane, medic_patient.placement_cells, touch_support);
    assert(with_touch.complete && with_touch.lanes.front().healers == std::vector<std::string> { "Touch" });
    assert(with_touch.unique_route_block_capacity == medic_patient.block_count);
    assert(uncovered_healable_allies({ medic_patient }, uncertain_support).empty());
    medic_patient.cell = { 6, 4 };
    const auto out_of_range =
        review_deployment({ medic_patient }, medical_support_lane, medic_patient.placement_cells, reserve_support);
    assert(out_of_range.complete && out_of_range.lanes.front().healers.empty());
    const auto move_into_aid = propose_deployment(
        { medic_patient },
        medical_support_lane,
        medic_patient.placement_cells,
        64,
        {},
        {},
        {},
        {},
        1,
        reserve_support);
    assert(move_into_aid.improved && move_into_aid.units.size() == 1);
    assert(move_into_aid.units.front().cell == BoardCell(5, 4));
    medic_patient.cell = { 5, 4 };
    medic_patient.accepts_direct_healing = false;
    const auto immune_to_treatment =
        review_deployment({ medic_patient }, medical_support_lane, medic_patient.placement_cells, reserve_support);
    assert(immune_to_treatment.complete && immune_to_treatment.lanes.front().healers.empty());
    missed_ally.cell = { 4, 3 };
    assert(uncovered_healable_allies({ strayed_medic, lane_tank, missed_ally }).empty());
    missed_ally.cell = { 7, 2 };
    missed_ally.accepts_direct_healing = false;
    assert(uncovered_healable_allies({ strayed_medic, lane_tank, missed_ally }).empty());

    assert(!repair_healing_coverage(
        strayed_medic,
        { strayed_medic, lane_tank },
        straight_approach,
        { strayed_medic.cell }));

    auto second_medic = strayed_medic;
    second_medic.id = "另一名医疗";
    second_medic.cell = { 6, 2 };
    second_medic.facing = 'W';
    auto disconnected_medic = strayed_medic;
    disconnected_medic.cell = { 1, 4 };
    disconnected_medic.facing = 'S';
    assert(!repair_healing_coverage(
        disconnected_medic,
        { disconnected_medic, lane_tank, second_medic },
        straight_approach,
        { disconnected_medic.cell, { 4, 4 } }));

    // Registered field from the third difficulty-3 run, round 5.
    auto berry_in_sand = strayed_medic;
    berry_in_sand.cell = { 7, 3 };
    berry_in_sand.facing = 'E';
    berry_in_sand.local_range = berry_range;
    const std::vector<GridPlacementMember> sand_allies {
        { 7, 2, PlacementRole::Ranged, "伺夜" },        { 6, 1, PlacementRole::Ranged, "卡达" },
        { 7, 1, PlacementRole::Frontline, "拉普兰德" }, { 8, 1, PlacementRole::Frontline, "泡泡" },
        { 6, 2, PlacementRole::Ranged, "灰喉" },        { 4, 4, PlacementRole::Ranged, "至简#4.4" },
        { 3, 4, PlacementRole::Ranged, "至简#3.4" },
    };
    std::vector<DeploymentUnit> sand_field { berry_in_sand };
    for (const auto& ally : sand_allies) {
        DeploymentUnit unit;
        unit.id = ally.name;
        unit.cell = { ally.col, ally.row };
        unit.frontline = ally.role == PlacementRole::Frontline;
        unit.block_count = ally.name == "泡泡" ? 3 : ally.name == "拉普兰德" ? 2 : 0;
        sand_field.push_back(std::move(unit));
    }
    const auto sand_terrain = terrain_layout_model("m01", false);
    assert(sand_terrain);
    // Live round 12: the wolf was identified on the bench, but the east-facing
    // Vigil's only buildable cells in range were occupied by allies.
    std::vector<GridPlacementMember> wolf_blocked_field {
        { 7, 1, PlacementRole::Ranged, "伺夜", 'E' },    { 8, 2, PlacementRole::Ranged, "奥斯塔", 'N' },
        { 8, 1, PlacementRole::Frontline, "忍冬", 'E' }, { 8, 4, PlacementRole::Frontline, "慕斯", 'E' },
        { 8, 3, PlacementRole::Ranged, "折光", 'E' },    { 7, 2, PlacementRole::Ranged, "灰喉" },
        { 6, 1, PlacementRole::Ranged, "空弦", 'E' },    { 6, 2, PlacementRole::Healer, "纯烬艾雅法拉", 'E' },
    };
    const auto wolf_owner_stats = season_combat_stats("伺夜", false);
    assert(wolf_owner_stats);
    const std::vector<BoardCell> wolf_owner_range(
        wolf_owner_stats->basic_range.begin(),
        wolf_owner_stats->basic_range.end());
    const auto wolf_targets = [&] {
        return summon_placement_cells(
            "狼群",
            wolf_blocked_field.front(),
            wolf_owner_range,
            sand_terrain->buildable,
            wolf_blocked_field,
            {});
    };
    assert(wolf_targets().empty());
    wolf_blocked_field[1].col = 7;
    wolf_blocked_field[1].row = 3;
    assert((wolf_targets() == std::vector<BoardCell> { { 8, 2 } }));
    const auto sand_lanes = active_preparation_lanes(*sand_terrain, 5);
    const auto uncovered_in_sand = uncovered_healable_allies(sand_field).size();
    const auto sand_repair =
        repair_healing_coverage(sand_field.front(), sand_field, sand_lanes, sand_terrain->buildable);
    assert(sand_repair);
    sand_field.front().cell = sand_repair->to;
    sand_field.front().facing = sand_repair->facing;
    assert(range_covers(sand_field.front(), { 7, 1 }) && range_covers(sand_field.front(), { 8, 1 }));
    assert(uncovered_healable_allies(sand_field).size() < uncovered_in_sand);

    assert(attack_approach_value({ 3, 2 }, 'E', marksman_screen, straight_approach, marksman_range, false) > 0);
    assert(attack_approach_value({ 3, 2 }, 'N', marksman_screen, straight_approach, marksman_range, false) == 0);
    const auto d6_opening = terrain_layout_model("m11", false);
    assert(d6_opening);
    std::vector<GridPlacementMember> d6_opening_field { { 4, 3, PlacementRole::Ranged, "地灵", 'E' },
                                                        { 4, 4, PlacementRole::Frontline, "摆渡人", 'E' },
                                                        { 3, 4, PlacementRole::Frontline, "野鬃", 'E' } };
    std::vector<PlacementMember> d6_opening_screen { { 554, 368, PlacementRole::Ranged, "地灵" },
                                                     { 553, 438, PlacementRole::Frontline, "摆渡人" },
                                                     { 468, 438, PlacementRole::Frontline, "野鬃" } };
    const auto replay_ranged_opening = [&](const std::string& name,
                                           int regulation_round,
                                           const GridPlacementCell& original,
                                           const GridPlacementCell& adjusted,
                                           char adjusted_facing) {
        const auto stats = season_combat_stats(name, false);
        assert(stats);
        const std::vector<BoardCell> range(stats->basic_range.begin(), stats->basic_range.end());
        const std::vector<BoardCell> allowed { { original.screen_x, original.screen_y },
                                               { adjusted.screen_x, adjusted.screen_y } };
        const std::vector<GridPlacementCell> test_cells { original, adjusted };
        auto route_scores =
            engagement_placement_preferences(PlacementRole::Ranged, test_cells, d6_opening->lanes, range);
        const auto approach = attack_approach_placement_preferences(
            test_cells,
            d6_opening_field,
            active_preparation_lanes(*d6_opening, regulation_round),
            range,
            false);
        assert(!approach.empty());
        route_scores.insert(route_scores.end(), approach.begin(), approach.end());
        auto old_scores = route_scores;
        const auto blanket = range_placement_preferences(PlacementRole::Ranged, test_cells, d6_opening_field, range);
        old_scores.insert(old_scores.end(), blanket.begin(), blanket.end());
        char facing = '\0';
        assert(
            choose_role_placement(
                PlacementRole::Ranged,
                allowed,
                d6_opening_screen,
                range,
                &facing,
                old_scores,
                true) == allowed.front());
        assert(
            choose_role_placement(
                PlacementRole::Ranged,
                allowed,
                d6_opening_screen,
                range,
                &facing,
                route_scores,
                true) == allowed.back());
        assert(facing == adjusted_facing);
    };
    // Regulation 6 rounds 2 and 3. Both replay candidates were confirmed
    // in game, once as the first destination and once as the later move.
    replay_ranged_opening("夏栎", 2, { 3, 3, 472, 368 }, { 5, 2, 638, 300 }, 'S');
    d6_opening_field.push_back({ 5, 2, PlacementRole::Ranged, "夏栎", 'S' });
    d6_opening_screen.push_back({ 638, 300, PlacementRole::Ranged, "夏栎" });
    replay_ranged_opening("深靛", 3, { 4, 1, 558, 236 }, { 3, 3, 472, 368 }, 'E');

    assert(needs_screened_position("矩") && !needs_screened_position("拜松"));
    const auto ju_stats = season_combat_stats("矩", false);
    assert(ju_stats);
    const std::vector<BoardCell> ju_range(ju_stats->basic_range.begin(), ju_stats->basic_range.end());
    assert(!grid_range_covers(3, 2, 'E', 4, 2, ju_range));
    assert(grid_range_covers(3, 2, 'E', 5, 2, ju_range));
    assert(grid_range_covers(3, 2, 'E', 7, 2, ju_range));

    ReplacementMember forward, behind, siege_sniper;
    forward.name = "摆渡人";
    forward.role = PlacementRole::Frontline;
    forward.x = 877;
    forward.y = 234;
    forward.replaceable = true;
    behind.name = "灰喉";
    behind.role = PlacementRole::Ranged;
    behind.x = 553;
    behind.y = 438;
    behind.replaceable = true;
    siege_sniper.name = "矩";
    siege_sniper.role = PlacementRole::Ranged;
    siege_sniper.value = 10'000;
    siege_sniper.pacts = { "炎" };
    assert(!screened_replacement_cell(forward, { forward, behind }));
    std::vector<ReplacementMember> ju_replacement_field { forward, behind };
    assert(register_replacement_routes(
        ju_replacement_field,
        { { 5, 2, forward.role, forward.name }, { 3, 2, behind.role, behind.name } },
        straight_approach));
    assert(!screened_replacement_cell(ju_replacement_field[0], ju_replacement_field));
    assert(screened_replacement_cell(ju_replacement_field[1], ju_replacement_field));
    const auto ju_replacement = choose_replacement("炎", ju_replacement_field, { siege_sniper });
    assert(ju_replacement.found && ju_replacement.outgoing == behind.name);

    assert(is_front_growth_target("空弦", "斥罪", "叙拉古"));
    assert(!is_front_growth_target("空弦", "斥罪", "萨尔贡"));
    assert(is_front_growth_target("华法琳", "泡泡", "萨尔贡"));
    assert(!is_front_growth_target("华法琳", "伺夜", "叙拉古"));
    assert(is_front_growth_target("阿米娅", "伺夜", "叙拉古"));
    assert(!is_front_growth_target("阿米娅", "复奏", "叙拉古"));
    assert(is_front_growth_target("塞雷娅", "折光", "莱塔尼亚"));
    assert(!is_front_growth_target("塞雷娅", "地灵", "莱塔尼亚"));
    // Front and back are relative to the source's facing, not screen x.
    const std::vector<GridPlacementCell> spatial_cells { { 2, 1, 500, 250 },
                                                         { 3, 2, 590, 325 },
                                                         { 4, 1, 680, 250 },
                                                         { 3, 0, 590, 175 } };
    const std::vector<GridPlacementMember> growth_receiver { { 3, 1, PlacementRole::Frontline, "泡泡" } };
    const auto spatial_bonus = [](const auto& preferences, int x, int y, char direction) {
        int total = 0;
        for (const auto& preference : preferences) {
            if (preference.x == x && preference.y == y && preference.facing == direction) {
                total += preference.bonus;
            }
        }
        return total;
    };
    const auto forward_growth =
        spatial_growth_preferences("空弦", spatial_cells, growth_receiver, { "萨尔贡" }, "萨尔贡");
    assert(spatial_bonus(forward_growth, 500, 250, 'E') == 1200);
    assert(spatial_bonus(forward_growth, 590, 325, 'N') == 1200);
    assert(spatial_bonus(forward_growth, 590, 325, 'S') == 0);
    const auto back_growth = spatial_growth_preferences("青枳", spatial_cells, growth_receiver, { "萨尔贡" }, "萨尔贡");
    assert(spatial_bonus(back_growth, 500, 250, 'W') == 1200);
    assert(spatial_bonus(back_growth, 590, 325, 'S') == 1200);
    assert(spatial_bonus(back_growth, 500, 250, 'E') == 0);
    char swapped_helper_facing = 'N';
    assert(choose_role_placement(
        PlacementRole::Ranged,
        { { 500, 250 } },
        { { 590, 250, PlacementRole::Frontline, "泡泡" } },
        { { 1, 0 } },
        &swapped_helper_facing,
        forward_growth));
    assert(swapped_helper_facing == 'E');
    assert(replacement_growth_facing("空弦", { 2, 1, 500, 250 }, growth_receiver, { "萨尔贡" }, "萨尔贡", 'N') == 'E');
    assert(replacement_growth_facing("青枳", { 2, 1, 500, 250 }, growth_receiver, { "萨尔贡" }, "萨尔贡", 'E') == 'W');
    assert(replacement_growth_facing("空弦", { 2, 1, 500, 250 }, growth_receiver, {}, "萨尔贡", 'N') == 'N');
    assert(replacement_growth_facing("空弦", { 2, 1, 500, 250 }, growth_receiver, { "萨尔贡" }, "萨尔贡", 'E') == 'E');
    assert(
        replacement_growth_facing(
            "泡泡",
            { 3, 2, 590, 325 },
            { { 3, 1, PlacementRole::Ranged, "空弦", 'S' } },
            { "萨尔贡" },
            "萨尔贡",
            'W') == 'W');
    assert(spatial_growth_preferences("青枳", spatial_cells, growth_receiver, {}, "萨尔贡").empty());
    const auto secondary_growth =
        spatial_growth_preferences("青枳", spatial_cells, growth_receiver, { "坚守", "坚守" }, "萨尔贡");
    assert(spatial_bonus(secondary_growth, 500, 250, 'W') == 600);
    // A helper already deployed before its recipient retains its direction.
    const auto receiver_after_helper = spatial_growth_preferences(
        "泡泡",
        { { 3, 2, 590, 325 }, { 2, 1, 500, 250 } },
        { { 3, 1, PlacementRole::Ranged, "空弦", 'S' } },
        { "萨尔贡" },
        "萨尔贡");
    assert(spatial_bonus(receiver_after_helper, 590, 325, 'E') == 1200);
    assert(spatial_bonus(receiver_after_helper, 500, 250, 'E') == 0);
    assert(spatial_growth_preferences(
               "泡泡",
               spatial_cells,
               { { 3, 1, PlacementRole::Ranged, "空弦" } },
               { "萨尔贡" },
               "萨尔贡")
               .empty());
    // Row membership uses registered row indices, independent of perspective.
    const auto row_growth = spatial_growth_preferences(
        "罗比菈塔",
        { { 4, 1, 680, 265 }, { 4, 2, 680, 266 } },
        { { 1, 1, PlacementRole::Frontline, "泡泡" }, { 2, 1, PlacementRole::Frontline, "蛇屠箱" } },
        { "坚守" },
        "萨尔贡");
    assert(spatial_bonus(row_growth, 680, 265, 'E') == 1800);
    assert(spatial_bonus(row_growth, 680, 266, 'E') == 600);
    const auto add_row_member = spatial_growth_preferences(
        "泡泡",
        { { 4, 1, 680, 265 }, { 4, 2, 680, 266 } },
        { { 1, 1, PlacementRole::Frontline, "罗比菈塔", 'E' } },
        { "助力" },
        "萨尔贡");
    assert(spatial_bonus(add_row_member, 680, 265, 'E') == 600);
    assert(spatial_bonus(add_row_member, 680, 266, 'E') == 0);
    const std::vector<GridPlacementMember> population_grid { { 1, 1, PlacementRole::Ranged, "罗比菈塔" },
                                                             { 2, 1, PlacementRole::Frontline, "泡泡" },
                                                             { 3, 1, PlacementRole::Frontline, "蛇屠箱" },
                                                             { 1, 2, PlacementRole::Ranged, "罗比菈塔" },
                                                             { 2, 2, PlacementRole::Frontline, "慕斯" } };
    const auto row_populations = same_row_growth_populations(population_grid);
    assert(row_populations && row_populations->at("罗比菈塔") == 5);
    auto duplicate_population = population_grid;
    duplicate_population[4].col = 1;
    assert(!same_row_growth_populations(duplicate_population));
    duplicate_population = population_grid;
    duplicate_population[4].row = -1;
    assert(!same_row_growth_populations(duplicate_population));
    assert(!same_row_growth_populations({}));
    assert(spatial_growth_preferences("罗比菈塔", spatial_cells, growth_receiver, {}, "萨尔贡").empty());
    assert(spatial_growth_target("空弦", "空弦", "精准"));
    std::vector<GridPlacementMember> iberia_pair { { 8, 2, PlacementRole::Ranged, "旅骨", 'E' },
                                                   { 7, 2, PlacementRole::Ranged, "深靛", 'E' } };
    assert(primary_preparation_adjacency_value(iberia_pair, "伊比利亚") == 0);
    iberia_pair.front().facing = 'W';
    assert(primary_preparation_adjacency_value(iberia_pair, "伊比利亚") == 1200);
    iberia_pair.back().name = "温蒂";
    assert(primary_preparation_adjacency_value(iberia_pair, "伊比利亚") == 1800);
    iberia_pair.back().col = 6;
    assert(primary_preparation_adjacency_value(iberia_pair, "伊比利亚") == 0);
    const std::set<std::string> cold_sources { "灵知", "耶拉" };
    const std::set<std::string> stackers { "初雪" };
    const std::vector<DeploymentLane> freeze_lanes { { "north", { { 8, 1 }, { 7, 1 }, { 6, 1 }, { 5, 1 } } },
                                                     { "shared", { { 8, 1 }, { 7, 1 }, { 6, 1 }, { 5, 1 } } } };
    std::vector<DeploymentUnit> freeze_field {
        { .id = "角峰", .cell = { 6, 1 }, .block_count = 3, .frontline = true },
        { .id = "初雪",
          .cell = { 6, 2 },
          .facing = 'N',
          .range_known = true,
          .local_range = { { 1, 0 }, { 1, -1 }, { 1, -2 } } },
        { .id = "灵知",
          .cell = { 5, 1 },
          .damage_output = true,
          .range_known = true,
          .local_range = { { 1, 0 }, { 2, 0 }, { 3, 0 } } },
        { .id = "耶拉",
          .cell = { 7, 2 },
          .facing = 'N',
          .damage_output = true,
          .range_known = true,
          .local_range = { { 1, 0 } } },
    };
    assert(
        (freeze_growth_coverage(freeze_field, freeze_lanes, cold_sources, stackers) == FreezeGrowthCoverage { 3, 1 }));
    freeze_field[2].facing = 'W';
    assert(
        (freeze_growth_coverage(freeze_field, freeze_lanes, cold_sources, stackers) == FreezeGrowthCoverage { 1, 0 }));
    assert(freeze_growth_coverage(freeze_field, freeze_lanes, { "初雪" }, stackers) == FreezeGrowthCoverage {});
    auto conditional_field = freeze_field;
    conditional_field[1].id = "圣聆初雪";
    conditional_field[1].damage_output = true;
    assert((
        freeze_growth_coverage(conditional_field, freeze_lanes, {}, { "圣聆初雪" }, { { "圣聆初雪", { { 1, 0 } } } }) ==
        FreezeGrowthCoverage { 1, 0 }));
    conditional_field[1].local_range = { { 1, 0 } };
    assert(
        (freeze_growth_coverage(
             conditional_field,
             freeze_lanes,
             { "圣聆初雪" },
             { "圣聆初雪" },
             { { "圣聆初雪", { { 1, 0 } } } }) == FreezeGrowthCoverage { 1, 0 }));
    auto unknown_cold_source = freeze_field;
    unknown_cold_source[2].facing = 'E';
    const std::map<std::string, std::vector<BoardCell>> cold_skill { { "灵知", { { 1, 0 } } } };
    assert(
        freeze_growth_coverage(unknown_cold_source, freeze_lanes, {}, stackers, cold_skill).covered_stacker_cells == 1);
    unknown_cold_source[2].facing_known = false;
    assert(
        freeze_growth_coverage(unknown_cold_source, freeze_lanes, {}, stackers, cold_skill) == FreezeGrowthCoverage {});
    {
        // N12 R9 m12, after separately verifying Pramanix's promoted body:
        // keep both contacts and the two freeze sources in their live cells.
        const auto ice_map = terrain_layout_model("m12");
        const auto pramanix = season_combat_stats("初雪", true);
        const auto kjera = season_combat_stats("耶拉", false);
        const auto aurora = season_combat_stats("极光", false);
        assert(ice_map && pramanix && kjera && aurora);
        std::vector<DeploymentUnit> after_promotion {
            { .id = "角峰", .cell = { 5, 4 }, .block_count = 3, .frontline = true },
            { .id = "霜叶", .cell = { 3, 2 }, .block_count = 2, .frontline = true },
            { .id = "初雪", .cell = { 5, 3 }, .facing_known = false },
            { .id = "耶拉", .cell = { 3, 3 }, .damage_output = true, .range_known = true },
            { .id = "极光",
              .cell = { 3, 4 },
              .block_count = 1,
              .frontline = true,
              .damage_output = true,
              .range_known = true },
        };
        after_promotion[2].local_range.assign(pramanix->basic_range.begin(), pramanix->basic_range.end());
        after_promotion[3].local_range.assign(kjera->basic_range.begin(), kjera->basic_range.end());
        after_promotion[4].local_range.assign(aurora->basic_range.begin(), aurora->basic_range.end());
        const std::set<std::string> sources { "耶拉", "极光" };
        assert(!freeze_stacker_facing_repair(after_promotion, ice_map->lanes, sources, stackers, {}, {}));
        assert(!freeze_stacker_facing_repair(after_promotion, ice_map->lanes, {}, stackers, {}, { "初雪" }));
        const auto repair =
            freeze_stacker_facing_repair(after_promotion, ice_map->lanes, sources, stackers, {}, { "初雪" });
        assert(repair && repair->kind == DeploymentStepKind::Face && repair->unit == "初雪");
        assert(repair->from == BoardCell(5, 3) && repair->from == repair->to && repair->facing == 'W');

        auto& stacker = after_promotion[2];
        assert(!stacker.facing_known && !stacker.range_known);
        stacker.range_known = true;
        assert(freeze_growth_coverage(after_promotion, ice_map->lanes, sources, stackers).covered_stacker_cells == 3);
        stacker.facing = repair->facing;
        stacker.facing_known = true;
        assert(freeze_growth_coverage(after_promotion, ice_map->lanes, sources, stackers).covered_stacker_cells == 4);
        assert(!freeze_stacker_facing_repair(after_promotion, ice_map->lanes, sources, stackers, {}, { "初雪" }));
    }
    {
        // N12 R12 m12: after Harold's promotion his two route contacts went
        // uncredited while the planner spent inputs on other facings.
        const auto map = terrain_layout_model("m12");
        const auto harold = season_combat_stats("哈洛德", true);
        assert(map && harold);
        // Fix the two reported contacts to isolate facing recovery after promotion.
        auto contact_routes = map->lanes;
        for (auto& route : contact_routes) {
            route.alternate_paths.clear();
        }
        DeploymentUnit medic { .id = "哈洛德", .cell = { 4, 4 }, .healer = true, .facing_known = false };
        medic.local_range.assign(harold->basic_range.begin(), harold->basic_range.end());
        std::vector<DeploymentUnit> field {
            { .id = "极光", .cell = { 3, 2 }, .block_count = 1, .frontline = true },
            { .id = "角峰", .cell = { 5, 4 }, .block_count = 3, .frontline = true },
            medic,
        };
        field.back().healer = false;
        const auto before = review_deployment(field, contact_routes, map->buildable);
        assert(before.complete && before.lanes.size() == 2);
        assert(before.lanes[0].blocker == "极光" && before.lanes[0].healers.empty());
        assert(before.lanes[1].blocker == "角峰" && before.lanes[1].healers.empty());
        const std::vector<BoardCell> contact_cells { field[0].cell, field[1].cell };
        const auto repair = repair_healing_coverage(medic, field, contact_routes, { medic.cell }, {}, contact_cells);
        assert(repair && repair->kind == DeploymentStepKind::Face && repair->facing == 'N');
        assert(repair->from == medic.cell && repair->to == medic.cell);

        medic.facing = repair->facing;
        medic.range_known = medic.facing_known = true;
        field.back() = medic;
        const auto after = review_deployment(field, contact_routes, map->buildable);
        assert(after.complete && after.lanes[0].healers == std::vector { medic.id });
        assert(after.lanes[1].healers == std::vector { medic.id });
        assert(!repair_healing_coverage(medic, field, contact_routes, { medic.cell }, {}, contact_cells));
    }
    {
        // N12 m09 R11: Angelina displaced the medic while
        // the following vacant move was cancelled. Its facing was unreadable.
        const auto map = terrain_layout_model("m09");
        const auto medic_stats = season_combat_stats("风絮", false);
        assert(map && medic_stats);
        std::vector<DeploymentUnit> field {
            { .id = "拉普兰德", .cell = { 3, 2 }, .block_count = 2, .frontline = true },
            { .id = "忍冬", .cell = { 5, 2 }, .block_count = 2, .frontline = true },
            { .id = "摆渡人", .cell = { 5, 4 }, .block_count = 2, .frontline = true },
            { .id = "风絮", .cell = { 3, 3 }, .facing_known = false },
        };
        auto& medic = field.back();
        medic.local_range.assign(medic_stats->basic_range.begin(), medic_stats->basic_range.end());
        const auto before = review_deployment(field, map->lanes, map->buildable);
        assert(before.complete && before.lanes.size() == 2);
        assert(before.lanes[0].blocker == "拉普兰德" && before.lanes[0].healers.empty());
        assert(before.lanes[1].blocker == "忍冬" && before.lanes[1].healers.empty());
        const std::vector<BoardCell> contacts { field[0].cell, field[1].cell };
        medic.healer = true;
        const auto repair = repair_healing_coverage(medic, field, map->lanes, { medic.cell }, {}, contacts);
        assert(repair && repair->kind == DeploymentStepKind::Face && repair->facing == 'E');
        assert(repair->from == repair->to && repair->to == medic.cell);
        medic.facing = repair->facing;
        medic.range_known = medic.facing_known = true;
        const auto after = review_deployment(field, map->lanes, map->buildable);
        assert(after.lanes[0].healers == std::vector { medic.id });
        assert(after.lanes[1].healers == std::vector { medic.id });
    }
    freeze_field[3].range_known = false;
    assert(freeze_growth_coverage(freeze_field, freeze_lanes, cold_sources, stackers) == FreezeGrowthCoverage {});
    freeze_field[2].facing = 'E';
    freeze_field[0].holds_position = false;
    assert(freeze_growth_coverage(freeze_field, freeze_lanes, cold_sources, stackers) == FreezeGrowthCoverage {});
    assert(!has_preparation_adjacency_growth("Mon3tr"));
    assert(!spatial_growth_target("凛御银灰", "角峰", "谢拉格"));
    assert(spatial_growth_target("凛御银灰", "圣聆初雪", "谢拉格"));
    assert(spatial_growth_target("Mon3tr", "冻河", "乌萨斯"));
    const auto iberia_sale_support = spatial_growth_preferences(
        "旅骨",
        { { 2, 1, 500, 250 }, { 3, 2, 590, 325 } },
        { { 3, 1, PlacementRole::Frontline, "温蒂" }, { 4, 2, PlacementRole::Ranged, "深靛" } },
        { "伊比利亚" },
        "伊比利亚");
    assert(spatial_bonus(iberia_sale_support, 500, 250, 'E') == 1800);
    assert(spatial_bonus(iberia_sale_support, 590, 325, 'E') == 1200);
    assert(spatial_bonus(iberia_sale_support, 500, 250, 'W') == 0);
    assert(
        spatial_formation_value(
            { { 2, 1, PlacementRole::Ranged, "旅骨", 'E' }, { 3, 1, PlacementRole::Frontline, "海沫", 'E' } },
            { "伊比利亚" },
            "伊比利亚") == 1800);
    assert(
        spatial_formation_value(
            { { 3, 2, PlacementRole::Ranged, "空弦", 'E' }, { 4, 2, PlacementRole::Frontline, "泡泡", 'E' } },
            { "萨尔贡", "萨尔贡" },
            "萨尔贡") == 1200);
    assert(
        spatial_formation_value(
            { { 3, 2, PlacementRole::Ranged, "空弦" }, { 4, 2, PlacementRole::Frontline, "泡泡", 'E' } },
            { "萨尔贡" },
            "萨尔贡") == 0);
    assert(
        spatial_formation_value(
            { { 3, 2, PlacementRole::Frontline, "罗比菈塔", 'E' },
              { 4, 2, PlacementRole::Frontline, "泡泡", 'E' },
              { 5, 2, PlacementRole::Frontline, "角峰", 'E' } },
            { "坚守", "助力" },
            "萨尔贡") == 3600);
    assert(!spatial_growth_target("Mon3tr", "冻河", "谢拉格"));
    assert(!spatial_growth_target("Mon3tr", "渡桥", "乌萨斯"));
    assert(!spatial_growth_target("Mon3tr", "空弦", "精准"));
    assert(!spatial_growth_target("Mon3tr", "可露希尔", "投资人"));
    const std::vector<GridPlacementCell> aura_cells { { 4, 2, 680, 320 },
                                                      { 4, 3, 680, 390 },
                                                      { 5, 2, 770, 320 },
                                                      { 5, 3, 770, 390 } };
    const auto add_battle_engine = spatial_growth_preferences(
        "冻河",
        aura_cells,
        { { 3, 2, PlacementRole::Healer, "Mon3tr" } },
        { "乌萨斯" },
        "乌萨斯");
    for (const char facing : { 'E', 'N', 'S', 'W' }) {
        assert(spatial_bonus(add_battle_engine, 680, 320, facing) == 1200);
        assert(spatial_bonus(add_battle_engine, 680, 390, facing) == 1200);
        assert(spatial_bonus(add_battle_engine, 770, 320, facing) == 0);
        assert(spatial_bonus(add_battle_engine, 770, 390, facing) == 0);
    }
    const auto add_cap_helper = spatial_growth_preferences(
        "Mon3tr",
        aura_cells,
        { { 3, 2, PlacementRole::Ranged, "冻河" } },
        { "乌萨斯" },
        "乌萨斯");
    assert(spatial_bonus(add_cap_helper, 680, 390, 'E') == 1200);
    assert(spatial_growth_preferences("冻河", aura_cells, { { 3, 2, PlacementRole::Healer, "Mon3tr" } }, {}, "乌萨斯")
               .empty());
    const std::map<std::string, std::vector<std::pair<int, int>>> rotation_ranges { { "空弦", { { 1, 0 } } } };
    const std::vector<GridPlacementMember> rotate_helper { { 3, 2, PlacementRole::Ranged, "空弦", 'E' },
                                                           { 3, 1, PlacementRole::Frontline, "泡泡", 'E' },
                                                           { 4, 2, PlacementRole::Frontline, "慕斯", 'E' } };
    const auto turn_north = choose_spatial_reorientation(rotate_helper, { "萨尔贡" }, "萨尔贡", rotation_ranges);
    assert(
        turn_north && turn_north->name == "空弦" && turn_north->col == 3 && turn_north->row == 2 &&
        turn_north->previous == 'E' && turn_north->direction == 'N' && turn_north->growth_improvement == 1200);
    auto already_aligned = rotate_helper;
    already_aligned.front().facing = 'N';
    assert(!choose_spatial_reorientation(already_aligned, { "萨尔贡" }, "萨尔贡", rotation_ranges));
    assert(!choose_spatial_reorientation(rotate_helper, {}, "萨尔贡", rotation_ranges));
    assert(!choose_spatial_reorientation(rotate_helper, { "萨尔贡" }, "萨尔贡", {}));
    auto converted_recipient = rotate_helper;
    const std::vector<std::string> ursus_conversion { "变形同构体", "乌萨斯呼吸器" };
    auto& recipient = converted_recipient[1];
    recipient.added_pacts = equipment_added_pacts(ursus_conversion, false);
    assert(!choose_spatial_reorientation(converted_recipient, { "乌萨斯" }, "乌萨斯", rotation_ranges));
    recipient.added_pacts = equipment_added_pacts(ursus_conversion, true);
    assert(primary_preparation_adjacency_value(converted_recipient, "乌萨斯") == 0);
    assert(!choose_spatial_reorientation(converted_recipient, {}, "乌萨斯", rotation_ranges));
    const auto face_converted =
        choose_spatial_reorientation(converted_recipient, { "乌萨斯" }, "乌萨斯", rotation_ranges);
    assert(face_converted && face_converted->direction == 'N');
    converted_recipient.front().facing = face_converted->direction;
    assert(primary_preparation_adjacency_value(converted_recipient, "乌萨斯") == 1200);
    assert(spatial_formation_value(converted_recipient, { "乌萨斯", "乌萨斯" }, "乌萨斯") == 1200);
    assert(!spatial_growth_target("华法琳", recipient.name, "乌萨斯", recipient.added_pacts));
    auto unknown_direction = rotate_helper;
    unknown_direction.front().facing = '\0';
    assert(!choose_spatial_reorientation(unknown_direction, { "萨尔贡" }, "萨尔贡", rotation_ranges));
    auto duplicate_other = rotate_helper;
    duplicate_other.push_back({ 5, 3, PlacementRole::Frontline, "慕斯", 'E' });
    assert(choose_spatial_reorientation(duplicate_other, { "萨尔贡" }, "萨尔贡", rotation_ranges));
    auto duplicate_source = rotate_helper;
    duplicate_source.push_back({ 5, 3, PlacementRole::Ranged, "空弦", 'E' });
    assert(!choose_spatial_reorientation(duplicate_source, { "萨尔贡" }, "萨尔贡", rotation_ranges));
    auto overlapping_actors = rotate_helper;
    overlapping_actors.back().col = 3;
    overlapping_actors.back().row = 1;
    assert(!choose_spatial_reorientation(overlapping_actors, { "萨尔贡" }, "萨尔贡", rotation_ranges));
    // An extra front recipient does not justify losing two healing targets.
    const std::vector<GridPlacementMember> keep_healing { { 3, 2, PlacementRole::Healer, "华法琳", 'E' },
                                                          { 3, 1, PlacementRole::Frontline, "泡泡", 'E' },
                                                          { 4, 2, PlacementRole::Frontline, "慕斯", 'E' },
                                                          { 5, 2, PlacementRole::Frontline, "角峰", 'E' } };
    assert(
        !choose_spatial_reorientation(keep_healing, { "萨尔贡" }, "萨尔贡", { { "华法琳", { { 1, 0 }, { 2, 0 } } } }));
    // Rotating the source rotates its recipient. Diagonal/distant cells and
    // inactive recipient pacts must never receive an adjacency preference.
    const std::vector<GridPlacementCell> compass_cells { { 4, 2, 680, 320 }, { 2, 2, 500, 320 }, { 3, 1, 590, 250 },
                                                         { 3, 3, 590, 390 }, { 4, 3, 680, 390 }, { 5, 2, 770, 320 } };
    for (const auto& [direction, front, back] :
         std::vector<std::tuple<char, std::pair<int, int>, std::pair<int, int>>> {
             { 'E', { 680, 320 }, { 500, 320 } },
             { 'W', { 500, 320 }, { 680, 320 } },
             { 'N', { 590, 250 }, { 590, 390 } },
             { 'S', { 590, 390 }, { 590, 250 } } }) {
        const auto ahead = spatial_growth_preferences(
            "泡泡",
            compass_cells,
            { { 3, 2, PlacementRole::Ranged, "空弦", direction } },
            { "萨尔贡" },
            "萨尔贡");
        assert(spatial_bonus(ahead, front.first, front.second, 'E') == 1200);
        assert(spatial_bonus(ahead, back.first, back.second, 'E') == 0);
        assert(spatial_bonus(ahead, 680, 390, 'E') == 0);
        assert(spatial_bonus(ahead, 770, 320, 'E') == 0);
        const auto behind = spatial_growth_preferences(
            "泡泡",
            compass_cells,
            { { 3, 2, PlacementRole::Frontline, "青枳", direction } },
            { "萨尔贡" },
            "萨尔贡");
        assert(spatial_bonus(behind, back.first, back.second, 'E') == 1200);
        assert(spatial_bonus(behind, front.first, front.second, 'E') == 0);
    }
    assert(spatial_growth_preferences(
               "泡泡",
               compass_cells,
               { { 3, 2, PlacementRole::Ranged, "空弦", 'E' } },
               { "精准" },
               "精准")
               .empty());
    // Explicit growth-facing preferences can turn a ground helper north.
    const auto ground_helper =
        choose_role_placement(PlacementRole::Frontline, { { 590, 325 } }, {}, {}, &facing, { { 590, 325, 'N', 1200 } });
    assert(ground_helper && facing == 'N');
    const std::vector<GridPlacementMember> preview_field { { 4, 1, PlacementRole::Ranged, "灰喉", 'S' },
                                                           { 4, 2, PlacementRole::Ranged, "安哲拉", 'E' },
                                                           { 8, 4, PlacementRole::Healer, "夏栎", 'N' } };
    const std::map<std::string, bool> preview_forms { { "灰喉", false }, { "安哲拉", true }, { "夏栎", false } };
    const auto preview_failure =
        replacement_target_failure_key("m12", "寒檀", false, 1, { 4, 1 }, preview_field, preview_forms);
    assert(preview_failure);
    auto far_change = preview_field;
    far_change.back().col = 9;
    assert(
        replacement_target_failure_key("m12", "寒檀", false, 1, { 4, 1 }, far_change, preview_forms) ==
        preview_failure);
    auto near_change = preview_field;
    near_change[1].col = 5;
    assert(
        replacement_target_failure_key("m12", "寒檀", false, 1, { 4, 1 }, near_change, preview_forms) !=
        preview_failure);
    assert(
        replacement_target_failure_key("m12", "寒檀", true, 1, { 4, 1 }, preview_field, preview_forms) !=
        preview_failure);
    assert(!replacement_target_failure_key("m12", "寒檀", false, 1, { 4, 1 }, preview_field, {}));
    assert(!replacement_target_failure_key("m12", "寒檀", false, 1, { 3, 1 }, preview_field, preview_forms));
    [] {
        // N12 m12. Both ranged replacements lacked a green preview around
        // Greythroat, while a different receiver was usable on this board.
        const std::string egir_replacement_map = "m12#normal";
        const BoardCell greythroat_cell { 7, 3 };
        const BoardCell alternate_cell { 5, 4 };
        std::vector<GridPlacementMember> egir_replacement_field {
            { 7, 3, PlacementRole::Ranged, "灰喉", 'W' },
            { 7, 4, PlacementRole::Ranged, "空弦", 'W' },
            { 6, 4, PlacementRole::Ranged, "水月", 'E' },
            { 5, 4, PlacementRole::Ranged, "安哲拉", 'E' },
        };
        const std::map<std::string, bool> egir_replacement_forms { { "灰喉", false },
                                                                   { "空弦", false },
                                                                   { "水月", false },
                                                                   { "安哲拉", false } };
        const auto greythroat_geometry =
            replacement_receiver_geometry(greythroat_cell, egir_replacement_field, egir_replacement_forms);
        const auto alternate_geometry =
            replacement_receiver_geometry(alternate_cell, egir_replacement_field, egir_replacement_forms);
        assert(greythroat_geometry && alternate_geometry);
        const std::string greythroat_preview = egir_replacement_map + ":" + *greythroat_geometry;
        const auto ranged_placement = asst::battle::LocationType::Ranged;
        const auto melee_placement = asst::battle::LocationType::Melee;
        DeploymentPreviewRejections egir_receiver_rejections;
        const std::set<std::string> exact_egir_failures {
            replacement_target_failure_key(egir_replacement_map, "艾雅法拉", false, 1, *greythroat_geometry)
        };
        const auto egir_receiver_rejected = [&](int round,
                                                BoardCell cell,
                                                const std::string& geometry,
                                                asst::battle::LocationType type,
                                                const std::string& incoming) {
            return previously_rejected_replacement_preview(
                exact_egir_failures,
                egir_receiver_rejections,
                round,
                egir_replacement_map,
                cell,
                geometry,
                type,
                incoming,
                false,
                1);
        };
        assert(!egir_receiver_rejections.record(10, greythroat_preview, greythroat_cell, ranged_placement, "艾雅法拉"));
        assert(!egir_receiver_rejections.record(10, greythroat_preview, greythroat_cell, ranged_placement, "艾雅法拉"));
        assert(egir_receiver_rejected(10, greythroat_cell, *greythroat_geometry, ranged_placement, "艾雅法拉"));
        assert(!egir_receiver_rejected(10, greythroat_cell, *greythroat_geometry, ranged_placement, "安哲拉"));
        assert(egir_receiver_rejections.record(10, greythroat_preview, greythroat_cell, ranged_placement, "折光"));
        assert(egir_receiver_rejected(11, greythroat_cell, *greythroat_geometry, ranged_placement, "安哲拉"));
        assert(!egir_receiver_rejected(11, greythroat_cell, *greythroat_geometry, melee_placement, "风丸"));
        assert(!egir_receiver_rejected(12, greythroat_cell, *greythroat_geometry, ranged_placement, "安哲拉"));
        egir_replacement_field[1].col = 8;
        const auto new_greythroat_geometry =
            replacement_receiver_geometry(greythroat_cell, egir_replacement_field, egir_replacement_forms);
        assert(
            new_greythroat_geometry &&
            !egir_receiver_rejected(11, greythroat_cell, *new_greythroat_geometry, ranged_placement, "安哲拉"));
        const auto ignore_greythroat_preview = [&](const ReplacementMember& incoming,
                                                   const ReplacementMember& outgoing) {
            const auto& geometry = outgoing.grid_cell == greythroat_cell ? *greythroat_geometry : *alternate_geometry;
            return outgoing.grid_cell &&
                   egir_receiver_rejected(11, *outgoing.grid_cell, geometry, ranged_placement, incoming.name);
        };
        ReplacementMember greythroat_receiver { "灰喉", PlacementRole::Ranged, {}, 100, 803, 371, true };
        greythroat_receiver.grid_cell = greythroat_cell;
        ReplacementMember other_receiver { "雪猎", PlacementRole::Ranged, {}, 200, 637, 441, true };
        other_receiver.grid_cell = alternate_cell;
        const ReplacementMember andreana { "安哲拉", PlacementRole::Ranged, {}, 1000 };
        const auto blocked_fit = choose_replacement(
            "阿戈尔",
            { greythroat_receiver },
            { andreana },
            {},
            {},
            {},
            {},
            {},
            {},
            {},
            ignore_greythroat_preview);
        assert(!blocked_fit.found);
        const auto alternate_fit = choose_replacement(
            "阿戈尔",
            { greythroat_receiver, other_receiver },
            { andreana },
            {},
            {},
            {},
            {},
            {},
            {},
            {},
            ignore_greythroat_preview);
        assert(alternate_fit.found && alternate_fit.outgoing == "雪猎");
    }();
    const DeploymentStep failed_move { DeploymentStepKind::Move, "灰喉", "", { 4, 1 }, { 3, 2 }, 'E' };
    const auto green_failure = spatial_preview_failure_key("m12#normal", 13, failed_move, preview_field, preview_forms);
    assert(green_failure);
    auto turned_field = preview_field;
    turned_field[1].facing = 'N';
    assert(spatial_preview_failure_key("m12#normal", 13, failed_move, turned_field, preview_forms) == green_failure);
    assert(spatial_preview_failure_key("m12#normal", 14, failed_move, preview_field, preview_forms) != green_failure);
    assert(spatial_preview_failure_key("m12#normal", 13, failed_move, far_change, preview_forms) == green_failure);
    assert(spatial_preview_failure_key("m12#normal", 13, failed_move, near_change, preview_forms) != green_failure);
    auto moved_source = preview_field;
    moved_source[0].col = 6;
    auto moved_attempt = failed_move;
    moved_attempt.from = { 6, 1 };
    assert(spatial_preview_failure_key("m12#normal", 13, moved_attempt, moved_source, preview_forms) == green_failure);
    DeploymentSequence later_failure;
    later_failure.complete = true;
    later_failure.steps = { { DeploymentStepKind::Move, "夏栎", "", { 8, 4 }, { 9, 4 }, 'N' }, failed_move };
    int checked_steps = 0;
    assert(!spatial_sequence_admissible(later_failure, preview_field, [&](const auto& step, const auto& field) {
        ++checked_steps;
        return spatial_preview_failure_key("m12#normal", 13, step, field, preview_forms) != green_failure;
    }));
    assert(checked_steps == 2);
    assert(spatial_sequence_admissible(later_failure, preview_field, [](const auto&, const auto&) { return true; }));
    auto invalid_sequence = later_failure;
    invalid_sequence.steps.back().from = { 0, 0 };
    assert(
        !spatial_sequence_admissible(invalid_sequence, preview_field, [](const auto&, const auto&) { return true; }));
    const auto local_failure = spatial_action_failure_key("m12#normal", failed_move, preview_field, preview_forms);
    assert(local_failure);
    assert(spatial_action_failure_key("m12#normal", failed_move, far_change, preview_forms) == local_failure);
    assert(spatial_action_failure_key("m12#normal", failed_move, near_change, preview_forms) != local_failure);
    auto distant_recruits = preview_field;
    distant_recruits.push_back({ 3, 4, PlacementRole::Frontline, "野鬃", 'E' });
    distant_recruits.push_back({ 4, 4, PlacementRole::Ranged, "卡达", 'E' });
    assert(spatial_action_failure_key("m12#normal", failed_move, distant_recruits, preview_forms) == local_failure);
    assert(spatial_action_failure_key("m12#boss", failed_move, preview_field, preview_forms) != local_failure);
    auto promoted_forms = preview_forms;
    promoted_forms["灰喉"] = true;
    assert(spatial_action_failure_key("m12#normal", failed_move, preview_field, promoted_forms) != local_failure);
    auto changed_target = failed_move;
    changed_target.to = { 5, 2 };
    assert(spatial_action_failure_key("m12#normal", changed_target, preview_field, preview_forms) != local_failure);
    assert(!spatial_action_failure_key("m12#normal", failed_move, preview_field, {}));
    changed_target.from = { 4, 0 };
    assert(!spatial_action_failure_key("m12#normal", changed_target, preview_field, preview_forms));
    const DeploymentStep failed_face { DeploymentStepKind::Face, "灰喉", "", { 4, 1 }, { 4, 1 }, 'E' };
    const auto face_failure = spatial_action_failure_key("m12#normal", failed_face, preview_field, preview_forms);
    assert(face_failure && face_failure != local_failure);
    assert(spatial_action_failure_key("m12#normal", failed_face, distant_recruits, preview_forms) == face_failure);
    const auto failed_receiver = spatial_receiver_failure_key("m12#normal", failed_face, preview_field, preview_forms);
    assert(failed_receiver && failed_receiver != face_failure);
    for (char direction : std::string("SNW")) {
        auto changed_facing = failed_face;
        changed_facing.facing = direction;
        assert(spatial_action_failure_key("m12#normal", changed_facing, preview_field, preview_forms) != face_failure);
        assert(
            spatial_receiver_failure_key("m12#normal", changed_facing, preview_field, preview_forms) ==
            failed_receiver);
    }
    assert(spatial_receiver_failure_key("m12#normal", failed_face, distant_recruits, preview_forms) == failed_receiver);
    assert(spatial_receiver_failure_key("m12#normal", failed_face, near_change, preview_forms) != failed_receiver);
    assert(spatial_receiver_failure_key("m12#normal", failed_face, preview_field, promoted_forms) != failed_receiver);
    assert(spatial_receiver_failure_key("m12#boss", failed_face, preview_field, preview_forms) != failed_receiver);
    DeploymentStep rejected_drop { DeploymentStepKind::Move, "摆渡人", {}, { 8, 1 }, { 7, 1 }, 'E' };
    const auto drop_key = spatial_vacant_drop_failure_key("m01#normal", rejected_drop, false);
    assert(drop_key);
    rejected_drop.facing = 'S';
    assert(spatial_vacant_drop_failure_key("m01#normal", rejected_drop, false) == drop_key);
    assert(spatial_vacant_drop_failure_key("m01#normal", rejected_drop, true) != drop_key);
    assert(spatial_vacant_drop_failure_key("m01#boss", rejected_drop, false) != drop_key);
    rejected_drop.from = { 8, 3 };
    assert(spatial_vacant_drop_failure_key("m01#normal", rejected_drop, false) != drop_key);
    rejected_drop.kind = DeploymentStepKind::Swap;
    assert(!spatial_vacant_drop_failure_key("m01#normal", rejected_drop, false));
    DeploymentPreviewRejections boss_drops;
    const BoardCell observed_receiver { 7, 1 };
    constexpr auto ranged = asst::battle::LocationType::Ranged;
    assert(!boss_drops.record(14, "m01", observed_receiver, ranged, "折光"));
    assert(!boss_drops.record(14, "m01", observed_receiver, ranged, "折光"));
    assert(!boss_drops.rejected(14, "m01", observed_receiver, ranged));
    assert(boss_drops.record(14, "m01", observed_receiver, ranged, "艾雅法拉"));
    assert(boss_drops.rejected(14, "m01", observed_receiver, ranged));
    assert(!boss_drops.rejected(14, "m01", { 7, 2 }, ranged));
    assert(!boss_drops.rejected(14, "m01", observed_receiver, asst::battle::LocationType::Melee));
    assert(!boss_drops.rejected(14, "m09", observed_receiver, ranged));
    assert(!boss_drops.rejected(15, "m01", observed_receiver, ranged));
    // The m12 boss replay alternates between two vacant cells before
    // spending the remaining input budget on the same rejected area.
    assert(!boss_drops.record(14, "m12", { 4, 1 }, ranged, "复奏"));
    assert(!boss_drops.record(14, "m12", { 3, 1 }, ranged, "复奏"));
    assert(boss_drops.record(14, "m12", { 3, 1 }, ranged, "地灵"));
    assert(boss_drops.record(14, "m12", { 4, 1 }, ranged, "地灵"));
    assert(boss_drops.rejected(14, "m12", { 3, 1 }, ranged));
    assert(boss_drops.rejected(14, "m12", { 4, 1 }, ranged));
    assert(!boss_drops.rejected(14, "m12", { 4, 2 }, ranged));
    const std::vector<ReplacementMember> transition_board {
        { "艾丝黛尔", PlacementRole::Frontline, { "萨尔贡" }, 500, 800, 235, true },
        { "泡泡", PlacementRole::Frontline, { "萨尔贡" }, 500, 880, 437, true },
        { "野鬃", PlacementRole::Frontline, { "卡西米尔" }, 120, 720, 235, true },
        { "野鬃", PlacementRole::Frontline, { "卡西米尔" }, 120, 720, 437, true },
        { "卡达", PlacementRole::Ranged, { "奥术" }, 300, 640, 300, true },
        { "褐果", PlacementRole::Healer, { "聚合" }, 300, 640, 370, true }
    };
    const auto activate_sargon =
        choose_replacement("萨尔贡", transition_board, { { "森蚺", PlacementRole::Frontline, { "萨尔贡" }, 1400 } });
    assert(activate_sargon.found && activate_sargon.incoming == "森蚺" && activate_sargon.outgoing == "野鬃");
    assert(is_strategy_core("band_mech", "“暴躁铁皮”"));
    assert(!is_strategy_core("band_mech", "森蚺"));
    assert(!is_strategy_core("band_cooperation", "“暴躁铁皮”"));
    auto core_field = transition_board;
    for (auto& member : core_field) {
        member.replaceable = false;
    }
    core_field[2].name = "“暴躁铁皮”";
    core_field[2].replaceable = true;
    core_field[2].strategy_core = true;
    const ReplacementMember faction_relay { "深巡", PlacementRole::Frontline, { "阿戈尔" }, 30'000 };
    assert(!choose_replacement("阿戈尔", core_field, { faction_relay }).found);
    auto missing_core_field = core_field;
    missing_core_field[2].name = "过渡干员";
    missing_core_field[2].strategy_core = false;
    auto missing_core = core_field[2];
    missing_core.value = 0;
    const auto restored_core = choose_replacement("阿戈尔", missing_core_field, { faction_relay, missing_core });
    assert(restored_core.found && restored_core.incoming == "“暴躁铁皮”" && restored_core.restores_strategy_core);
    assert(restored_core.improvement < 0); // Foundation restoration is not a fabricated positive faction score.
    missing_core_field[2].reliable_blocker = false;
    missing_core.reliable_blocker = false;
    // A strategy label cannot bypass the route-preservation constraint.
    auto sole_core_route = core_field;
    sole_core_route[2].strategy_core = false;
    sole_core_route[2].name = "唯一阻挡者";
    for (auto& member : sole_core_route) {
        member.route_membership_registered = true;
        member.terrain_routes.clear();
    }
    sole_core_route[2].terrain_routes = { "special" };
    assert(!choose_replacement("阿戈尔", sole_core_route, { missing_core }).found);
    auto rear_guard_board = transition_board;
    for (auto& member : rear_guard_board) {
        member.replaceable = false;
    }
    rear_guard_board.push_back({ "圣聆初雪", PlacementRole::Ranged, {}, 100, 471, 368, true });
    const std::vector<ReplacementMember> spare_guards { { "杰克", PlacementRole::Frontline, {}, 9000 } };
    assert(!choose_replacement("萨尔贡", rear_guard_board, spare_guards).found);
    rear_guard_board.back().route_membership_registered = true;
    assert(!choose_replacement("萨尔贡", rear_guard_board, spare_guards).found);
    rear_guard_board.back().terrain_routes = { "upper" };
    assert(choose_replacement("萨尔贡", rear_guard_board, spare_guards).found);
    auto elite_transition = transition_board;
    for (auto& member : elite_transition) {
        member.replaceable = false;
    }
    elite_transition[2].name = "杰克";
    elite_transition[2].value += 350;
    elite_transition[2].replaceable = replacement_outgoing_identity_trackable({ 1, true, true }, 1);
    const auto replace_elite =
        choose_replacement("萨尔贡", elite_transition, { { "森蚺", PlacementRole::Frontline, { "萨尔贡" }, 1400 } });
    assert(replace_elite.found && replace_elite.outgoing == "杰克" && replace_elite.incoming == "森蚺");
    elite_transition[2].replaceable = replacement_outgoing_identity_trackable(legacy_unknown_elite_copies, 2);
    assert(!choose_replacement("萨尔贡", elite_transition, { { "森蚺", PlacementRole::Frontline, { "萨尔贡" }, 1400 } })
                .found);
    auto copy_board = elite_transition;
    copy_board[2].replaceable = true;
    ReplacementMember qiubai_clone { "仇白", PlacementRole::Frontline, { "炎" }, 6000 };
    auto existing_qiubai = qiubai_clone;
    existing_qiubai.x = 536;
    existing_qiubai.y = 425;
    copy_board.push_back(existing_qiubai);
    assert(!choose_replacement("炎", copy_board, { qiubai_clone }).found);
    qiubai_clone.repeated_body_value = 830;
    copy_board.back().repeated_body_value = 830;
    const auto copy_swap = choose_replacement("炎", copy_board, { qiubai_clone });
    assert(copy_swap.found && copy_swap.incoming == "仇白" && copy_swap.outgoing == "杰克");
    assert(replacement_primary_members(copy_board, "炎") == 1);
    copy_board[2] = qiubai_clone;
    assert(replacement_primary_members(copy_board, "炎") == 1);
    const auto alternate_target = choose_replacement(
        "萨尔贡",
        transition_board,
        { { "森蚺", PlacementRole::Frontline, { "萨尔贡" }, 1400 } },
        { { activate_sargon.incoming, activate_sargon.outgoing, activate_sargon.x, activate_sargon.y } });
    assert(
        alternate_target.found && (alternate_target.x != activate_sargon.x || alternate_target.y != activate_sargon.y));
    const ReplacementMember lappland { "拉普兰德", PlacementRole::Ranged, {}, 100, 797, 234, true };
    ReplacementMember ferryman { "摆渡人", PlacementRole::Ranged, {}, 300, 798, 235, true };
    const auto first_exchange = choose_replacement("维多利亚", { lappland }, { ferryman });
    assert(first_exchange.found && first_exchange.incoming == "摆渡人");
    ferryman.value = 50;
    auto improved_lappland = lappland;
    improved_lappland.value = 800;
    const ReplacementMember meteorite { "陨星", PlacementRole::Ranged, {}, 700 };
    const std::set<ReplacementLineup> visited { replacement_lineup_identity({ lappland }),
                                                replacement_lineup_identity({ ferryman }) };
    assert(choose_replacement("维多利亚", { ferryman }, { improved_lappland }).found);
    assert(!choose_replacement("维多利亚", { ferryman }, { improved_lappland }, {}, {}, visited).found);
    const auto fresh_exchange =
        choose_replacement("维多利亚", { ferryman }, { improved_lappland, meteorite }, {}, {}, visited);
    assert(fresh_exchange.found && fresh_exchange.incoming == "陨星");
    const ReplacementMember cantabile { "晓歌", PlacementRole::Ranged, {}, 800, 890, 235 };
    const std::vector<ReplacementMember> changed_lineup { ferryman, cantabile };
    const std::set<ReplacementLineup> earlier_lineup { replacement_lineup_identity({ lappland, meteorite }) };
    auto returning_lappland = lappland;
    returning_lappland.value = ferryman.value + ReplacementTierValue;
    assert(choose_replacement("维多利亚", changed_lineup, { returning_lappland }).found);
    assert(!choose_replacement("维多利亚", changed_lineup, { returning_lappland }, {}, {}, earlier_lineup).found);
    assert(choose_replacement("维多利亚", changed_lineup, { improved_lappland }, {}, {}, earlier_lineup).found);
    returning_lappland.strategy_core = true;
    returning_lappland.value = ferryman.value;
    assert(choose_replacement("维多利亚", changed_lineup, { returning_lappland }, {}, {}, earlier_lineup)
               .restores_strategy_core);
    // D6 R8: Iberia fielded Sea Mist, changed another slot, then replaced Sea Mist
    // with the Ferryman for +120. The new roster did not match an earlier lineup.
    ReplacementMember sea_mist { "海沫", PlacementRole::Ranged, { "伊比利亚" }, 600, 727, 365, true };
    ReplacementMember lower_guard { "旅骨", PlacementRole::Frontline, { "伊比利亚" }, 400, 803, 365 };
    sea_mist.grid_cell = BoardCell { 6, 4 };
    sea_mist.route_membership_registered = true;
    lower_guard.grid_cell = BoardCell { 7, 4 };
    lower_guard.route_membership_registered = true;
    lower_guard.terrain_routes = { "lower" };
    const ReplacementMember indigo { "深靛", PlacementRole::Ranged, { "伊比利亚" }, 500 };
    const std::vector<ReplacementMember> iberia_round_eight { sea_mist, lower_guard, indigo, cantabile };
    const std::set<ReplacementLineup> before_sea_mist { replacement_lineup_identity(
                                                            { lappland, lower_guard, indigo, meteorite }),
                                                        replacement_lineup_identity(iberia_round_eight) };
    auto iberia_ferryman = ferryman;
    iberia_ferryman.pacts = { "伊比利亚" };
    iberia_ferryman.value = sea_mist.value + ReplacementTierValue;
    assert(choose_replacement("伊比利亚", iberia_round_eight, { iberia_ferryman }).improvement == ReplacementTierValue);
    assert(!choose_replacement("伊比利亚", iberia_round_eight, { iberia_ferryman }, {}, {}, before_sea_mist).found);
    const std::vector<BoardCell> iberia_boss_opening { { 9, 4 } };
    assert(choose_replacement(
               "伊比利亚",
               iberia_round_eight,
               { iberia_ferryman },
               {},
               {},
               before_sea_mist,
               {},
               {},
               { iberia_boss_opening, {} })
               .found);
    ++iberia_ferryman.value;
    assert(choose_replacement("伊比利亚", iberia_round_eight, { iberia_ferryman }, {}, {}, before_sea_mist).found);
    ReplacementMember new_healer { "瑰盐",
                                   PlacementRole::Healer,
                                   { "伊比利亚" },
                                   sea_mist.value + ReplacementTierValue };
    new_healer.healer_range = { { 1, 0 } };
    const auto score_healer = [&](const auto& lineup) {
        return std::ranges::any_of(lineup, [&](const auto& member) { return member.name == new_healer.name; })
                   ? ReplacementTierValue
                   : 0;
    };
    const auto covers_first_blocker =
        choose_replacement("伊比利亚", iberia_round_eight, { new_healer }, {}, score_healer, before_sea_mist);
    assert(covers_first_blocker.heals_frontline && covers_first_blocker.improvement == ReplacementTierValue);

    // D4 R11: the same unpromoted pair repeatedly traded across different cells
    // with the same +440 gain even though intervening swaps changed the lineup.
    ReplacementMember weedy_replacement { "温蒂", PlacementRole::Ranged, {}, 100, 888, 367, true };
    ReplacementMember quercus_replacement { "夏栎", PlacementRole::Ranged, {}, 540 };
    weedy_replacement.single_elite_form = quercus_replacement.single_elite_form = false;
    const auto old_exchange = replacement_exchange("伊比利亚", quercus_replacement, weedy_replacement);
    assert(old_exchange);
    const auto before_quercus = choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement });
    assert(before_quercus.found && before_quercus.improvement == 440);
    const ReplacementHistory acted { { *old_exchange, before_quercus.improvement } };
    weedy_replacement.x = 557;
    weedy_replacement.y = 300;
    const ReplacementMember ash { "灰喉", PlacementRole::Ranged, {}, 400 };
    const auto prefer_fresh =
        choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement, ash }, {}, {}, {}, {}, acted);
    assert(prefer_fresh.found && prefer_fresh.incoming == "灰喉");
    assert(
        !choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement }, {}, {}, {}, {}, acted).found);
    // N12 R11 returned the same Star Source after other same-round exchanges.
    ReplacementMember star_source { "星源", PlacementRole::Ranged, {}, 1280, 700, 290, true };
    ReplacementMember nymph_replacement { "妮芙", PlacementRole::Ranged, {}, 2960, 700, 290, true };
    star_source.single_elite_form = nymph_replacement.single_elite_form = false;
    const auto original_exchange = replacement_exchange("乌萨斯", nymph_replacement, star_source);
    assert(original_exchange);
    assert(choose_replacement("乌萨斯", { star_source }, { nymph_replacement }).improvement == 1680);
    const ReplacementHistory ursus_round { { *original_exchange, 1680 } };
    star_source.value = 3680;
    assert(choose_replacement("乌萨斯", { nymph_replacement }, { star_source }).improvement == 720);
    assert(!choose_replacement("乌萨斯", { nymph_replacement }, { star_source }, {}, {}, {}, {}, ursus_round).found);
    star_source.value = 5000;
    assert(choose_replacement("乌萨斯", { nymph_replacement }, { star_source }, {}, {}, {}, {}, ursus_round).found);
    quercus_replacement.single_elite_form = true;
    assert(choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement }, {}, {}, {}, {}, acted).found);
    quercus_replacement.single_elite_form =
        std::nullopt; // A legitimate separate copy may still replace another member.
    assert(choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement }, {}, {}, {}, {}, acted).found);
    quercus_replacement.single_elite_form = false;
    quercus_replacement.value += 350;
    assert(choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement }, {}, {}, {}, {}, acted).found);
    quercus_replacement.value -= 350;
    quercus_replacement.strategy_core = true;
    assert(choose_replacement("伊比利亚", { weedy_replacement }, { quercus_replacement }, {}, {}, {}, {}, acted)
               .restores_strategy_core);
    quercus_replacement.strategy_core = false;
    quercus_replacement.pacts = { "伊比利亚" };
    const std::vector<ReplacementMember> almost_active {
        weedy_replacement,
        { "海沫", PlacementRole::Frontline, { "伊比利亚" }, 800, 560, 265 },
        { "深靛", PlacementRole::Ranged, { "伊比利亚" }, 800, 550, 290 }
    };
    assert(choose_replacement(
               "伊比利亚",
               almost_active,
               { quercus_replacement },
               {},
               {},
               {},
               {},
               { { *old_exchange, 99'999 } })
               .found);

    auto activated_board = transition_board;
    activated_board[2] = { "森蚺", PlacementRole::Frontline, { "萨尔贡" }, 1400, 720, 235, true };
    activated_board[0].replaceable = activated_board[1].replaceable = true;
    for (size_t index = 2; index < activated_board.size(); ++index) {
        activated_board[index].replaceable = false;
    }
    assert(!choose_replacement("萨尔贡", activated_board, { { "主输出", PlacementRole::Ranged, { "其他阵营" }, 9000 } })
                .found);
    const std::vector<ReplacementMember> dusk_lineup {
        { "卡达", PlacementRole::Ranged, { "奥术" }, 0, 740, 235, true },
        { "黍", PlacementRole::Frontline, { "炎", "远见" }, 0, 800, 235, true },
        { "余", PlacementRole::Frontline, { "炎", "坚守" }, 0, 870, 235, false }
    };
    const std::vector<ReplacementMember> dusk { { "夕", PlacementRole::Ranged, { "炎", "奥术" }, 0 } };
    const auto evaluate_dusk = [](const auto& lineup) {
        if (std::ranges::none_of(lineup, [](const auto& member) { return member.name == "夕"; })) {
            return 0;
        }
        return std::ranges::any_of(lineup, [](const auto& member) { return member.name == "黍"; }) ? 1000 : 1500;
    };
    assert(choose_replacement("炎", dusk_lineup, dusk, {}, evaluate_dusk).outgoing == "卡达");
    assert(choose_replacement("炎", dusk_lineup, dusk, {}, evaluate_dusk, {}, { "奥术" }).outgoing == "黍");
    const std::set<std::tuple<std::string, int, int>> rejected_dusk_receivers { { "卡达", 740, 235 } };
    assert(choose_replacement("炎", dusk_lineup, dusk, {}, evaluate_dusk, {}, {}, {}, {}, rejected_dusk_receivers)
               .outgoing == "卡达"); // Completing the active roster condition takes precedence.
    assert(choose_replacement("奥术", dusk_lineup, dusk, {}, evaluate_dusk, {}, {}, {}, {}, rejected_dusk_receivers)
               .outgoing == "黍");
    const std::set<std::tuple<std::string, std::string, int, int>> blocked_dusk_exchange { { "夕", "黍", 800, 235 } };
    assert(choose_replacement(
               "奥术", dusk_lineup, dusk, blocked_dusk_exchange, evaluate_dusk, {}, {}, {}, {}, rejected_dusk_receivers)
               .outgoing == "卡达");
    const std::vector<ReplacementMember> two_blockers {
        { "上路", PlacementRole::Frontline, { "萨尔贡" }, 100, 800, 235, true },
        { "下路", PlacementRole::Frontline, { "萨尔贡" }, 100, 800, 437, true }
    };
    // The m05 road bends through (7,3). Both R6 Jack positions intercept it;
    // route evidence must permit replacing one while another remains.
    std::vector<ReplacementMember> route_replacement {
        { "烈夏", PlacementRole::Frontline, { "乌萨斯" }, 100, 719, 229, false },
        { "杰克", PlacementRole::Frontline, {}, 100, 814, 373, true },
        { "杰克", PlacementRole::Frontline, {}, 100, 982, 437, true },
        { "真理", PlacementRole::Ranged, { "乌萨斯" }, 600, 722, 299, false }
    };
    const auto city_route = terrain_layout_model("m05");
    {
        // N12 m05 round 13: the east-facing loopshooter can cover the
        // only cell between the southern entrance and the frontline.
        assert(city_route);
        const auto lane = std::ranges::find(city_route->lanes, "terrain-entry-54", &DeploymentLane::id);
        assert(lane != city_route->lanes.end());
        assert(lane->path[0] == BoardCell(10, 4) && lane->path[1] == BoardCell(9, 4));
        const auto blocker_stats = season_combat_stats("凯瑟琳", false);
        const auto shooter_stats = season_combat_stats("水灯心", false);
        assert(blocker_stats && shooter_stats);
        DeploymentUnit blocker { "凯瑟琳", { 9, 4 }, 'E',         blocker_stats->block_count, true, false, false,
                                 true,     {},       { { 9, 4 } } };
        blocker.movable = false;
        DeploymentUnit shooter { "水灯心", { 7, 3 }, 'E', 0, false, true, false, true, {}, { { 7, 3 } } };
        shooter.local_range.assign(shooter_stats->basic_range.begin(), shooter_stats->basic_range.end());
        const auto visible = review_deployment({ blocker, shooter }, { *lane }, city_route->buildable);
        assert(visible.complete && !visible.static_constraints_met);
        const auto& approach = visible.lanes.front();
        assert(approach.available_approach_cells == 1 && approach.required_approach_cells == 2);
        assert(approach.covered_approach_cells == 1 && approach.damage_support == std::vector { shooter.id });

        shooter.facing = 'W';
        const auto facing_gap = review_deployment({ blocker, shooter }, { *lane }, city_route->buildable);
        assert(facing_gap.lanes.front().available_approach_cells == 1);
        assert(facing_gap.lanes.front().covered_approach_cells == 0);
        const auto repair =
            propose_deployment({ blocker, shooter }, { *lane }, city_route->buildable, 64, {}, {}, {}, {}, 1);
        assert(repair.improved && repair.score_improvement > 0);
        assert(repair.units.back().facing == 'E' && repair.units.front().cell == blocker.cell);
    }
    assert(city_route);
    assert(register_replacement_routes(
        route_replacement,
        { { 6, 1, PlacementRole::Frontline, "烈夏" },
          { 7, 3, PlacementRole::Frontline, "杰克" },
          { 9, 4, PlacementRole::Frontline, "杰克" },
          { 6, 2, PlacementRole::Ranged, "真理" } },
        city_route->lanes));
    assert(route_replacement[1].terrain_routes.size() == 2);
    assert(route_replacement[2].terrain_routes.size() == 2);
    const auto keep_interceptor =
        choose_replacement("乌萨斯", route_replacement, { { "灰喉", PlacementRole::Ranged, { "乌萨斯" }, 1500 } });
    assert(keep_interceptor.found && keep_interceptor.x == 814 && keep_interceptor.y == 373);
    // Counterexample: a guard on a buildable fence does not secure the road,
    // even when perspective puts both guards in the same screen-height band.
    std::vector<ReplacementMember> fence_replacement {
        { "围栏近卫", PlacementRole::Frontline, { "乌萨斯" }, 100, 800, 360, false },
        { "通路近卫", PlacementRole::Frontline, {}, 100, 900, 420, true },
        { "真理", PlacementRole::Ranged, { "乌萨斯" }, 600, 600, 320, false }
    };
    assert(register_replacement_routes(
        fence_replacement,
        { { 6, 2, PlacementRole::Frontline, "围栏近卫" },
          { 9, 4, PlacementRole::Frontline, "通路近卫" },
          { 4, 2, PlacementRole::Ranged, "真理" } },
        city_route->lanes));
    assert(fence_replacement[0].terrain_routes.empty());
    assert(!choose_replacement("乌萨斯", fence_replacement, { { "灰喉", PlacementRole::Ranged, { "乌萨斯" }, 15'000 } })
                .found);
    // A real guard can inherit the same interception cell.
    assert(choose_replacement(
               "乌萨斯",
               fence_replacement,
               { { "凛御银灰", PlacementRole::Frontline, { "乌萨斯" }, 1500 } })
               .found);
    const auto harold_stats = season_combat_stats("哈洛德", false);
    assert(harold_stats);
    ReplacementMember harold_candidate { "哈洛德", PlacementRole::Healer, { "维多利亚" }, 240 };
    harold_candidate.healer_range.assign(harold_stats->basic_range.begin(), harold_stats->basic_range.end());
    std::vector<ReplacementMember> healable_road {
        { "拉普兰德", PlacementRole::Frontline, { "叙拉古" }, 500, 850, 295, true },
        { "伺夜", PlacementRole::Ranged, { "叙拉古" }, 500, 765, 222, false },
        { "奥斯塔", PlacementRole::Ranged, { "叙拉古" }, 500, 765, 365, false },
        { "空弦", PlacementRole::Ranged, {}, 320, 727, 295, true },
        { "黑键", PlacementRole::Ranged, {}, 80, 430, 420, true }
    };
    assert(register_replacement_routes(
        healable_road,
        { { 8, 2, PlacementRole::Frontline, "拉普兰德" },
          { 7, 1, PlacementRole::Ranged, "伺夜" },
          { 7, 3, PlacementRole::Ranged, "奥斯塔" },
          { 7, 2, PlacementRole::Ranged, "空弦" },
          { 2, 4, PlacementRole::Ranged, "黑键" } },
        { { "main", { { 9, 2 }, { 8, 2 }, { 7, 2 }, { 6, 2 }, { 5, 2 } } } }));
    const auto harold_swap = choose_replacement("叙拉古", healable_road, { harold_candidate });
    assert(harold_swap.found && harold_swap.heals_frontline && harold_swap.outgoing == "空弦");
    healable_road.front().accepts_direct_healing = false;
    assert(!choose_replacement("叙拉古", healable_road, { harold_candidate }).found);
    healable_road.front().accepts_direct_healing = true;
    const auto blocked_healer_slot = choose_replacement(
        "叙拉古", healable_road, { harold_candidate }, { { "哈洛德", "空弦", 727, 295 } });
    assert(!blocked_healer_slot.found);
    assert(!register_replacement_routes(healable_road, {}, {}));
    const auto unknown_healer_geometry = choose_replacement("叙拉古", healable_road, { harold_candidate });
    assert(unknown_healer_geometry.found && !unknown_healer_geometry.heals_frontline);
    {
        // N12 m03 R6 changed Graythroat to Jackie for a 1200-point lineup gain.
        // The later drone wave exposed the cost of losing the only fast-shot sniper.
        std::vector<ReplacementMember> field {
            { "灰喉", PlacementRole::Ranged, { "精准" }, 120, 637, 368, true },
            { "折桠", PlacementRole::Frontline, { "乌萨斯" }, 500, 720, 368, false },
            { "烈夏", PlacementRole::Frontline, { "乌萨斯" }, 500, 720, 438, false },
            { "赫拉格", PlacementRole::Frontline, { "乌萨斯" }, 500, 553, 438, false },
            { "伊桑", PlacementRole::Ranged, { "突袭" }, 500, 637, 439, false },
            { "卡达", PlacementRole::Ranged, { "奥术" }, 500, 800, 300, false },
        };
        const auto drone_map = terrain_layout_model("m03");
        assert(drone_map);
        assert(register_replacement_routes(
            field,
            { { 5, 3, PlacementRole::Ranged, "灰喉" },
              { 6, 3, PlacementRole::Frontline, "折桠" },
              { 6, 4, PlacementRole::Frontline, "烈夏" },
              { 4, 4, PlacementRole::Frontline, "赫拉格" },
              { 5, 4, PlacementRole::Ranged, "伊桑" },
              { 7, 2, PlacementRole::Ranged, "卡达" } },
            active_preparation_lanes(*drone_map, 6),
            "m03"));
        ReplacementMember jack { "杰克", PlacementRole::Frontline, { "突袭" }, 1320 };
        assert(choose_replacement("乌萨斯", field, { jack }).found);
        field.front().prioritizes_airborne = true;
        assert(!choose_replacement("乌萨斯", field, { jack }).found);
        const std::array<BoardCell, 1> boss_cells { BoardCell { 10, 3 } };
        assert(choose_replacement("乌萨斯", field, { jack }, {}, {}, {}, {}, {}, { boss_cells, {} }).found);
        jack.value += 750;
        assert(choose_replacement("乌萨斯", field, { jack }).found);
    }
    {
        const std::vector<ReplacementMember> field { { .name = "寒檀",
                                                       .role = PlacementRole::Ranged,
                                                       .x = 637,
                                                       .y = 438,
                                                       .replaceable = true,
                                                       .route_membership_registered = true,
                                                       .grid_cell = BoardCell { 5, 4 },
                                                       .facing = 'W' } };
        const std::vector<ReplacementMember> bench {
            { .name = "复奏", .role = PlacementRole::Ranged, .single_elite_form = false }
        };
        const auto score = [](const auto& lineup) -> std::optional<int> {
            if (lineup.front().name == "寒檀") {
                return 1000;
            }
            return lineup.front().facing == 'E' ? std::optional(4720) : std::nullopt;
        };
        assert(!choose_replacement("叙拉古", field, bench, {}, score).found);
        const auto aimed =
            choose_replacement("叙拉古", field, bench, {}, score, {}, {}, {}, {}, {}, {}, false, {}, true);
        assert(aimed.found && aimed.lineup_facing == 'E' && aimed.improvement == 3720);
    }
    // M03 R9: a ground ambusher cannot inherit Greyy's high tile. The
    // ground tile directly ahead of Archetto also has existing growth value.
    std::vector<ReplacementMember> precision_replacement {
        { "空弦", PlacementRole::Ranged, { "精准" }, 1000, 552, 438, true },
        { "雪猎", PlacementRole::Ranged, { "精准" }, 100, 637, 438, true },
        { "承曦格雷伊", PlacementRole::Ranged, { "精准" }, 0, 871, 300, true },
        { "摆渡人", PlacementRole::Ranged, {}, 320, 637, 365, true },
        { "伺夜", PlacementRole::Ranged, { "精准" }, 1000, 871, 367, true }
    };
    const auto precision_terrain = terrain_layout_model("m03");
    assert(
        precision_terrain && register_replacement_routes(
                                 precision_replacement,
                                 { { 4, 4, PlacementRole::Ranged, "空弦", 'E' },
                                   { 5, 4, PlacementRole::Ranged, "雪猎", 'E' },
                                   { 8, 2, PlacementRole::Ranged, "承曦格雷伊", 'W' },
                                   { 5, 3, PlacementRole::Ranged, "摆渡人", 'E' },
                                   { 8, 3, PlacementRole::Ranged, "伺夜", 'W' } },
                                 precision_terrain->lanes,
                                 "m03"));
    assert(precision_replacement[2].ranged_only_cell && !precision_replacement[1].ranged_only_cell);
    ReplacementMember ethan { "伊桑", PlacementRole::Ranged, {}, 900 };
    const auto body_value = [](const auto& lineup) {
        int value = 0;
        for (const auto& member : lineup) {
            value += member.value;
        }
        return value;
    };
    const auto unrestricted_terrain = choose_replacement("精准", precision_replacement, { ethan }, {}, body_value);
    assert(unrestricted_terrain.found && unrestricted_terrain.outgoing == "承曦格雷伊");
    ethan.melee_only = true;
    const auto terrain_safe = choose_replacement("精准", precision_replacement, { ethan }, {}, body_value);
    assert(terrain_safe.found && terrain_safe.outgoing == "雪猎");
    const auto growth_value = [&](const auto& lineup) {
        return body_value(lineup) + replacement_preparation_adjacency_value(lineup, "精准", {});
    };
    assert(replacement_preparation_adjacency_value(precision_replacement, "精准", {}) > 0);
    const auto retains_adjacency = choose_replacement("精准", precision_replacement, { ethan }, {}, growth_value);
    assert(retains_adjacency.found && retains_adjacency.outgoing == "摆渡人");
    precision_replacement.front().facing = '\0';
    assert(replacement_preparation_adjacency_value(precision_replacement, "精准", {}) == 0);

    {
        ReplacementMember old { "过渡射手", PlacementRole::Ranged, { "远见" }, 0, 430, 380, true };
        ReplacementMember bridge { "暂上射手", PlacementRole::Ranged, { "远见" }, 200 };
        ReplacementMember final { "最终射手", PlacementRole::Ranged, {}, 600 };
        old.grid_cell = BoardCell { 2, 4 };
        old.route_membership_registered = true;
        old.single_elite_form = false;
        bridge.single_elite_form = false;
        final.single_elite_form = true;
        const std::vector<ReplacementMember> field { old };
        const std::vector<ReplacementMember> bench { bridge, final };
        const std::set<ReplacementLineup> visited { replacement_lineup_identity(field) };
        std::set<std::tuple<std::string, std::string, int, int>> blocked;
        const auto choose = [&](const auto& lineup, const auto& available, const auto& seen) {
            return choose_replacement("维多利亚", lineup, available, blocked, body_value, seen);
        };
        const auto first = choose(field, bench, visited);
        assert(first.found && first.incoming == bridge.name);
        const auto shorter = skip_temporary_replacement(first, field, bench, visited, 2, choose);
        assert(shorter && shorter->incoming == final.name && shorter->outgoing == old.name);
        assert(!skip_temporary_replacement(first, field, bench, visited, 1, choose));
        blocked.emplace(final.name, old.name, old.x, old.y);
        assert(!skip_temporary_replacement(first, field, bench, visited, 2, choose));
        auto unknown = bench;
        unknown.front().single_elite_form.reset();
        assert(!skip_temporary_replacement(first, field, unknown, visited, 2, choose));
    }

    {
        // N12 m04 R9 put an initial Nearl into Fang's cell while the other
        // initial Nearl stayed fielded. Roberta then took the same receiver.
        ReplacementMember original { "历阵锐枪芬", PlacementRole::Frontline, {}, 0, 555, 367, true };
        original.grid_cell = BoardCell { 4, 3 };
        original.route_membership_registered = true;
        original.single_elite_form = false;
        ReplacementMember reserve { "瑕光", PlacementRole::Frontline };
        reserve.homogeneous_unequipped_copies = 2;
        auto fielded_copy = reserve;
        fielded_copy.x = 719;
        fielded_copy.y = 300;
        fielded_copy.grid_cell = BoardCell { 6, 2 };
        fielded_copy.route_membership_registered = true;
        ReplacementMember final { "罗比菈塔", PlacementRole::Ranged };
        final.single_elite_form = false;
        const std::vector<ReplacementMember> field { original, fielded_copy };
        const std::set<ReplacementLineup> visited { replacement_lineup_identity(field) };
        const ReplacementChoice first { true, reserve.name, original.name, original.x, original.y, 1040 };
        const auto estimate = [&](const auto& lineup) {
            const auto& receiver = lineup.front().name;
            return receiver == final.name ? 1400 : receiver == reserve.name ? 1040 : 0;
        };
        const auto choose = [&](const auto& lineup, const auto& available, const auto& seen) {
            return choose_replacement("卡西米尔", lineup, available, {}, estimate, seen);
        };
        const auto shorter = skip_temporary_replacement(first, field, { reserve, final }, visited, 2, choose);
        assert(shorter && shorter->incoming == final.name && shorter->outgoing == original.name);
        reserve.homogeneous_unequipped_copies = 3;
        assert(!skip_temporary_replacement(first, field, { reserve, final }, visited, 2, choose));
        reserve.homogeneous_unequipped_copies = 0;
        assert(!skip_temporary_replacement(first, field, { reserve, final }, visited, 2, choose));
    }

    {
        ReplacementMember old { "过渡射手", PlacementRole::Ranged, {}, 0, 430, 380, true };
        ReplacementMember support { "过渡辅助", PlacementRole::Ranged, {}, 0, 620, 300, true };
        ReplacementMember bridge { "暂上射手", PlacementRole::Ranged, {}, 0 };
        ReplacementMember final { "最终射手", PlacementRole::Ranged, {}, 0 };
        ReplacementMember synergy { "成型辅助", PlacementRole::Ranged, {}, 0 };
        old.grid_cell = BoardCell { 2, 4 };
        support.grid_cell = BoardCell { 4, 3 };
        old.route_membership_registered = support.route_membership_registered = true;
        old.single_elite_form = support.single_elite_form = false;
        bridge.single_elite_form = final.single_elite_form = synergy.single_elite_form = true;
        const std::vector<ReplacementMember> field { old, support };
        const std::vector<ReplacementMember> bench { bridge, final, synergy };
        const std::set<ReplacementLineup> visited { replacement_lineup_identity(field) };
        auto context_value = [&](const auto& lineup) {
            const auto& a = lineup.front().name;
            const auto& b = lineup.back().name;
            if (b != support.name && b != synergy.name) {
                return -5000;
            }
            const bool supported = b == synergy.name;
            if (a == bridge.name) {
                return supported ? 4800 : 4000;
            }
            if (a == final.name) {
                return supported ? 6000 : 0;
            }
            return a == old.name && supported ? 800 : 0;
        };
        const auto choose = [&](const auto& lineup, const auto& available, const auto& seen) {
            return choose_replacement("维多利亚", lineup, available, {}, context_value, seen);
        };
        const auto first = choose(field, bench, visited);
        assert(first.found && first.incoming == bridge.name && first.outgoing == old.name);
        assert(!skip_temporary_replacement(first, field, bench, visited, 2, choose));
        const auto earlier = skip_temporary_replacement(first, field, bench, visited, 3, choose);
        assert(earlier && earlier->incoming == synergy.name && earlier->outgoing == support.name);
        auto after = field;
        after.back() = replacement_member_at(synergy, support);
        after.back().replaceable = true;
        auto past = visited;
        past.insert(replacement_lineup_identity(after));
        const std::vector<ReplacementMember> remaining { bridge, final };
        const auto next = choose(after, remaining, past);
        assert(next.found && next.incoming == final.name && next.outgoing == old.name);
    }

    {
        const auto field_member = [](std::string name, const int x, const int col) {
            ReplacementMember member { std::move(name), PlacementRole::Ranged, {}, 0, x, 380, true };
            member.grid_cell = BoardCell { col, 4 };
            member.route_membership_registered = true;
            member.single_elite_form = false;
            return member;
        };
        const auto reserve_member = [](std::string name) {
            ReplacementMember member { std::move(name), PlacementRole::Ranged };
            member.single_elite_form = true;
            return member;
        };
        const auto original = field_member("过渡射手", 430, 2);
        const auto first_support = field_member("过渡辅助", 510, 3);
        const auto second_support = field_member("过渡狙击", 590, 4);
        const auto temporary = reserve_member("暂上射手");
        const auto final = reserve_member("最终射手");
        const auto utility = reserve_member("成型辅助");
        const auto support = reserve_member("成型狙击");
        const std::vector field { original, first_support, second_support };
        const std::vector bench { temporary, final, utility, support };
        const std::set<ReplacementLineup> visited { replacement_lineup_identity(field) };
        bool utility_requires_temporary = false;
        const auto value = [&](const auto& lineup) {
            const auto& damage = lineup[0].name;
            const auto& buff = lineup[1].name;
            const auto& cover = lineup[2].name;
            if ((damage != original.name && damage != temporary.name && damage != final.name) ||
                (buff != first_support.name && buff != utility.name) ||
                (cover != second_support.name && cover != support.name)) {
                return -5000;
            }
            const bool has_utility = buff == utility.name;
            const bool has_support = cover == support.name;
            const int utility_gain = has_utility && (!utility_requires_temporary || damage != original.name) ? 1500 : 0;
            const int base = utility_gain + (has_support ? 900 : 0);
            if (damage == temporary.name) {
                return base + 2200;
            }
            if (damage == final.name) {
                return has_utility && has_support ? base + 3300 : -5000;
            }
            return base;
        };
        const auto choose = [&](const auto& lineup, const auto& available, const auto& seen) {
            return choose_replacement("叙拉古", lineup, available, {}, value, seen);
        };
        const auto first = choose(field, bench, visited);
        assert(first.found && first.incoming == temporary.name && first.outgoing == original.name);
        assert(!skip_temporary_replacement(first, field, bench, visited, 3, choose));
        const auto shorter = skip_temporary_replacement(first, field, bench, visited, 4, choose);
        assert(shorter && shorter->incoming == utility.name && shorter->outgoing == first_support.name);
        utility_requires_temporary = true;
        assert(!skip_temporary_replacement(first, field, bench, visited, 4, choose));
    }

    auto duplicate_field = precision_replacement;
    auto duplicate = duplicate_field[1];
    duplicate.x = 721;
    duplicate.grid_cell = BoardCell { 6, 4 };
    duplicate.facing = 'W';
    duplicate_field.push_back(duplicate);
    const ReplacementChoice replace_one_copy { true, "空弦", "雪猎", 637, 438 };
    const auto replacement_geometry = replacement_growth_geometry(duplicate_field, replace_one_copy);
    assert(replacement_geometry && replacement_geometry->outgoing_index == 1);
    assert(replacement_geometry->receiver.col == 5 && replacement_geometry->receiver.row == 4);
    assert(std::ranges::any_of(replacement_geometry->neighbors, [](const auto& neighbor) {
        return neighbor.name == "雪猎" && neighbor.col == 6 && neighbor.row == 4 && neighbor.facing == 'W';
    }));
    assert(
        replacement_growth_facing(
            "空弦",
            replacement_geometry->receiver,
            replacement_geometry->neighbors,
            { "精准" },
            "精准",
            'N') == 'E');
    duplicate_field.back().route_membership_registered = false;
    assert(!replacement_growth_geometry(duplicate_field, replace_one_copy));

    auto contradictory_route = route_replacement;
    assert(!register_replacement_routes(contradictory_route, {}, city_route->lanes));
    assert(std::none_of(contradictory_route.begin(), contradictory_route.end(), [](const auto& member) {
        return member.route_membership_registered;
    }));
    assert(
        combat_placement_role(asst::battle::Role::Warrior, asst::battle::SubRole::Warrior_Liberator) ==
        PlacementRole::Ranged);
    assert(
        combat_placement_role(asst::battle::Role::Pioneer, asst::battle::SubRole::Pioneer_Tactician) ==
        PlacementRole::Ranged);
    assert(
        combat_placement_role(asst::battle::Role::Warrior, asst::battle::SubRole::Warrior_Lord) ==
        PlacementRole::Frontline);
    assert(
        combat_placement_role(asst::battle::Role::Support, asst::battle::SubRole::Support_Craftsman) ==
        PlacementRole::Frontline);
    assert(
        combat_placement_role(asst::battle::Role::Special, asst::battle::SubRole::Special_Executor) ==
        PlacementRole::Frontline);
    assert(
        combat_placement_role(asst::battle::Role::Support, asst::battle::SubRole::Support_Bard) ==
        PlacementRole::Healer);
    assert(
        combat_placement_role(asst::battle::Role::Special, asst::battle::SubRole::Special_Stalker) ==
        PlacementRole::Ranged);
    assert(
        combat_placement_role(asst::battle::Role::Unknown, asst::battle::SubRole::Unknown) == PlacementRole::Unknown);
    const ReplacementMember liberator {
        "玛恩纳",
        combat_placement_role(asst::battle::Role::Warrior, asst::battle::SubRole::Warrior_Liberator),
        { "卡西米尔" },
        3000
    };
    // A strong liberator must not replace the last normal blocker in a lane.
    assert(!choose_replacement("萨尔贡", two_blockers, { liberator }).found);
    auto blocker_output_board = two_blockers;
    blocker_output_board.push_back({ "过渡输出", PlacementRole::Ranged, {}, 100, 640, 300, true });
    const auto liberator_upgrade = choose_replacement("萨尔贡", blocker_output_board, { liberator });
    assert(liberator_upgrade.found && liberator_upgrade.outgoing == "过渡输出");
    const std::vector<ReplacementMember> sustained_board {
        { "上路", PlacementRole::Frontline, {}, 100, 800, 235, false },
        { "下路", PlacementRole::Frontline, {}, 100, 800, 437, false },
        { "输出1", PlacementRole::Ranged, {}, 100, 640, 235, false },
        { "输出2", PlacementRole::Ranged, {}, 100, 640, 437, false },
        { "唯一治疗", PlacementRole::Healer, {}, 100, 640, 300, true }
    };
    assert(!choose_replacement("乌萨斯", sustained_board, { { "辅助叠层", PlacementRole::Ranged, {}, 1200 } }).found);
    // No blanket healer gate: a sufficiently strong output can still win
    // the trade, and direct healing has no value for ineligible recipients.
    assert(choose_replacement("乌萨斯", sustained_board, { { "终端", PlacementRole::Ranged, {}, 9000 } }).found);
    auto self_sustained = sustained_board;
    for (auto& member : self_sustained) {
        member.accepts_direct_healing = false;
    }
    assert(choose_replacement("乌萨斯", self_sustained, { { "辅助叠层", PlacementRole::Ranged, {}, 1200 } }).found);
    self_sustained.back().provides_regeneration = true;
    assert(!choose_replacement("乌萨斯", self_sustained, { { "辅助叠层", PlacementRole::Ranged, {}, 1200 } }).found);
    verify_pressured_lane_replacement();
    verify_marginal_sustain_replacement();
    assert(!accepts_direct_healing(asst::battle::SubRole::Warrior_Reaper));
    assert(!accepts_direct_healing(asst::battle::SubRole::Warrior_Musha));
    assert(!accepts_direct_healing(asst::battle::SubRole::Tank_Unyield));
    assert(accepts_direct_healing(asst::battle::SubRole::Warrior_Lord));
    assert(!choose_replacement("萨尔贡", two_blockers, { { "射手", PlacementRole::Ranged, {}, 2000 } }).found);
    auto harmony_board = two_blockers;
    harmony_board.push_back({ "魔王", PlacementRole::Ranged, { "调和" }, 1000, 640, 300, true });
    assert(!choose_replacement("萨尔贡", harmony_board, { { "其他射手", PlacementRole::Ranged, {}, 9000 } }).found);
    std::vector<ReplacementMember> six_ursus { { "烈夏", PlacementRole::Frontline, { "乌萨斯" }, 100, 800, 235, false },
                                               { "折桠", PlacementRole::Frontline, { "乌萨斯" }, 100, 800, 437, false },
                                               { "乌啾", PlacementRole::Ranged, { "乌萨斯" }, 100, 640, 235, true },
                                               { "真理", PlacementRole::Ranged, { "乌萨斯" }, 100, 640, 437, false },
                                               { "维伊", PlacementRole::Ranged, { "乌萨斯" }, 100, 560, 235, false },
                                               { "冻河", PlacementRole::Ranged, { "乌萨斯" }, 100, 560, 437, false } };
    // A modest off-faction upgrade must not silently drop the distinct-six
    // damage/mitigation/temporary-layer effect. A major role upgrade remains
    // a trade the planner can take, rather than a hard six-member gate.
    assert(!choose_replacement("乌萨斯", six_ursus, { { "小幅升级", PlacementRole::Ranged, {}, 1000 } }).found);
    assert(choose_replacement("乌萨斯", six_ursus, { { "强力终端", PlacementRole::Ranged, {}, 9000 } }).found);
    auto five_ursus_with_duplicate = six_ursus;
    five_ursus_with_duplicate.back().name = "维伊";
    assert(replacement_primary_members(five_ursus_with_duplicate, "乌萨斯") == 5);
    std::vector<ReplacementMember> duplicate_egir_board {
        { "幽灵鲨", PlacementRole::Frontline, { "阿戈尔" }, 3000, 467, 438, false },
        { "归溟幽灵鲨", PlacementRole::Frontline, { "阿戈尔" }, 1600, 552, 438, false },
        { "斯卡蒂", PlacementRole::Frontline, { "阿戈尔" }, 2000, 637, 438, false },
        { "野鬃", PlacementRole::Frontline, { "卡西米尔" }, 120, 807, 438, true }
    };
    auto spare_shadow = duplicate_egir_board[1];
    spare_shadow.egir_material_tier = 4;
    const auto duplicate_egir_choice = choose_replacement("阿戈尔", duplicate_egir_board, { spare_shadow });
    assert(
        duplicate_egir_choice.found && duplicate_egir_choice.incoming == "归溟幽灵鲨" &&
        duplicate_egir_choice.outgoing == "野鬃");
    // Neither an unreviewed tier nor a second printed pact grants the same
    // physical-Egir growth preference to another faction.
    spare_shadow.egir_material_tier = 0;
    assert(!choose_replacement("阿戈尔", duplicate_egir_board, { spare_shadow }).found);
    duplicate_egir_board.back() = spare_shadow;
    assert(replacement_primary_members(duplicate_egir_board, "阿戈尔") == 3);
    // m11 R8: the off-chain Ghost preserves the faction count while the
    // second Skadi takes the registered head tile and makes the chain unusable.
    std::vector<ReplacementMember> egir_guard {
        { .name = "幽灵鲨",
          .role = PlacementRole::Frontline,
          .pacts = { "阿戈尔" },
          .value = 700,
          .x = 467,
          .y = 438,
          .replaceable = true,
          .egir_material_tier = 1,
          .grid_cell = BoardCell { 3, 4 },
          .facing = 'E' },
        { .name = "幽灵鲨",
          .role = PlacementRole::Frontline,
          .pacts = { "阿戈尔" },
          .value = 700,
          .x = 467,
          .y = 370,
          .egir_material_tier = 1,
          .grid_cell = BoardCell { 3, 3 },
          .facing = 'E' },
        { .name = "斯卡蒂",
          .role = PlacementRole::Frontline,
          .pacts = { "阿戈尔" },
          .value = 2000,
          .x = 550,
          .y = 438,
          .egir_material_tier = 3,
          .grid_cell = BoardCell { 4, 4 },
          .facing = 'E' },
        { .name = "安哲拉",
          .role = PlacementRole::Ranged,
          .pacts = { "阿戈尔" },
          .value = 1000,
          .x = 630,
          .y = 438,
          .egir_material_tier = 3,
          .grid_cell = BoardCell { 5, 4 },
          .facing = 'W' },
    };
    const auto extra_skadi = egir_guard[2];
    assert(choose_replacement("阿戈尔", egir_guard, { extra_skadi }).found);
    register_egir_replacement_head(egir_guard, { 2, 4 });
    assert(!choose_replacement("阿戈尔", egir_guard, { extra_skadi }).found);
    auto ulpianus = extra_skadi;
    ulpianus.name = "乌尔比安";
    ulpianus.value = 3500;
    ulpianus.egir_material_tier = 6;
    assert(choose_replacement("阿戈尔", egir_guard, { ulpianus }).found);
    assert(choose_replacement("乌萨斯", five_ursus_with_duplicate, { { "小幅升级", PlacementRole::Ranged, {}, 1000 } })
               .found);
    auto five_ursus_with_harmony = six_ursus;
    five_ursus_with_harmony.back() = { "魔王", PlacementRole::Ranged, { "调和" }, 100, 560, 437, false };
    assert(replacement_primary_members(five_ursus_with_harmony, "乌萨斯") == 5);
    assert(choose_replacement("乌萨斯", five_ursus_with_harmony, { { "小幅升级", PlacementRole::Ranged, {}, 1000 } })
               .found);
    assert(!choose_replacement("萨尔贡", transition_board, { { "低价值", PlacementRole::Unknown, {}, 10 } }).found);
    assert(lifecycle_next({ "preparation" }) == "MiniGame@SPA@LifecycleExecute");
    assert(preparation_countdown({ { "54", .999, 1144, 37 }, { "24", .999, 773, 18 } }) == 54);
    assert(preparation_countdown({ { "0", .999, 1144, 37 } }) == 0);
    PreparationDeadline preparation_deadline;
    const auto countdown_start = PreparationDeadline::Clock::time_point {};
    assert(!preparation_deadline.observe(1, std::nullopt, countdown_start));
    assert(preparation_deadline.observe(1, 54, countdown_start) == 54);
    assert(preparation_deadline.observe(1, std::nullopt, countdown_start + std::chrono::seconds(5)) == 49);
    assert(preparation_deadline.observe(1, 54, countdown_start + std::chrono::seconds(6)) == 48);
    assert(preparation_deadline.observe(1, std::nullopt, countdown_start + std::chrono::seconds(60)) == 0);
    assert(!preparation_deadline.observe(2, std::nullopt, countdown_start + std::chrono::seconds(120)));
    PreparationDeadline dropped_digit_deadline;
    assert(dropped_digit_deadline.observe(11, 92, countdown_start) == 92);
    assert(dropped_digit_deadline.observe(11, 6, countdown_start + std::chrono::seconds(6)) == 6);
    assert(dropped_digit_deadline.observe(11, 60, countdown_start + std::chrono::seconds(32)) == 60);
    // A genuinely shortened server deadline is accepted after two consistent
    // reads, and a later stale larger number still cannot extend it.
    assert(dropped_digit_deadline.observe(11, 7, countdown_start + std::chrono::seconds(33)) == 7);
    assert(dropped_digit_deadline.observe(11, 5, countdown_start + std::chrono::seconds(35)) == 5);
    assert(dropped_digit_deadline.observe(11, 54, countdown_start + std::chrono::seconds(36)) == 4);
    assert(!dropped_digit_deadline.observe(12, std::nullopt, countdown_start + std::chrono::seconds(60)));
    assert(!preparation_countdown({ { "54", .89, 1144, 37 }, { "24", .999, 773, 18 } }));
    const std::vector<TextObservation> collapsed_shop { { "准备就绪", .999, 1164, 103 },
                                                        { "8", .999, 489, 23 },
                                                        { "展开", .999, 1152, 652 } };
    const std::vector<TextObservation> shifted_hud { { "回合", .999, 425, 23 },
                                                     { "3", .99, 457, 23 },
                                                     { "准备就绪", .999, 1165, 101 },
                                                     { "剩余可放置角色", .999, 1104, 390 } };
    assert(shifted_numeric_round_badge(shifted_hud) == 3);
    assert(observe_page(shifted_hud, {}).round == 3);
    assert(!shifted_numeric_round_badge({ { "3", .99, 457, 23 } }));
    auto conflicting_rounds = shifted_hud;
    conflicting_rounds.push_back({ "8", .99, 462, 23 });
    assert(!shifted_numeric_round_badge(conflicting_rounds));
    assert(shifted_numeric_round_badge({ { "回合10", .99, 424, 22 } }) == 10);
    assert(shifted_numeric_round_badge({ { "回合 14", .99, 424, 22 } }) == 14);
    assert(!shifted_numeric_round_badge({ { "回合100", .99, 424, 22 } }));
    assert(!shifted_numeric_round_badge({ { "回合10", .99, 421, 65 } }));
    assert(shop_expansion_control(collapsed_shop, 8));
    assert(!shop_expansion_control(collapsed_shop, 9));
    auto shop_in_battle = collapsed_shop;
    shop_in_battle.erase(shop_in_battle.begin());
    assert(!shop_expansion_control(shop_in_battle, 8));
    auto already_expanded_shop = collapsed_shop;
    already_expanded_shop.back().text = "收起";
    assert(!shop_expansion_control(already_expanded_shop, 8));
    auto ambiguous_shop_control = collapsed_shop;
    ambiguous_shop_control.push_back({ "收起", .999, 1152, 652 });
    assert(!shop_expansion_control(ambiguous_shop_control, 8));
    // Trial 6's unidentified bench drag started with 12 seconds and crossed
    // into battle; its named deployment with 22 seconds completed normally.
    assert(!deployment_fits_preparation(12, true, false));
    assert(deployment_fits_preparation(22, false, false));
    assert(!deployment_fits_preparation(22, true, false));
    assert(deployment_fits_preparation(30, true, false));
    assert(deployment_fits_preparation(std::nullopt, true, false));
    assert(!deployment_fits_preparation(25, false, true));
    assert(!deployment_fits_preparation(36, false, true));
    assert(deployment_fits_preparation(37, false, true));
    assert(!deployment_fits_preparation(43, true, true));
    assert(deployment_fits_preparation(44, true, true));
    assert(verified_loading_page(
        { { "极速模拟", .999966, 145, 21 },
          { "全局作战目标", .999949, 353, 309 },
          { "消灭敌方领袖！", .966621, 350, 345 } }));
    assert(!verified_loading_page({ { "全局作战目标", .999949, 353, 309 } }));
    assert(!verified_loading_page({ { "全局作战目标", .999949, 353, 309 }, { "消灭敌方领袖！", .4, 350, 345 } }));
    assert(!verified_loading_page({ { "全局作战目标", .999949, 353, 609 }, { "消灭敌方领袖！", .966621, 350, 645 } }));
    assert(verified_loading_page(
        { { "OPERATION", .99983, 550, 281 }, { "AC-MP-2", .999562, 394, 329 }, { "险境模拟", .998439, 512, 443 } }));
    assert(verified_loading_page({ { "OPERATION", .999, 550, 281 }, { "Loading.", .999, 1100, 650 } }));
    assert(strategy_confirmation_enabled(cv::imread("spa-strategy-confirm-enabled.png")));
    assert(opening_strategy_inspection_seconds(opening_strategy_countdown_seconds("20")) == 12);
    assert(opening_strategy_inspection_seconds(opening_strategy_countdown_seconds("07")) == 0);
    assert(!opening_strategy_countdown_seconds("2/3"));
    cv::Mat opening_clock(720, 1280, CV_8UC3, cv::Scalar(0, 0, 0));
    const auto light_segment = [&](int digit_x, const cv::Rect& relative_area) {
        opening_clock(relative_area + cv::Point(digit_x, 0)).setTo(cv::Scalar(160, 220, 20));
    };
    assert(!opening_strategy_display_countdown(opening_clock));
    // Replicate the lit segment pattern observed on the 69-second opening frame.
    for (int x : { 1133, 1165 }) {
        light_segment(x, { 7, 25, 12, 5 });
        light_segment(x, { 22, 56, 4, 10 });
        light_segment(x, { 7, 68, 12, 4 });
        light_segment(x, { 0, 33, 5, 10 });
        light_segment(x, { 7, 47, 12, 5 });
    }
    light_segment(1133, { 0, 56, 5, 10 });
    light_segment(1165, { 22, 33, 4, 10 });
    assert(opening_strategy_display_countdown(opening_clock) == 69);
    light_segment(1133, { 22, 33, 2, 10 });
    assert(!opening_strategy_display_countdown(opening_clock));
    opening_clock.setTo(cv::Scalar());
    // Low-time digits 05 have the same shape and a different color.
    const cv::Scalar opening_warning(16, 85, 239);
    for (const auto& segment : { cv::Rect(7, 25, 12, 5),
                                 cv::Rect(21, 33, 4, 10),
                                 cv::Rect(21, 56, 4, 10),
                                 cv::Rect(7, 68, 12, 4),
                                 cv::Rect(0, 56, 5, 10),
                                 cv::Rect(0, 33, 5, 10) }) {
        opening_clock(segment + cv::Point(1133, 0)).setTo(opening_warning);
    }
    for (const auto& segment : { cv::Rect(7, 25, 12, 5),
                                 cv::Rect(0, 33, 5, 10),
                                 cv::Rect(7, 47, 12, 5),
                                 cv::Rect(21, 56, 4, 10),
                                 cv::Rect(7, 68, 12, 4) }) {
        opening_clock(segment + cv::Point(1165, 0)).setTo(opening_warning);
    }
    assert(opening_strategy_display_countdown(opening_clock) == 5);
    assert(opening_strategy_inspection_seconds(opening_strategy_display_countdown(opening_clock)) == 0);
    opening_clock(cv::Rect(1186, 33, 2, 10)).setTo(opening_warning);
    assert(!opening_strategy_display_countdown(opening_clock));
    assert(opening_strategy_inspection_seconds(std::nullopt) == 16);
    cv::Mat opening_grid = cv::Mat::zeros(720, 1280, CV_8UC3);
    assert(!opening_strategy_scrollbar_center(opening_grid, true));
    // The observed 2/3 retry began at 375, while the list's top was at 171.
    const cv::Scalar thumb_color(164, 163, 161);
    opening_grid(cv::Rect(954, 315, 5, 121)).setTo(thumb_color);
    opening_grid(cv::Rect(1218, 112, 5, 120)).setTo(thumb_color);
    assert(opening_strategy_scrollbar_center(opening_grid, true) == 375);
    assert(opening_strategy_scrollbar_center(opening_grid, false) == 171);
    cv::Mat lower_edge = cv::Mat::zeros(720, 1280, CV_8UC3);
    lower_edge(cv::Rect(1218, 465, 5, 243)).setTo(cv::Scalar(170, 170, 170));
    assert(opening_strategy_scrollbar_center(lower_edge, false) == 582);
    assert(opening_strategy_next_view(0, false, 230) == OpeningStrategyView::Bottom);
    assert(opening_strategy_next_view(1, true, 582) == OpeningStrategyView::Previous);
    assert(opening_strategy_next_view(0, false, std::nullopt) == OpeningStrategyView::Next);
    opening_grid(cv::Rect(954, 120, 5, 72)).setTo(thumb_color);
    assert(!opening_strategy_scrollbar_center(opening_grid, true));
    assert(opening_strategy_scrollbar_center(opening_grid, false) == 171);
    const auto nymph_first = opening_strategy_probe_order(16, 8);
    assert(nymph_first.size() == 16 && nymph_first.front() == 8 && nymph_first.back() == 15);
    assert(std::count(nymph_first.begin(), nymph_first.end(), 8) == 1);
    assert((opening_strategy_probe_order(4, 8) == std::vector<int> { 0, 1, 2, 3 }));
    assert((opening_strategy_probe_order(4, 0) == std::vector<int> { 0, 1, 2, 3 }));
    assert(opening_strategy_probe_order(0, 0).empty());
    assert(strategy_unavailable_label("已被选择"));
    assert(strategy_unavailable_label("该策略已被选择"));
    assert(strategy_unavailable_label("未解锁"));
    assert(strategy_unavailable_label("当前不可用"));
    assert(strategy_unavailable_label("已禁用"));
    assert(!strategy_unavailable_label("已选定策略"));
    assert(!strategy_unavailable_label("确认选择"));
    assert(!strategy_unavailable_label(""));
    assert(!strategy_confirmation_enabled(cv::imread("spa-strategy-confirm-taken.png")));
    assert(!strategy_confirmation_enabled(cv::Mat()));
    assert(!strategy_confirmation_enabled_on_frame(cv::Mat()));
    assert(!strategy_confirmation_enabled_on_frame(cv::Mat(720, 1280, CV_8UC1)));
    const cv::Rect decorated_card(391, 463, 125, 128);
    cv::Mat decorated_strategy_page = cv::Mat::zeros(720, 1280, CV_8UC3);
    const cv::Scalar selection_cyan(180, 220, 20);
    decorated_strategy_page(cv::Rect(391, 463, 5, 128)).setTo(selection_cyan);
    decorated_strategy_page(cv::Rect(391, 463, 19, 5)).setTo(selection_cyan);
    assert(!opening_strategy_tile_highlighted(decorated_strategy_page, decorated_card));
    decorated_strategy_page(cv::Rect(391, 586, 19, 5)).setTo(selection_cyan);
    assert(opening_strategy_tile_highlighted(decorated_strategy_page, decorated_card));
    assert(!opening_strategy_tile_highlighted(decorated_strategy_page, cv::Rect(531, 463, 125, 128)));
    assert(!opening_strategy_tile_highlighted(decorated_strategy_page, cv::Rect(391, 602, 125, 128)));
    assert(verified_loading_page({ { "搜寻成功!", .969, 977, 606 }, { "正在连接中…", .997, 1006, 656 } }));
    assert(!verified_loading_page({ { "搜寻成功!", .969, 977, 606 } }));
    assert(!verified_loading_page({ { "搜寻成功!", .969, 977, 606 }, { "正在连接中…", .4, 1006, 656 } }));
    const std::vector<TextObservation> matching_ready { { "准备就绪！", .930, 500, 569 },
                                                        { "STRONGHOLD PROTOCOL", .988, 521, 643 },
                                                        { "PlayerA#1234", .99, 160, 485 },
                                                        { "PlayerB#2345", .99, 444, 480 },
                                                        { "PlayerC#3456", .99, 730, 483 } };
    assert(verified_loading_page(matching_ready));
    assert(!verified_loading_page({ { "准备就绪！", .99, 1120, 103 }, { "STRONGHOLD PROTOCOL", .99, 521, 643 } }));
    assert(verified_loading_page(
        { { "OPERATION", .999842, 549, 280 }, { "AC-SP-1", .999613, 418, 329 }, { "规程等级1", .999545, 497, 444 } }));
    assert(!verified_loading_page(
        { { "OPERATION", .999842, 549, 280 }, { "AC-SP-1", .999613, 418, 329 }, { "险境模拟", .999545, 497, 444 } }));
    // Actual quick4 loading observations, previously routed to FindLobby.
    const std::vector<TextObservation> quick_loading { { "OPERATION", .999821, 550, 281 },
                                                       { "AC-TB-1", .998997, 417, 333 },
                                                       { "极速模拟", .999795, 513, 443 } };
    assert(verified_loading_page(quick_loading));
    assert(!verified_loading_page(
        { { "OPERATION", .999821, 550, 281 }, { "AC-TB-1", .998997, 417, 333 }, { "险境模拟", .999795, 513, 443 } }));
    assert(!verified_loading_page(
        { { "OPERATION", .999821, 550, 281 }, { "AC-TB-1", .4, 417, 333 }, { "极速模拟", .999795, 513, 443 } }));
    assert(!verified_loading_page(
        { { "OPERATION", .999821, 550, 281 }, { "AC-TB-1", .998997, 417, 333 }, { "极速模拟", .999795, 145, 21 } }));
    assert(verified_loading_page({ { "协议启动！", .9115, 514, 480 }, { "STRONGHOLD PROTOCOL", .976814, 552, 554 } }));
    assert(!verified_loading_page({ { "协议启动！", .9115, 514, 480 } }));
    assert(!verified_loading_page({ { "协议启动！", .9115, 514, 480 }, { "STRONGHOLD PROTOCOL", .976814, 552, 154 } }));
    assert(!verified_loading_page({ { "OPERATION", .99983, 550, 281 }, { "险境模拟", .998439, 512, 443 } }));
    assert(!verified_loading_page(
        { { "OPERATION", .99983, 550, 281 }, { "AC-MP-2", .999562, 394, 329 }, { "险境模拟", .998439, 144, 21 } }));
    assert(!preparation_countdown({ { "54", .999, 1144, 37 }, { "7", .999, 1180, 40 } }));
    assert(!preparation_countdown({ { "准备就绪", .999, 1166, 103 }, { "999", .999, 1144, 37 } }));
    assert(lifecycle_next({ "tactical_decision" }) == "MiniGame@SPA@LifecycleExecute");
    assert(lifecycle_next({ "instruction_replacement" }) == "MiniGame@SPA@LifecycleExecute");
    LifecyclePage existing_instruction { "instruction_replacement" };
    existing_instruction.issued_start_required = true;
    assert(lifecycle_next(existing_instruction).empty());
    assert(lifecycle_next({ "data_updated" }) == "MiniGame@SPA@LifecycleAckSync");
    assert(strategy_report_lobby_navigation("data_updated") == "MiniGame@SPA@LifecycleAckSync");
    assert(strategy_report_lobby_navigation("authentication_expired") == "MiniGame@SPA@LifecycleLogin");
    assert(strategy_report_lobby_navigation("strategy_report") == "MiniGame@SPA@LifecycleFindLobby");
    assert(strategy_report_lobby_navigation("unknown") == "MiniGame@SPA@LifecycleFindLobby");
    assert(strategy_report_lobby_navigation("").empty());
    assert(strategy_report_lobby_navigation("lobby").empty());
    assert(strategy_report_lobby_navigation("battle").empty());
    assert(strategy_report_lobby_navigation("preparation").empty());
    assert(strategy_report_lobby_navigation("reconnecting").empty());
    const std::vector<TextObservation> idle_removal {
        { "当前多回合无操作，即将离开模拟", .999842, 446, 308 }, { "确认", .999, 620, 476 }
    };
    assert(observe_page(idle_removal, {}).page == Page::JointIdleRemoval);
    assert(observe_page({ { "当前多回合无操作,即将离开模拟", .99, 446, 308 } }, {}).page ==
           Page::JointIdleRemoval);
    assert(observe_page({ { "当前多回合无操作，即将离开模拟", .94, 446, 308 } }, {}).page !=
           Page::JointIdleRemoval);
    assert(observe_page({ { "当前多回合无操作，即将离开模拟", .99, 446, 150 } }, {}).page !=
           Page::JointIdleRemoval);
    assert(observe_page({ { "确认", .999, 620, 476 } }, {}).page != Page::JointIdleRemoval);
    assert(lifecycle_next({ "joint_idle_removal" }).empty());
    const std::vector<TextObservation> joint_restricted {
        { "检测到多次违规行为，将限制联合模拟的使用", .999863, 378, 305 },
        { "确认", .999917, 617, 464 }
    };
    assert(observe_page(joint_restricted, {}).page == Page::JointRestricted);
    assert(
        observe_page({ { "检测到多次违规行为,将限制联合模拟的使用", .99, 378, 305 } }, {}).page ==
        Page::JointRestricted);
    assert(
        observe_page({ { "检测到多次违规行为，将限制联合模拟的使用", .93, 378, 305 } }, {}).page !=
        Page::JointRestricted);
    assert(
        observe_page({ { "检测到多次违规行为，将限制联合模拟的使用", .99, 378, 150 } }, {}).page !=
        Page::JointRestricted);
    assert(observe_page({ { "确认", .999917, 617, 464 } }, {}).page != Page::JointRestricted);
    LifecyclePage restricted;
    restricted.page = "joint_restricted";
    restricted.mode = "joint";
    restricted.reconnect_available = true;
    restricted.joint_selected = true;
    assert(lifecycle_next(restricted).empty());
    assert(preparation_countdown({ { "13", .997045, 1140, 37 } }) == 13);
    assert(preparation_countdown({ { "12", .999263, 1138, 35 } }) == 12);
    assert(preparation_countdown({ { "08", .990717, 1136, 35 } }, true) == 8);
    assert(preparation_countdown({ { "00", .995, 1139, 37 } }, true) == 0);
    assert(!preparation_countdown({ { "2", .739105, 1150, 35 }, { "4", .96619, 1146, 45 } }, true));
    assert(!preparation_countdown({ { "37", .736222, 1131, 31 } }));
    assert(!preparation_countdown({ { "O", .319564, 1124, 18 } }));
    assert(lifecycle_next({ "ready_confirmation" }) == "MiniGame@SPA@LifecycleExecute");
    assert(lifecycle_next({ "battle" }) == "MiniGame@SPA@LifecycleExecute");
    assert(lifecycle_next({ "authentication_expired" }) == "MiniGame@SPA@LifecycleLogin");
    assert(lifecycle_next({ "result", {}, false }) == "MiniGame@SPA@LifecycleWait");
    assert(lifecycle_next({ "result", {}, true }) == "MiniGame@SPA@ReturnResultHome");
    assert(lifecycle_next({ "lobby", {}, false, true }) == "MiniGame@SPA@LifecycleComplete");
    assert(lifecycle_next({ "lobby", {}, false, false, true, true }) == "MiniGame@SPA@ReconnectSolo");
    assert(lifecycle_next({ "lobby", {}, false, false, true, false }) == "MiniGame@SPA@LifecycleSelectPersonal");
    assert(lifecycle_next({ "lobby", {}, false, false, false, true }) == "MiniGame@SPA@OpenIndependentStart");
    assert(lifecycle_next({ "unknown", "2/3" }) == "MiniGame@SPA@SelectStrategy");
    assert(lifecycle_next({ "run_setup", "3/3" }) == "MiniGame@SPA@SelectFormation");
    assert(lifecycle_next({ "unknown" }) == "MiniGame@SPA@LifecycleFindLobby");
    const cv::Mat emote_closed(720, 1280, CV_8UC3, cv::Scalar::all(148));
    for (int page = 1; page <= 6; ++page) {
        auto emote_open = emote_closed.clone();
        emote_open(cv::Rect(16, 438, 292, 195)).setTo(cv::Scalar::all(32));
        int x = 139;
        for (int index = 1; index <= 6; ++index) {
            const bool active = index == page;
            const int width = active ? 10 : 4;
            emote_open(cv::Rect(x, 624, width, 4)).setTo(cv::Scalar::all(active ? 255 : 122));
            x += width + 3;
        }
        const JointEmotePage expected { page, 6 };
        assert(joint_emote_page(emote_closed, emote_open) == expected);
        assert(!joint_emote_page(emote_open, emote_open));
        emote_open(cv::Rect(139, 624, 45, 4)).setTo(cv::Scalar::all(255));
        assert(!joint_emote_page(emote_closed, emote_open));
    }
    auto free_emote_open = emote_closed.clone();
    free_emote_open(cv::Rect(16, 438, 292, 195)).setTo(cv::Scalar::all(32));
    // Marker positions from the official account's round 3 palette.
    free_emote_open(cv::Rect(153, 624, 4, 4)).setTo(cv::Scalar::all(122));
    free_emote_open(cv::Rect(160, 624, 10, 4)).setTo(cv::Scalar::all(255));
    const JointEmotePage free_praise_sheet { 2, 2 };
    assert(joint_emote_page(emote_closed, free_emote_open) == free_praise_sheet);
    assert(!joint_emote_page(free_emote_open, free_emote_open));
    assert(!joint_wave_emote(false, 8, 4));
    assert(!joint_wave_emote(true, std::nullopt, 4));
    assert(joint_wave_emote(true, 0, 1) == JointEmote::Neutral);
    assert(joint_wave_emote(true, 5, 4) == JointEmote::SmallLeak);
    assert(joint_wave_emote(true, 6, 4) == JointEmote::LargeLeak);
    assert(joint_context_emote_page(2) == 1 && joint_context_emote_page(6) == 2 && !joint_context_emote_page(4));
    for (const auto page : { JointEmotePage { 1, 2 }, JointEmotePage { 2, 6 } }) {
        assert(joint_emote_button(page, JointEmote::SmallLeak) == cv::Point(254, 480));
        assert(joint_emote_button(page, JointEmote::LargeLeak) == cv::Point(162, 480));
        assert(joint_emote_button(page, JointEmote::ThankTeammate) == cv::Point(70, 574));
    }
    assert(!joint_emote_button(free_praise_sheet, JointEmote::ThankTeammate));
    assert(!joint_emote_button({ 2, 4 }, JointEmote::SmallLeak));
    assert(joint_emote_button(free_praise_sheet, JointEmote::Neutral) == cv::Point(254, 480));
    assert(joint_emote_button({ 2, 6 }, JointEmote::Neutral) == cv::Point(70, 480));
    const std::vector<TextObservation> covering { { "player#1234", .99, 515, 606 } };
    assert(joint_teammate_view(covering) && !joint_teammate_has_return(covering));
    auto spectating = covering;
    spectating.push_back({ "返回战场", .99, 18, 175 });
    assert(joint_teammate_has_return(spectating));
    assert(joint_teammate_return_control({ "返回战场", 1., 21, 349 }));
    assert(!joint_teammate_return_control({ "返回战场", 1., 621, 349 }));
    assert(!joint_teammate_return_control({ "返回战场", .89, 21, 349 }));
    JointEmoteBudget emote_budget;
    assert(emote_budget.can_attempt(1, JointEmote::Neutral));
    emote_budget.note_attempt(1, JointEmote::Neutral);
    emote_budget.note_sent();
    assert(!emote_budget.can_attempt(1, JointEmote::SmallLeak));
    emote_budget.note_attempt(4, JointEmote::SmallLeak); // Unconfirmed input does not spend quota.
    assert(emote_budget.can_attempt(4, JointEmote::ThankTeammate));
    emote_budget.note_attempt(4, JointEmote::ThankTeammate);
    emote_budget.note_sent();
    assert(!emote_budget.can_attempt(4, JointEmote::ThankTeammate));
    assert(emote_budget.can_attempt(5, JointEmote::LargeLeak));
    emote_budget.note_sent();
    assert(!emote_budget.can_attempt(6, JointEmote::LargeLeak));
    assert(!emote_budget.can_attempt(6, JointEmote::ThankTeammate));
    const JointEmoteBudget next_match(1);
    assert(!next_match.can_attempt(1, JointEmote::Neutral));
    assert(next_match.can_attempt(1, JointEmote::SmallLeak));
    JointEmoteBudget resumed_match(3, 2);
    assert(resumed_match.can_attempt(13, JointEmote::LargeLeak));
    resumed_match.note_sent();
    assert(resumed_match.sent() == 3);
    assert(!resumed_match.can_attempt(13, JointEmote::ThankTeammate));
    const std::vector<TextObservation> joint_result_rounds {
        { "通过回合", .999, 140, 411 }, { "14", .999, 224, 408 }, { "通过回合", .999, 434, 411 },
        { "11", .999, 524, 406 },       { "14", .999, 270, 643 },
    };
    assert(joint_settlement_card_rounds(joint_result_rounds, 0) == 14);
    assert(joint_settlement_card_rounds(joint_result_rounds, 1) == 11);
    assert(!joint_settlement_card_rounds(joint_result_rounds, 2));
    assert(!joint_settlement_card_rounds({ { "14", .99, 524, 406 } }, 1));
    cv::Mat team_report(720, 1280, CV_8UC3, cv::Scalar::all(20));
    team_report(cv::Rect(236, 556, 16, 9)).setTo(cv::Scalar(24, 122, 224));
    team_report(cv::Rect(211, 550, 8, 12)).setTo(cv::Scalar(24, 122, 224));
    assert(joint_settlement_like_button(team_report, 0, 2) == cv::Point(244, 561));
    assert(!joint_settlement_like_button(team_report, 1, 2));
    team_report(cv::Rect(210, 545, 68, 32)).setTo(cv::Scalar(24, 122, 224));
    assert(!joint_settlement_like_button(team_report, 0, 2));
    LifecyclePage loading_page { "unknown" };
    loading_page.loading_verified = true;
    assert(lifecycle_next(loading_page) == "MiniGame@SPA@LifecycleWait");
    LifecycleLoadingGrace loading_grace;
    const auto loading_time = LifecycleLoadingGrace::Clock::now();
    assert(!loading_grace.should_wait({ "unknown" }, loading_time));
    assert(loading_grace.should_wait(loading_page, loading_time));
    assert(loading_grace.should_wait({ "unknown" }, loading_time + std::chrono::seconds(14)));
    assert(!loading_grace.should_wait({ "unknown" }, loading_time + std::chrono::seconds(15)));
    assert(!loading_grace.should_wait({ "unknown" }, loading_time - std::chrono::seconds(1)));
    assert(loading_grace.should_wait(loading_page, loading_time));
    assert(!loading_grace.should_wait({ "preparation" }, loading_time + std::chrono::seconds(1)));
    assert(!loading_grace.should_wait({ "unknown" }, loading_time + std::chrono::seconds(2)));
    {
        using namespace std::chrono_literals;
        // The stopped D5 host captured a 1280x720 image of all-zero RGB bytes.
        const cv::Mat replayed_black(720, 1280, CV_8UC3, cv::Scalar::all(0));
        assert(is_blank_formation_frame(replayed_black));
        auto lit_ui = replayed_black.clone();
        lit_ui(cv::Rect(400, 0, 80, 20)).setTo(cv::Scalar::all(200));
        assert(!is_blank_formation_frame(lit_ui));
        assert(!is_blank_formation_frame({}));

        LifecycleLoadingGrace formation_handoff;
        LifecyclePage blank_page { "unknown" };
        assert(!formation_handoff.should_wait(blank_page, loading_time));
        formation_handoff.note_formation_ready(loading_time);
        assert(!formation_handoff.should_wait({ "unknown", "3/3" }, loading_time + 2s));
        assert(formation_handoff.formation_pending());
        blank_page.loading_verified = formation_handoff.should_wait(blank_page, loading_time + 10s);
        assert(lifecycle_next(blank_page) == "MiniGame@SPA@LifecycleWait");
        blank_page.loading_verified = false;
        formation_handoff.note_formation_ready(loading_time + 30s);
        assert(formation_handoff.should_wait(blank_page, loading_time + 44s));
        assert(!formation_handoff.should_wait(blank_page, loading_time + 45s));
        assert(formation_handoff.formation_wait_expired(loading_time + 45s));
        assert(!formation_handoff.should_wait({ "preparation" }, loading_time + 46s));
        assert(!formation_handoff.formation_pending());
        assert(!formation_handoff.should_wait(blank_page, loading_time + 47s));

        LifecycleLoadingGrace joint_handoff;
        LifecyclePage joint_committed { "unknown", "3/3" };
        joint_committed.mode = "joint";
        joint_committed.joint_setup_committed = true;
        assert(!joint_handoff.should_wait(joint_committed, loading_time));
        assert(!joint_handoff.should_wait(joint_committed, loading_time + 60s));
        assert(joint_handoff.formation_pending());
        blank_page.loading_verified = joint_handoff.should_wait(blank_page, loading_time + 104s);
        assert(blank_page.loading_verified && lifecycle_next(blank_page) == "MiniGame@SPA@LifecycleWait");
        blank_page.loading_verified = false;
        assert(!joint_handoff.should_wait(blank_page, loading_time + 105s));
        assert(joint_handoff.formation_wait_expired(loading_time + 105s));
        assert(!joint_handoff.should_wait({ "preparation" }, loading_time + 106s));
        assert(!joint_handoff.formation_pending());
    }
    LifecycleNavigationGuard navigation;
    for (int loading_frame = 0; loading_frame < 10; ++loading_frame) {
        assert(navigation.allow(loading_page, lifecycle_next(loading_page)));
    }
    LifecyclePage stalled_lobby { "lobby" };
    assert(navigation.allow(stalled_lobby, lifecycle_next(stalled_lobby)));
    assert(navigation.allow(stalled_lobby, lifecycle_next(stalled_lobby)));
    assert(!navigation.allow(stalled_lobby, lifecycle_next(stalled_lobby)));
    stalled_lobby.personal_selected = true;
    assert(navigation.allow(stalled_lobby, lifecycle_next(stalled_lobby)));
    for (int observation = 0; observation < 5; ++observation) {
        assert(navigation.allow({ "preparation" }, "MiniGame@SPA@LifecycleExecute"));
        assert(navigation.allow({ "unknown" }, "MiniGame@SPA@LifecycleWait"));
    }
    LifecyclePage quick { "lobby", {}, false, false, false, true };
    quick.mode = "quick";
    assert(lifecycle_next(quick) == "MiniGame@SPA@LifecycleQuickStart");
    quick.page = "difficulty";
    assert(lifecycle_next(quick) == "MiniGame@SPA@LifecycleDifficultyBack");
    quick.page = "unknown";
    quick.quick_start_available = true;
    assert(lifecycle_next(quick) == "MiniGame@SPA@LifecycleQuickConfirm");
    quick.page = "difficulty";
    assert(lifecycle_next(quick) == "MiniGame@SPA@LifecycleQuickConfirm");
    quick.page = "battle";
    assert(lifecycle_next(quick) == "MiniGame@SPA@LifecycleExecute");
    LifecyclePage solo_committed { "unknown", "3/3" };
    solo_committed.mode = "quick";
    solo_committed.joint_setup_committed = true;
    assert(lifecycle_next(solo_committed) == "MiniGame@SPA@LifecycleWait");
    solo_committed.joint_setup_committed = false;
    assert(lifecycle_next(solo_committed) == "MiniGame@SPA@SelectFormation");
    LifecyclePage joint { "lobby" };
    joint.mode = "joint";
    assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleSelectJoint");
    joint.joint_selected = true;
    assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleOpenJoint");
    joint.reconnect_available = true;
    assert(lifecycle_next(joint) == "MiniGame@SPA@ReconnectCurrent");
    joint.joint_selected = false;
    assert(lifecycle_next(joint) == "MiniGame@SPA@ReconnectCurrent");
    joint.page = "unknown";
    joint.setup_stage = "1/3";
    const std::vector<TextObservation> pact_setup_ready { { "1/3 确认本局信息", .97, 426, 22 },
                                                          { "已就绪", .999, 888, 663 },
                                                          { "已就绪", .999, 1045, 640 } };
    assert(joint_pact_setup_committed(pact_setup_ready));
    assert(!joint_pact_setup_committed({ pact_setup_ready[0], pact_setup_ready[1] }));
    assert(!joint_pact_setup_committed({ pact_setup_ready[2] }));
    assert(lifecycle_next(joint) == "MiniGame@SPA@SetupPacts");
    joint.joint_setup_committed = true;
    for (int frame = 0; frame < 8; ++frame) {
        assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleWait");
        assert(navigation.allow(joint, lifecycle_next(joint)));
    }
    joint.joint_setup_committed = false;
    joint.setup_stage = "2/3";
    assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleWait");
    assert(joint_strategy_own_turn({ { "请选择策略", .999925, 937, 17 } }));
    assert(!joint_strategy_own_turn({ { "正在选择策略…", .999, 899, 60 } }));
    assert(!joint_strategy_own_turn({ { "请选择策略", .999925, 555, 17 } }));
    joint.joint_strategy_own_turn_verified = true;
    assert(lifecycle_next(joint) == "MiniGame@SPA@SelectStrategy");
    joint.joint_setup_committed = true;
    assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleWait");
    joint.setup_stage = "3/3";
    assert(lifecycle_next(joint) == "MiniGame@SPA@LifecycleWait");
    joint.joint_setup_committed = false;
    assert(lifecycle_next(joint) == "MiniGame@SPA@SelectFormation");
    const auto& routes = route_profiles();
    assert(routes.at("阿戈尔").minimum_shop_level == 3);
    assert(
        std::find(
            routes.at("阿戈尔").output_candidates.begin(),
            routes.at("阿戈尔").output_candidates.end(),
            "乌尔比安") != routes.at("阿戈尔").output_candidates.end());
    assert(routes.at("谢拉格").minimum_shop_level == 3);
    assert(
        std::find(
            routes.at("卡西米尔").battle_redeploy_units.begin(),
            routes.at("卡西米尔").battle_redeploy_units.end(),
            "远牙") != routes.at("卡西米尔").battle_redeploy_units.end());
    // Bought units occupy the bench; shop cards must never be deployment sources.
    assert(deployment_source_is_bench(920, 460));
    assert(deployment_source_is_bench(150, 460));
    assert(!deployment_source_is_bench(970, 665));
    assert(!deployment_source_is_bench(700, 350));
    assert(!deployment_source_is_bench(1100, 460));
    PreparationPolicy deployment_policy;
    deployment_policy.carries = { "野鬃" };
    deployment_policy.bench_occupied = 2;
    deployment_policy.owned = { { "野鬃", { 1, false, false } }, { "地灵", { 1, false, false } } };
    assert(choose_pending_deployment(deployment_policy, 8, { "地灵", "野鬃" }) == "野鬃");
    assert(!choose_pending_deployment(deployment_policy, 0, { "野鬃" }));
    assert(!choose_pending_deployment(deployment_policy, 8, {}));
    deployment_policy.owned["野鬃"].deployed = true;
    assert(choose_pending_deployment(deployment_policy, 7, { "地灵", "野鬃" }) == "地灵");
    deployment_policy.owned["地灵"].copies = 2;
    assert(choose_pending_deployment(deployment_policy, 7, { "地灵", "野鬃" }) == "地灵");
    deployment_policy.owned["地灵"].copies = 3;
    assert(!choose_pending_deployment(deployment_policy, 7, { "地灵" }));
    assert(!choose_pending_deployment(deployment_policy, 7, { "unknown" }));
    deployment_policy.owned["星极"] = { 1, true, false };
    assert(choose_pending_deployment(deployment_policy, 7, { "星极" }) == "星极");
    // A carry that is awaiting synthesis must not mask another real bench unit
    // at the earlier automatic target-selection stage.
    deployment_policy.owned["星极"] = { 3, false, false };
    assert(!bench_operator_can_deploy(deployment_policy, "星极"));
    deployment_policy.owned["野鬃"] = { 1, false, false };
    assert(bench_operator_can_deploy(deployment_policy, "野鬃"));
    assert(choose_pending_deployment(deployment_policy, 3, { "星极", "野鬃" }) == "野鬃");
    PreparationPolicy undiscovered_gift;
    undiscovered_gift.selected_strategy_id = "band_mech";
    undiscovered_gift.round = 8;
    assert(choose_pending_deployment(undiscovered_gift, 3, { "“暴躁铁皮”" }) == "“暴躁铁皮”");
    assert(undiscovered_gift.owned.empty() && undiscovered_gift.bench_occupied == 0);
    assert(!choose_pending_deployment(undiscovered_gift, 0, { "“暴躁铁皮”" }));
    assert(!choose_pending_deployment(undiscovered_gift, 3, {}));
    undiscovered_gift.selected_strategy_id = "band_takecare";
    assert(!choose_pending_deployment(undiscovered_gift, 3, { "“暴躁铁皮”" }));
    undiscovered_gift.selected_strategy_id = "band_mech";
    undiscovered_gift.owned["“暴躁铁皮”"] = { 1, false, true };
    assert(!choose_pending_deployment(undiscovered_gift, 3, { "“暴躁铁皮”" }));
    const std::vector<TextObservation> reconnect_lobby { { "个人模拟", 0.99, 950, 555 },
                                                         { "断线重连", 0.99, 1120, 655 },
                                                         { "放弃模拟", 0.99, 820, 645 },
                                                         { "功勋兑换处", 0.99, 90, 630 } };
    assert(observe_page(reconnect_lobby, {}).page == Page::Lobby);
    const std::vector<TextObservation> joint_reconnect_lobby { { "联合模拟", .999941, 1122, 550 },
                                                               { "已终止", .99944, 1157, 616 },
                                                               { "断线重连", .999855, 1125, 652 },
                                                               { "协议数据库", .999937, 116, 198 },
                                                               { "功勋兑换处", .999822, 96, 626 } };
    assert(observe_page(joint_reconnect_lobby, {}).page == Page::Lobby);
    const std::vector<TextObservation> ended_reconnect_lobby {
        { "个人模拟", 0.99, 950, 555 },  { "断线重连", 0.99, 1120, 655 },  { "已终止", 0.99, 1157, 616 },
        { "功勋兑换处", 0.99, 90, 630 }, { "协议数据库", 0.99, 116, 198 },
    };
    assert(observe_page(ended_reconnect_lobby, {}).page == Page::Lobby);
    assert(observe_page({ { "断线重连", 0.99, 100, 100 } }, {}).page == Page::Unknown);
    assert(observe_page({ { "登录认证已失效，请重新登录", 0.99, 470, 315 } }, {}).page == Page::AuthenticationExpired);
    assert(parse_shop_level("I") == 1);
    assert(parse_shop_level("Ⅱ") == 2);
    assert(parse_shop_level("III") == 3);
    assert(parse_shop_level(" IV ") == 4);
    assert(parse_shop_level("Ⅴ") == 5);
    assert(parse_shop_level("6") == 6);
    assert(!parse_shop_level("0") && !parse_shop_level("7") && !parse_shop_level("LEVEL") && !parse_shop_level("I川"));
    assert(temporary_elite_battle_growth("伺夜", "叙拉古") == 2);
    assert(temporary_elite_battle_growth("伺夜", "精准") == 2);
    assert(temporary_elite_battle_growth("伺夜", "维多利亚") == 0);
    assert(temporary_elite_battle_growth("复奏", "叙拉古") == 0);
    assert(temporary_elite_battle_growth("未记录", "叙拉古") == 0);
    assert(can_queue_temporary_elite(1, true, true, false, true, false));
    assert(can_queue_temporary_elite(1, true, true, false, false, true));
    assert(!can_queue_temporary_elite(0, true, true, false, true, false));
    assert(!can_queue_temporary_elite(1, false, true, false, true, false));
    assert(!can_queue_temporary_elite(1, true, false, false, true, false));
    assert(!can_queue_temporary_elite(1, true, true, true, true, false));
    assert(!can_queue_temporary_elite(1, true, true, false, false, false));
    PreparationPolicy support_policy;
    support_policy.primary_pact = "莱塔尼亚";
    support_policy.support_pacts = { "奇迹" };
    support_policy.allow_refresh = false;
    support_policy.round = 4;
    support_policy.bench_occupied = 1;
    support_policy.owned = { { "星极", { 1, false, true } } };
    auto support_buy = choose_preparation(support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts());
    auto full_support_policy = support_policy;
    full_support_policy.dynamic_decision_mode = true;
    full_support_policy.deployed_population = 8;
    full_support_policy.full_field_offer_improvements["云迹"] = 0;
    assert(
        choose_preparation(full_support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action !=
        PreparationAction::Buy);
    full_support_policy.full_field_offer_improvements["云迹"] = 250;
    assert(
        choose_preparation(full_support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Buy);
    full_support_policy.full_field_offer_improvements.clear();
    assert(
        choose_preparation(full_support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Buy);
    // Finishing an existing pair remains an independent acquisition route.
    full_support_policy.full_field_offer_improvements["云迹"] = 0;
    full_support_policy.early_board_scores["云迹"] = 100;
    full_support_policy.owned["云迹"] = { 2, false, false };
    assert(
        choose_preparation(full_support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Buy);
    assert(support_buy.action == PreparationAction::Buy && support_buy.name == "云迹");
    support_policy.owned["星极"].deployed = false;
    assert(
        choose_preparation(support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action == PreparationAction::Buy);
    support_policy.support_pacts.clear();
    assert(
        choose_preparation(support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Review);
    support_policy.support_pacts = { "奇迹" };
    support_policy.owned.clear();
    assert(
        choose_preparation(support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Review);
    support_policy.owned = { { "星极", { 1, false, true } }, { "云迹", { 1, false, true } } };
    assert(
        choose_preparation(support_policy, 5, { { "云迹", 3, 0 } }, operator_pacts()).action ==
        PreparationAction::Review);
    support_policy.owned = { { "野鬃", { 2, false, false } } };
    support_policy.support_pacts = { "助力" };
    assert(
        choose_preparation(support_policy, 5, { { "夏栎", 2, 0 } }, operator_pacts()).action ==
        PreparationAction::Review);
    support_policy.owned["野鬃"].deployed = true;
    assert(
        choose_preparation(support_policy, 5, { { "夏栎", 2, 0 } }, operator_pacts()).action == PreparationAction::Buy);
    support_policy.round = 7;
    assert(
        choose_preparation(support_policy, 5, { { "夏栎", 2, 0 } }, operator_pacts()).action == PreparationAction::Buy);
    RoundState state;
    assert(battle_entry_allowed(false, true, 0, false, ""));
    assert(battle_entry_allowed(false, true, 2, true, "special equipment"));
    assert(!battle_entry_allowed(false, true, 2, true, ""));
    assert(!battle_entry_allowed(false, true, 2, false, "ordinary"));
    assert(battle_entry_allowed(true, false, 2, false, ""));
    state.run_id = "solo-1";
    state.round = 1;
    state.funds = 3;
    state.remaining_rounds = 4;
    state.revision = 1;
    state.observation_complete = true;
    state.map_verified = true;
    state.lineup_verified = true;
    state.preparation = true;
    state.ready_verified = true;
    state.remaining_action_budget = 10;
    Candidate income { ActionKind::BuyEquipment, "next-round-income", 3, 0, 0, 2, true, true, true };
    auto decision = Planner::choose(state, { income });
    assert(decision.kind == ActionKind::BuyEquipment);
    assert(Planner::can_execute(state, decision));
    Candidate faction_core { ActionKind::BuyOperator, "Shirayuki-core", 2, 0, 20, 0, true, true, true };
    faction_core.requires_active_pacts = true;
    faction_core.minimum_shop_level = 4;
    state.shop_level = 1;
    assert(Planner::choose(state, { faction_core }).kind == ActionKind::Ready);
    faction_core.active_pacts_verified = true;
    state.shop_level = 4;
    assert(Planner::choose(state, { faction_core }).target == "Shirayuki-core");
    state.can_carry_funds = true;
    // A requested but unverified carry rule must not change ordinary cash handling.
    assert(Planner::choose(state, { income }).kind == ActionKind::BuyEquipment);
    state.carry_rule_verified = true;
    assert(Planner::choose(state, { income }).kind == ActionKind::Ready);
    state.can_carry_funds = false;
    state.remaining_rounds = 0;
    assert(Planner::choose(state, { income }).kind == ActionKind::Ready);
    state.remaining_rounds = 4;
    state.run_id = "solo-2";
    assert(!Planner::can_execute(state, decision));
    state.run_id = "solo-1";
    ++state.revision;
    assert(!Planner::can_execute(state, decision));
    state.survival_at_risk = true;
    Candidate layers { ActionKind::BuyOperator, "stack-engine", 2, 0, 100, 0, true, true, true };
    Candidate tank { ActionKind::BuyOperator, "frontline", 3, 1, 0, 0, true, true, true };
    assert(Planner::choose(state, { layers, income, tank }).target == "frontline");
    assert(Planner::choose(state, { layers, income }).kind == ActionKind::Observe);
    tank.cost = 4;
    assert(Planner::choose(state, { tank }).kind == ActionKind::Observe);
    tank.cost = 3;
    tank.survival_gain = std::numeric_limits<double>::quiet_NaN();
    assert(Planner::choose(state, { tank }).kind == ActionKind::Observe);
    state.survival_at_risk = false;
    state.map_verified = false;
    assert(Planner::choose(state, { layers }).kind == ActionKind::Observe);
    state.map_verified = true;
    state.remaining_action_budget = 0;
    assert(Planner::choose(state, { layers }).kind == ActionKind::Observe);

    ProgressLedger ledger;
    StrategyProgress progress { "band-1", 2, true, false, true };
    Settlement settlement { "run-1", "band-1", true, true, true };
    assert(ledger.apply(settlement, progress));
    assert(*progress.wins == 3);
    assert(!ledger.apply(settlement, progress));
    assert(!ProgressLedger::complete(progress));
    progress.badge_verified = true;
    assert(ProgressLedger::complete(progress));
    StrategyProgress unknown { "band-2", std::nullopt, true, false, true };
    settlement = { "run-2", "band-2", true, true, true };
    assert(!ledger.apply(settlement, unknown));
    StrategyProgress joint_only { "band-3", 2, true, false, false };
    StrategyProgress partial { "band-4", 1, true, false, true };
    assert(ProgressLedger::next_solo({ unknown, joint_only, progress, partial }) == "band-4");
    const StrategyProgress default_without_count { "band_qalaisa", std::nullopt, true, false, true };
    const StrategyProgress conditional_without_count { "band_gain", std::nullopt, true, false, true };
    assert(ProgressLedger::can_schedule_solo(conditional_without_count));
    auto locked_conditional = conditional_without_count;
    locked_conditional.unlocked = false;
    assert(!ProgressLedger::can_schedule_solo(locked_conditional));
    assert(ProgressLedger::next_solo({ conditional_without_count, default_without_count }) == "band_gain");
    assert(ProgressLedger::next_solo({ default_without_count, partial }) == "band-4");
    assert(!ProgressLedger::complete(default_without_count));
    auto default_first_victory = default_without_count;
    default_first_victory.wins = 1;
    assert(
        !ProgressLedger::next_report_confirms_win(default_without_count, default_first_victory, "band_qalaisa", true));
    StrategyProgress claimed_partial { "band-claimed", 2, true, true, true };
    StrategyProgress unclaimed_new { "band-unclaimed", 0, true, false, true };
    assert(ProgressLedger::next_solo({ claimed_partial, unclaimed_new }) == "band-unclaimed");
    const StrategyProgress near_orange { "band-near-orange", 2, true, false, true };
    const StrategyProgress pending_mark { "band-pending-mark", 3, true, false, true };
    const StrategyProgress near_silver { "band-near-silver", 5, true, false, true };
    assert(ProgressLedger::next_solo({ partial, unclaimed_new, near_orange }) == "band-near-orange");
    assert(ProgressLedger::next_solo({ pending_mark, near_orange }) == "band-near-orange");
    assert(ProgressLedger::next_solo({ near_orange, near_silver }) == "band-near-silver");
    const StrategyProgress before_report { "band_amiya", 2, true, false, true };
    auto after_report = before_report;
    after_report.wins = 3;
    assert(ProgressLedger::next_report_confirms_win(before_report, after_report, "band_amiya", true));
    assert(!ProgressLedger::complete(after_report));
    assert(!ProgressLedger::next_report_confirms_win(before_report, after_report, "band_mech", true));
    assert(!ProgressLedger::next_report_confirms_win(before_report, after_report, "band_amiya", false));
    after_report.wins = 4;
    assert(!ProgressLedger::next_report_confirms_win(before_report, after_report, "band_amiya", true));
    after_report.wins = 2;
    assert(!ProgressLedger::next_report_confirms_win(before_report, after_report, "band_amiya", true));
    after_report.wins = 3;
    after_report.badge_verified = true;
    assert(ProgressLedger::complete(after_report));
    assert(!ProgressLedger::silver_complete(after_report));
    assert(!ProgressLedger::can_schedule_solo(after_report));
    assert(ProgressLedger::can_schedule_solo(after_report, true));
    assert(ProgressLedger::next_solo({ after_report }, true) == after_report.band_id);
    assert(ProgressLedger::next_solo({ after_report, near_orange }, true) == near_orange.band_id);
    auto completed_silver_progress = after_report;
    completed_silver_progress.wins = 6;
    assert(!ProgressLedger::silver_complete(completed_silver_progress));
    completed_silver_progress.silver_badge_verified = true;
    assert(ProgressLedger::silver_complete(completed_silver_progress));
    assert(!ProgressLedger::next_solo({ completed_silver_progress }, true));
    settlement = { "run-3", "band-4", true, false, true };
    assert(!ledger.apply(settlement, partial));
    settlement.victory = true;
    settlement.strategy_credit_verified = false;
    assert(!ledger.apply(settlement, partial));

    const json::object smith_two_wins { { "band_id", "band_smith" },
                                        { "wins_known", true },
                                        { "wins", 2 },
                                        { "unlocked_verified", true },
                                        { "badge_verified", false } };
    json::object targeted_report { { "target_band_id", "band_smith" },
                                   { "target_progress_verified", true },
                                   { "strategies", json::array { smith_two_wins } } };
    const auto verified_priority = find_strategy_report_progress(targeted_report, "band_smith");
    assert(verified_priority && verified_priority->wins == 2 && ProgressLedger::can_schedule_solo(*verified_priority));
    assert(!find_strategy_report_progress(targeted_report, "band_gain"));
    targeted_report["target_progress_verified"] = false;
    assert(!find_strategy_report_progress(targeted_report, "band_smith"));
    targeted_report["target_progress_verified"] = true;
    targeted_report["strategies"] = json::array { smith_two_wins, smith_two_wins };
    assert(!find_strategy_report_progress(targeted_report, "band_smith"));
    auto smith_unknown = smith_two_wins;
    smith_unknown["wins_known"] = false;
    targeted_report["strategies"] = json::array { smith_unknown };
    const auto unknown_baseline = find_strategy_report_progress(targeted_report, "band_smith");
    assert(unknown_baseline && !unknown_baseline->wins);
    assert(ProgressLedger::can_schedule_solo(*unknown_baseline));
    assert(!ProgressLedger::next_report_confirms_win(*unknown_baseline, *verified_priority, "band_smith", true));
    auto smith_locked = smith_two_wins;
    smith_locked["unlocked_verified"] = false;
    targeted_report["strategies"] = json::array { smith_locked };
    assert(!find_strategy_report_progress(targeted_report, "band_smith"));
    auto smith_badge = smith_two_wins;
    smith_badge["wins"] = 3;
    smith_badge["badge_verified"] = true;
    targeted_report["strategies"] = json::array { smith_badge };
    const auto already_complete = find_strategy_report_progress(targeted_report, "band_smith");
    assert(already_complete && !ProgressLedger::can_schedule_solo(*already_complete));
    targeted_report["target_band_id"] = "";
    targeted_report["target_progress_verified"] = false;
    assert(find_strategy_report_progress(targeted_report, "band_smith")->wins == 3);

    ProgressStore store("bilibili-account-A", "act3autochess");
    assert(store.reconcile({ "band-4", 1, true, false, true }));
    settlement = { "persistent-run", "band-4", true, true, true };
    assert(store.credit(settlement));
    auto checkpoint = store.snapshot();
    ProgressStore resumed("bilibili-account-A", "act3autochess");
    assert(resumed.restore(checkpoint));
    assert(!resumed.credit(settlement));
    assert(resumed.strategies().front().wins == 2);
    ProgressStore other_account("bilibili-account-B", "act3autochess");
    assert(!other_account.restore(checkpoint));
    ProgressStore other_season("bilibili-account-A", "other-season");
    assert(!other_season.restore(checkpoint));
    auto malformed = checkpoint;
    malformed["schema_version"] = 2;
    assert(!resumed.restore(malformed));
    assert(resumed.strategies().front().wins == 2);
    assert(!store.reconcile({ "invalid-badge", 2, true, true, true }));
    ProgressStore silver_store("bilibili-account-A", "act3autochess");
    assert(silver_store.reconcile({ "silver-band", 6, true, true, true }));
    ProgressStore silver_resumed("bilibili-account-A", "act3autochess");
    assert(silver_resumed.restore(silver_store.snapshot()));
    assert(silver_resumed.strategies().front().wins == 6);
    assert(ProgressLedger::complete(silver_resumed.strategies().front()));
    assert(!silver_resumed.reconcile({ "invalid-count", -1, true, false, true }));
    assert(silver_store.credit({ "seventh-win", "silver-band", true, true, true }));
    assert(silver_resumed.restore(silver_store.snapshot()));
    assert(silver_resumed.strategies().front().wins == 7);
    assert(!silver_resumed.credit({ "seventh-win", "silver-band", true, true, true }));
    const StrategyProgress later_report { "silver-band", 14, true, true, true };
    assert(silver_resumed.reconcile(later_report));
    assert(ProgressLedger::complete(later_report));
    assert(!ProgressLedger::can_schedule_solo(later_report));
    assert(ProgressLedger::next_report_confirms_win(
        { "silver-band", 13, true, true, true }, later_report, "silver-band", true));
    StrategyProgress silver_progress { "silver-band", 5, true, false, true };
    assert(ledger.apply({ "silver-win", "silver-band", true, true, true }, silver_progress));
    assert(silver_progress.wins == 6 && !ProgressLedger::complete(silver_progress));
    const StrategyProgress before_silver { "silver-band", 5, true, false, true };
    assert(ProgressLedger::can_schedule_solo(before_silver));
    assert(!ProgressLedger::can_schedule_solo(silver_progress));
    assert(ProgressLedger::next_report_confirms_win(before_silver, silver_progress, "silver-band", true));
    assert(!ProgressLedger::can_schedule_solo(after_report));
    assert(store.reconcile({ "unknown-wins", std::nullopt, true, false, true }));
    settlement.band_id = "unknown-wins";
    settlement.run_id = "unknown-run";
    assert(!store.credit(settlement));

    auto file = std::filesystem::current_path();
    file /= "MAA-SPAProgress-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    auto temporary = file;
    temporary += ".tmp";
    auto backup = file;
    backup += ".bak";
    const bool saved = store.save(file);
    if (!saved) {
        std::cerr << "Failed to save checkpoint: " << file << " errno=" << errno << '\n';
    }
    assert(saved);
    ProgressStore disk("bilibili-account-A", "act3autochess");
    assert(disk.load(file));
    settlement = { "persistent-run", "band-4", true, true, true };
    assert(!disk.credit(settlement));
    settlement.run_id = "persistent-run-2";
    assert(disk.credit(settlement));
    assert(disk.save(file));
    assert(disk.load(file));
    assert(!disk.credit(settlement));
    assert(!other_account.load(file));
    assert(!other_account.save(file));
    // Simulate interruption after a complete new checkpoint is written but before promotion.
    std::filesystem::rename(file, temporary);
    assert(disk.load(file));
    assert(!disk.credit(settlement));
    std::filesystem::remove(temporary);
    assert(disk.load(file));
    // The remaining backup is the prior checkpoint, not a fabricated empty ledger.
    assert(disk.strategies().front().wins == 2);
    std::filesystem::remove(backup);
    assert(!disk.load(file));

    const auto identities = strategy_identities();
    assert(identities.size() == 61);
    std::vector<TextObservation> report { { "策略报告", 0.95, 700, 45 },
                                          { "初始生命值25", 0.95, 40, 440 },
                                          { "阿米娅", 0.95, 240, 390 },
                                          { "【众志合一】", 0.95, 40, 480 },
                                          { "已通过模拟2次", 0.95, 200, 160 } };
    assert(
        observe_page(
            { { "确认本局信息", 0.99, 450, 25 }, { "核心盟约", 0.99, 70, 140 }, { "准备就绪", 0.99, 1050, 650 } },
            identities)
            .page == Page::RunSetup);
    assert(
        observe_page({ { "请选择策略", 0.99, 940, 25 }, { "泛用型策略", 0.99, 720, 140 } }, identities).page ==
        Page::RunSetup);
    assert(
        observe_page(
            { { "悬赏决策", 0.99, 180, 30 },
              { "选定后将无法更改", 0.99, 370, 65 },
              { "为自身接下来两场作战添加1只敌人", 0.99, 180, 360 } },
            identities)
            .page == Page::BountySelection);
    assert(observe_page({ { "请选择奖励", 0.99, 1030, 105 } }, identities).page == Page::BountySelection);

    // Official risk after round 8 exposes six bounties and a timed turn.
    const std::vector<TextObservation> orange_hud_bounty {
        { "悬赏決策|", .846, 182, 30 },           { "选定悬赏目标，获取额外奖励。", .999, 368, 35 },
        { "当前轮到你决策", .999, 829, 30 },      { "倒计时结束仍未选定将自动分配", .999, 368, 56 },
        { "悬赏·飞行I", .92, 284, 138 },          { "悬赏·持续I", .94, 626, 138 },
        { "悬赏·损伤ⅡI", .92, 968, 138 },         { "悬赏·特异IⅢ", .89, 285, 438 },
        { "悬赏·频次ⅡI", .85, 626, 436 },         { "悬赏·折射ⅡI", .93, 968, 434 },
        { "将其击倒者获得1资金", .97, 182, 234 }, { "将其击倒者获得1资金", .99, 526, 234 },
        { "将其击倒者获得2资金", .99, 866, 232 }, { "将其击倒者获得3资金", .99, 184, 530 },
        { "将其击倒者获得2资金", .99, 526, 530 }, { "将其击倒者获得2资金", .99, 868, 530 },
    };
    assert(observe_page(orange_hud_bounty, {}).page == Page::BountySelection);
    assert(supply_own_turn(orange_hud_bounty) == true);
    const auto orange_bounty_offers = observe_reward_card_offers(orange_hud_bounty);
    assert(orange_bounty_offers.size() == 6);
    assert(orange_bounty_offers[1].title == "悬赏·持续I" && bounty_reward(orange_bounty_offers[1].description) == 1);
    assert(orange_bounty_offers[5].title == "悬赏·折射ⅡI" && bounty_reward(orange_bounty_offers[5].description) == 2);
    auto missing_auto_assignment = orange_hud_bounty;
    missing_auto_assignment.erase(missing_auto_assignment.begin() + 3);
    assert(observe_page(missing_auto_assignment, {}).page != Page::BountySelection);

    const std::vector<TextObservation> orange_hud_tactical {
        { "战术决策|", .84, 178, 30 },
        { "进行协同调整，做好迎战准备。", .999, 366, 34 },
        { "当前轮到你决策", .999, 829, 30 },
        { "倒计时结束仍未选定将自动分配", .999, 368, 56 },
        { "整备", .999, 282, 137 },
        { "补给", .999, 624, 136 },
        { "补给", .999, 966, 137 },
        { "你接下来的2次刷新变为免费", .99, 526, 210 },
        { "你接下来的2次刷新变为免费", .99, 869, 213 },
    };
    assert(observe_page(orange_hud_tactical, {}).page == Page::TacticalDecision);
    assert(supply_own_turn(orange_hud_tactical) == true);
    const auto orange_tactical_offers = observe_reward_card_offers(orange_hud_tactical);
    assert(choose_tactical_adjustment(orange_tactical_offers, "炎", {}, 2) == 1);
    auto missing_tactical_explanation = orange_hud_tactical;
    missing_tactical_explanation.erase(missing_tactical_explanation.begin() + 1);
    assert(observe_page(missing_tactical_explanation, {}).page != Page::TacticalDecision);

    const std::vector<TextObservation> timed_bounty {
        { "悬赏决策", .93, 180, 27 },
        { "选定悬赏目标，获取额外奖励。", .99, 368, 35 },
        { "倒计时结束仍未选定将自动分配", .99, 368, 56 },
        { "当前轮到你决策", .99, 946, 31 },
        { "悬赏·隐匿I", .98, 282, 136 },
        { "悬赏·特异Ⅲ", .98, 626, 138 },
        { "悬赏·损伤Ⅱ", .95, 968, 138 },
        { "将其击倒者获得1资金", .99, 184, 234 },
        { "将其击倒者获得3资金", .99, 526, 232 },
        { "击倒者获得2资金", .99, 868, 234 },
        { "悬赏·特异Ⅲ", .97, 284, 434 },
        { "悬赏·折射ⅡI", .92, 625, 434 },
        { "悬赏·特异I", .98, 966, 434 },
        { "将其击倒者获得3资金", .99, 185, 530 },
        { "士队长，将其击倒者获得2资金", .99, 526, 530 },
        { "α，将其击倒者获得1资金", .99, 865, 529 },
    };
    assert(observe_page(timed_bounty, identities).page == Page::BountySelection);
    assert(supply_own_turn(timed_bounty) == true);
    const auto timed_cards = observe_reward_card_offers(timed_bounty);
    assert(timed_cards.size() == 6);
    assert(timed_cards[1].title == timed_cards[3].title && timed_cards[1].slot == 1 && timed_cards[3].slot == 3);
    assert(timed_cards[5].title == "悬赏·特异I" && timed_cards[5].slot == 5);
    assert(bounty_reward(timed_cards[5].description) == 1);
    auto another_turn = timed_bounty;
    another_turn[3].text = "队友正在决策";
    assert(observe_page(another_turn, identities).page == Page::BountySelection);
    assert(supply_own_turn(another_turn) == false);
    auto no_turn_marker = timed_bounty;
    no_turn_marker.erase(no_turn_marker.begin() + 3);
    assert(observe_page(no_turn_marker, identities).page == Page::BountySelection);
    assert(!supply_own_turn(no_turn_marker));

    assert(acquired_operator_names().size() == 25);
    for (const auto& name : acquired_operator_names()) {
        assert(acquired_effects(name, false, 1) && acquired_effects(name, true, 6));
    }
    assert(!acquired_effects("角峰", false, 2));
    assert(!acquired_effects("矩", false));
    assert(acquired_effects("矩", true, 6)->at(0).amount == 12);
    const auto logos_acquired = acquired_effects("逻各斯", true);
    assert(logos_acquired->at(0).target == "奥术" && logos_acquired->at(0).amount == 20);
    assert(logos_acquired->at(1).target == "远见" && logos_acquired->at(1).amount == 10);
    assert(acquired_effects("极光", false)->at(0).requires_observed_amount);
    assert(acquired_effects("凯瑟琳", true)->at(0).randomized_quality);
    assert(acquired_effects("乌有", false)->at(0).kind == AcquiredEffectKind::Equipment);
    assert(acquired_effects("摆渡人", false)->size() == 2);
    assert(investor_acquisition_repeats(2, 100) == 1);
    assert(investor_acquisition_repeats(3, std::nullopt) == 1);
    assert(investor_acquisition_repeats(3, 0) == 2);
    assert(investor_acquisition_repeats(3, 99) == 2);
    assert(investor_acquisition_repeats(3, 100) == 3);
    const auto& guides = strategy_guide_routes();
    const auto reverse = std::ranges::find(guides, "reverse", &StrategyGuideRoute::guide_id);
    assert(reverse != guides.end() && guide_pacts_available(*reverse, {}));
    for (const auto* disabled : { "炎", "奇迹", "远见", "投资人" }) {
        assert(!guide_pacts_available(*reverse, { disabled }));
    }
    for (const auto& [name, gift] : std::vector<std::pair<std::string, std::string>> { { "承曦格雷伊", "精准狙击镜" },
                                                                                       { "车尔尼", "莱塔尼亚小鼓" },
                                                                                       { "卡涅利安", "迅捷作战粮" },
                                                                                       { "耶拉", "谢拉格不融冰" },
                                                                                       { "乌有", "盟约之币" },
                                                                                       { "奥尔佳", "乌萨斯呼吸器" } }) {
        assert(acquired_equipment_hints(name, false) == std::vector<std::string> { gift });
        // Two elite gifts still produce one discovery key, not two verified items.
        assert(acquired_equipment_hints(name, true) == std::vector<std::string> { gift });
    }
    for (const auto* name : { "角峰", "矩", "凯瑟琳", "缪尔赛思", "极光" }) {
        assert(acquired_equipment_hints(name, false).empty());
        assert(acquired_equipment_hints(name, true).empty());
    }
    const auto result_page = observe_page(
        { { "模拟完成", 0.99, 160, 200 },
          { "通过回合", 0.99, 50, 280 },
          { "返回主页", 0.99, 1080, 650 },
          { "规程等级3", 0.99, 210, 150 },
          { "14", 0.99, 40, 297 } },
        identities);
    assert(
        result_page.page == Page::Result && result_page.result_completed && !result_page.result_interrupted &&
        result_page.passed_rounds == 14 && result_page.result_difficulty == 3);
    const auto partial_result = observe_page(
        { { "模拟完成", 0.99, 160, 200 },
          { "通过回合", 0.99, 50, 280 },
          { "返回主页", 0.99, 1080, 650 },
          { "13", 0.99, 40, 310 } },
        identities);
    assert(partial_result.page == Page::Result && partial_result.passed_rounds == 13);
    assert(!partial_result.result_difficulty);
    std::vector<TextObservation> quick_result_texts { { "极速模拟", .999, 208, 153 },
                                                      { "模拟完成", .999, 160, 189 },
                                                      { "通过回合", .999, 49, 270 },
                                                      { "返回主页", .999, 1025, 640 },
                                                      { "9", .999, 65, 305 } };
    const auto quick_result = observe_page(quick_result_texts, identities);
    assert(quick_result.page == Page::Result && quick_result.result_completed && quick_result.passed_rounds == 9);
    assert(
        !quick_result.result_joint && !quick_result.result_difficulty &&
        quick_result.result_difficulty_name == "极速模拟");
    quick_result_texts[0].score = .89;
    assert(observe_page(quick_result_texts, identities).result_difficulty_name.empty());
    quick_result_texts[0].score = .999;
    quick_result_texts[0].x = 900;
    assert(observe_page(quick_result_texts, identities).result_difficulty_name.empty());
    quick_result_texts[0].x = 208;
    quick_result_texts.push_back({ "规程等级3", .999, 210, 150 });
    assert(observe_page(quick_result_texts, identities).contradictory);
    std::vector<TextObservation> joint_summary_texts {
        { "险境模拟", .999, 198, 150 },    { "模拟完成", .999, 158, 187 }, { "通过回合", .999, 48, 270 },
        { "14", .999, 40, 297 },           { "下一步", .999, 1040, 639 },  { "55", .999, 1166, 52 },
        { "Dr.Test#1234", .999, 184, 467 }
    };
    const auto joint_summary = observe_page(joint_summary_texts, identities);
    assert(
        joint_summary.page == Page::ResultSummary && !joint_summary.result_completed && !joint_summary.passed_rounds);
    assert(joint_summary.personal_passed_rounds == 14 && joint_summary.personal_result_completed);
    assert(joint_summary.personal_result_identity == "Dr.Test#1234");
    assert(joint_summary.personal_result_difficulty_name == "险境模拟");
    auto conflicting_summary = joint_summary_texts;
    conflicting_summary.push_back({ "13", .999, 42, 299 });
    assert(observe_page(conflicting_summary, identities).contradictory);
    assert(!observe_page(conflicting_summary, identities).personal_passed_rounds);
    assert(lifecycle_next({ "result_summary" }) == "MiniGame@SPA@ResultSummaryNext");
    joint_summary_texts[1].text = "模拟中断";
    assert(observe_page(joint_summary_texts, identities).page == Page::ResultSummary);
    joint_summary_texts[4].score = .3;
    assert(observe_page(joint_summary_texts, identities).page != Page::ResultSummary);
    const std::vector<TextObservation> disconnected_summary {
        { "标准模拟", .999, 208, 153 }, { "模拟中断", .999, 160, 191 }, { "中断连接", .999, 109, 309 },
        { "下一步", .999, 1040, 639 }, { "Dr.Test#1234", .999, 182, 465 }, { "57", .999, 188, 546 },
        { "7", .985, 119, 331 }
    };
    const auto disconnected = observe_page(disconnected_summary, identities);
    assert(disconnected.page == Page::ResultSummary && disconnected.personal_result_interrupted);
    assert(!disconnected.personal_result_completed && !disconnected.personal_passed_rounds);
    assert(disconnected.personal_result_difficulty_name == "标准模拟");
    const std::vector<TextObservation> joint_team_waiting {
        { "尚在模拟中", .998, 14, 663 }, { "标准模拟", .999, 76, 622 }, { "返回主页", .999, 1110, 653 },
        { "中断连接", .999, 162, 414 }
    };
    const auto waiting_team = observe_page(joint_team_waiting, identities);
    assert(waiting_team.page == Page::JointTeamWaiting && !settlement_text_verified(waiting_team));
    assert(lifecycle_next({ "joint_team_waiting" }) == "MiniGame@SPA@LifecycleWait");
    const std::vector<TextObservation> result_reconnecting {
        { "模拟完成", .999, 26, 668 },
        { "通过回合", .999, 728, 407 },
        { "返回主页", .999, 854, 674 },
        { "等待重新连接中……", .999, 565, 627 },
    };
    const auto reconnecting = observe_page(result_reconnecting, identities);
    assert(reconnecting.page == Page::Reconnecting && !settlement_text_verified(reconnecting));
    assert(!reconnecting.reconnecting_solo_summary);
    assert(lifecycle_next({ "reconnecting" }) == "MiniGame@SPA@LifecycleWait");
    auto cleared_reconnect = result_reconnecting;
    cleared_reconnect.pop_back();
    assert(observe_page(cleared_reconnect, identities).page == Page::Result);
    // The N12 summary underneath the reconnect overlay had no actionable
    // return control. Keep the result visible in the log without crediting it.
    std::vector<TextObservation> reconnecting_solo {
        { "规程等级12", .999935, 201, 152 }, { "模拟完成", .999892, 161, 191 }, { "通过回合", .999920, 49, 270 },
        { "14", .999944, 44, 299 },          { "14", .999994, 1113, 526 },      { "等待重新连接中", .999492, 566, 627 },
    };
    const auto blocked_solo = observe_page(reconnecting_solo, identities);
    assert(blocked_solo.page == Page::Reconnecting && !settlement_text_verified(blocked_solo));
    assert(blocked_solo.reconnecting_solo_summary && blocked_solo.reconnecting_solo_summary->completed);
    assert(blocked_solo.reconnecting_solo_summary->difficulty == 12);
    assert(blocked_solo.reconnecting_solo_summary->passed_rounds == 14);
    reconnecting_solo.push_back({ "13", .999, 45, 300 });
    assert(!observe_page(reconnecting_solo, identities).reconnecting_solo_summary);
    reconnecting_solo.pop_back();
    reconnecting_solo[0].text = "险境模拟";
    assert(!observe_page(reconnecting_solo, identities).reconnecting_solo_summary);
    reconnecting_solo[0].text = "规程等级12";
    reconnecting_solo[1].text = "模拟中断";
    const auto blocked_interruption = observe_page(reconnecting_solo, identities);
    assert(
        blocked_interruption.reconnecting_solo_summary && !blocked_interruption.reconnecting_solo_summary->completed);
    assert(observe_page({ { "尚在模拟中", .999, 436, 412 }, { "返回主页", .999, 1110, 653 } }, identities).page !=
           Page::JointTeamWaiting);
    std::vector<TextObservation> joint_result_texts {
        { "模拟完成", .999, 24, 659 },  { "同盟通过回合", .999, 246, 611 },
        { "返回主页", .999, 865, 656 }, { "继续搜寻", .999, 1110, 651 },
        { "险境模拟", .999, 52, 611 },  { "14", .999, 270, 643 },
        { "通过回合", .999, 434, 411 }, { "4", .999, 532, 411 }
    };
    const auto joint_result = observe_page(joint_result_texts, identities);
    assert(joint_result.page == Page::Result && joint_result.result_joint && joint_result.result_completed);
    assert(joint_result.passed_rounds == 14 && joint_result.result_difficulty_name == "险境模拟");
    assert(!joint_result.result_difficulty); // Never credit this as solo regulation 2 or 14.
    joint_result_texts.push_back({ "13", .999, 270, 643 });
    const auto contradictory_joint_result = observe_page(joint_result_texts, identities);
    assert(contradictory_joint_result.contradictory && !contradictory_joint_result.passed_rounds);
    assert(contradictory_joint_result.result_difficulty_name.empty());
    const auto interrupted_result = observe_page(
        { { "模拟中断", 0.99, 160, 200 },
          { "通过回合", 0.99, 50, 280 },
          { "返回主页", 0.99, 1080, 650 },
          { "规程等级14", 0.99, 210, 150 },
          { "4", 0.99, 40, 297 } },
        identities);
    assert(
        interrupted_result.page == Page::Result && !interrupted_result.result_completed &&
        interrupted_result.result_interrupted && interrupted_result.passed_rounds == 4 &&
        interrupted_result.result_difficulty == 14);
    auto observed = observe_page(report, identities);
    assert(observed.page == Page::StrategyReport);
    assert(observed.band_id == "band_amiya");
    assert(observed.wins == 2);
    report.pop_back();
    assert(!observe_page(report, identities).wins);
    report.push_back({ "已通过模拟3次", 0.4, 200, 160 });
    assert(!observe_page(report, identities).wins);
    report.push_back({ "已通过模拟2次", 0.95, 200, 160 });
    report.push_back({ "已通过模拟3次", 0.95, 200, 160 });
    observed = observe_page(report, identities);
    assert(observed.contradictory && !observed.band_id && !observed.wins);
    const std::vector<TextObservation> badge_capture { { "策略报告", .999943, 749, 33 },
                                                       { "阿米娅", .999810, 242, 374 },
                                                       { "初始生命值25", .996868, 58, 434 },
                                                       { "【众志合一】", .973313, 48, 471 },
                                                       { "已通过模拟3次", .999938, 237, 156 } };
    const StrategyIdentity amiya { "band_amiya", "众志合一", "阿米娅" };
    // Round 13 Bilibili OCR: equipping a Pact Coin on Katherine opens
    // the destructive replacement prompt over the preparation screen.
    std::vector<TextObservation> replace_equipment {
        { "装备已满，请选择已穿戴装备销毁并", .999161, 829, 203 },
        { "替换", .998611, 826, 227 },
        { "销毁并替换", .961620, 825, 581 },
        { "销毁并替换", .977998, 1093, 581 },
        { "准备就绪", .99, 1165, 103 },
        { "剩余可放置角色：0", .99, 1108, 455 },
        { "回合", .99, 445, 21 },
    };
    assert(observe_page(replace_equipment, {}).page == Page::EquipmentReplacement);
    replace_equipment[0].y = 500;
    assert(observe_page(replace_equipment, {}).page != Page::EquipmentReplacement);
    assert(strategy_badge_report_text_verified(badge_capture, amiya, 3));
    auto report_without_counter = badge_capture;
    report_without_counter.pop_back();
    assert(strategy_report_identity_text_verified(report_without_counter, amiya));
    assert(!strategy_report_progress_text_verified(report_without_counter, amiya, 0));
    assert(strategy_report_unlock_text_verified(report_without_counter, amiya, 25));
    auto split_life = report_without_counter;
    split_life[2].text = "初始生命值";
    assert(!strategy_report_unlock_text_verified(split_life, amiya, 25));
    split_life.push_back({ "25", .99, 160, 436 });
    assert(strategy_report_unlock_text_verified(split_life, amiya, 25));
    assert(!strategy_report_unlock_text_verified(split_life, amiya, 28));
    split_life.push_back({ "28", .99, 162, 435 });
    assert(!strategy_report_unlock_text_verified(split_life, amiya, 25));
    report_without_counter[3].text = "【食腐之蝶】";
    assert(!strategy_report_identity_text_verified(report_without_counter, amiya));
    auto wrong_badge = badge_capture;
    wrong_badge.back().x = 585;
    assert(!strategy_badge_report_text_verified(wrong_badge, amiya, 3));
    wrong_badge = badge_capture;
    wrong_badge.push_back({ "已通过模拟2次", .95, 237, 156 });
    assert(!strategy_badge_report_text_verified(wrong_badge, amiya, 3));
    wrong_badge = badge_capture;
    wrong_badge[1].text = "阿";
    assert(!strategy_badge_report_text_verified(wrong_badge, amiya, 3));
    auto silver_report = badge_capture;
    silver_report.back().text = "已通过模拟6次";
    observed = observe_page(silver_report, identities);
    assert(observed.page == Page::StrategyReport && observed.band_id == amiya.band_id && observed.wins == 6);
    assert(strategy_badge_report_text_verified(silver_report, amiya, 6));
    assert(!strategy_badge_report_text_verified(silver_report, amiya, 3));
    assert(!strategy_badge_report_text_verified(badge_capture, amiya, 6));
    silver_report.back().text = "已通过模拟5次";
    assert(observe_page(silver_report, identities).wins == 5);
    assert(!strategy_badge_report_text_verified(silver_report, amiya, 6));
    // Replay OCR from the Bilibili strategy report. The visible count
    // continues increasing after the six-win silver mark.
    std::vector<TextObservation> nymph_report {
        { "策略报告", 1.0, 749, 33 },
        { "妮芙", 1.0, 253, 374 },
        { "初始生命值28", 1.0, 58, 435 },
        { "【溃心领域】", .99, 48, 472 },
        { "已通过模拟14次", 1.0, 233, 156 },
    };
    const StrategyIdentity nymph { "band_dance", "溃心领域", "妮芙" };
    const StrategyIdentity followers { "band_random", "好多委托！", "“追随者们”" };
    std::vector<TextObservation> follower_report {
        { "策略报告", 1.0, 749, 33 },
        { "“追随者们”", 1.0, 220, 373 },
        { "初始生命值21", .99, 58, 434 },
        { "【好多委托!】", .95, 46, 469 },
    };
    assert(observe_page(follower_report, { followers }).band_id == followers.band_id);
    assert(strategy_report_unlock_text_verified(follower_report, followers, 21));
    follower_report.back().text = "【好多委托?】";
    assert(!observe_page(follower_report, { followers }).band_id);
    assert(!strategy_report_unlock_text_verified(follower_report, followers, 21));

    // Latest Bilibili report. Locked cards hide their portrait title; the
    // one-line requirement and on-screen counter are the usable evidence.
    std::vector<TextObservation> locked_support {
        { "策略报告", .9999, 749, 33 },
        { "???", .714, 241, 374 },
        { "初始生命值", .967, 61, 436 },
        { "通关时的结算阵容中，包含任意3名【助力】干员解锁（0/1)", .978, 40, 472 },
    };
    const auto unlock_goal = strategy_report_locked_progress(locked_support);
    assert(unlock_goal && unlock_goal->band_id == "band_limit" && unlock_goal->current == 0 &&
           unlock_goal->required == 1);
    auto invalid_unlock = locked_support;
    invalid_unlock.back().text = "通关时的结算阵容中，包含任意3名【助力】干员解锁（1/1）";
    assert(!strategy_report_locked_progress(invalid_unlock));
    invalid_unlock.back().text = "通关【绝境模拟】解锁（0/1）";
    assert(!strategy_report_locked_progress(invalid_unlock)); // Two strategies share the condition.
    locked_support[1].text = "坚雷";
    assert(!strategy_report_locked_progress(locked_support));
    observed = observe_page(nymph_report, { nymph });
    assert(observed.page == Page::StrategyReport && !observed.contradictory &&
           observed.band_id == nymph.band_id && observed.wins == 14);
    assert(strategy_badge_report_text_verified(nymph_report, nymph, 14));
    nymph_report.push_back({ "已通过模拟8次", 1.0, 238, 156 });
    assert(observe_page(nymph_report, { nymph }).contradictory);
    assert(!strategy_badge_report_text_verified(nymph_report, nymph, 14));
    nymph_report.pop_back();
    nymph_report.back().text = "已通过模拟99999999999999999999次";
    assert(observe_page(nymph_report, { nymph }).contradictory);
    std::vector<TextObservation> difficulty { { "请选择模拟难度", 0.95, 900, 25 },
                                              { "开始模拟", 0.95, 1000, 650 },
                                              { "规程等级13", 0.95, 25, 650 },
                                              { "规程等级14", 0.95, 950, 230 } };
    observed = observe_page(difficulty, identities);
    assert(observed.page == Page::Difficulty && observed.selected_difficulty == 13);
    // OCR captured from a real joint selector parked on the training row.
    std::vector<TextObservation> joint_training {
        { "请选择模拟难度", .999424, 1021, 23 },
        { "险境模拟", .949041, 1009, 71 },
        { "标准模拟", .999943, 996, 189 },
        { "入门协议", .999948, 1005, 307 },
        { "当前选择", .999981, 770, 334 },
        { "开始训练", .999342, 1077, 637 },
        { "模拟强度", .999224, 157, 648 },
        { "入门协议", .980425, 29, 676 },
        { "用以熟悉协议内容的模式", .999874, 141, 682 },
    };
    observed = observe_page(joint_training, identities);
    assert(observed.page == Page::Difficulty && observed.selected_difficulty == JointTrainingDifficulty);
    assert(!valid_difficulty_request(JointTrainingDifficulty, 4));
    assert(joint_difficulty_from_label("标准模拟") == 1);
    const std::vector<TextObservation> local_wait {
        { "作战结束,等待队友完成作战", .99, 548, 660 },
    };
    assert(joint_local_wave_finished(local_wait));
    const std::vector<TextObservation> split_wait {
        { "作战结束", .99, 548, 660 },
        { "等待队友完成作战", .99, 626, 658 },
    };
    assert(joint_local_wave_finished(split_wait));
    auto observed_teammate = local_wait;
    observed_teammate.push_back({ "队友#2935", .998201, 598, 606 });
    assert(joint_teammate_view(observed_teammate) == "队友#2935");
    assert(!joint_local_wave_finished(observed_teammate));
    assert(!joint_teammate_view({ { "队友#2935", .998201, 730, 484 } }));
    assert(!joint_teammate_view({ { "队友#2O35", .998201, 598, 606 } }));
    observed_teammate = local_wait;
    observed_teammate.push_back({ "层数叠加已禁用", .99, 590, 82 });
    assert(joint_auxiliary_battle(observed_teammate));
    assert(!joint_local_wave_finished(observed_teammate));
    assert(!joint_local_wave_finished({ { "等待队友完成作战", .99, 626, 658 } }));
    assert(joint_difficulty_scroll(1, JointTrainingDifficulty, 0, 2) == DifficultyScroll::Hold);
    assert(joint_difficulty_scroll(1, JointTrainingDifficulty, 0, 0) == DifficultyScroll::Higher);
    assert(joint_difficulty_scroll(1, JointTrainingDifficulty, {}, {}) == DifficultyScroll::Higher);
    assert(joint_difficulty_scroll(1, 4, 2, 4) == DifficultyScroll::Lower);
    auto joint_standard_selector = joint_training;
    joint_standard_selector[5].text = "开始搜寻";
    joint_standard_selector[7].text = "标准模拟";
    observed = observe_page(joint_standard_selector, identities);
    assert(observed.page == Page::Difficulty && observed.selected_difficulty == 1);
    joint_training[7].text = "标准模拟";
    assert(!observe_page(joint_training, identities).selected_difficulty);
    joint_standard_selector.push_back({ "入门协议", .99, 29, 680 });
    observed = observe_page(joint_standard_selector, identities);
    assert(observed.contradictory && !observed.selected_difficulty);
    std::vector<TextObservation> preparation {
        { "准备就绪", 0.99, 1165, 103 }, { "刷新", 0.99, 1192, 446 },
        { "冻结", 0.99, 1044, 446 },     { "剩余可放置角色：6", 0.99, 1109, 378 },
        { "回合", 0.99, 445, 21 },       { "1", 0.99, 489, 23 },
        { "C", 0.99, 1192, 520 }
    };
    observed = observe_page(preparation, identities);
    assert(observed.page == Page::Preparation && observed.round == 1 && observed.remaining_deployment == 6);
    assert(!observed.funds);
    const std::vector<TextObservation> official_joint_round_seven {
        { "准备就绪", .999, 1161, 99 }, { "刷新", .999, 1196, 446 },
        { "冻结", .999, 1044, 446 },    { "剩余可放置角色：2", .998, 1110, 378 },
        { "回合", .999, 425, 23 },      { "7", .995423, 489, 23 },
        { "10", .999824, 1154, 514 },   { "5", .943102, 1234, 526 },
        { "10", .65, 1180, 520 },       { "2", .65, 1255, 378 },
    };
    const auto real_round_seven = observe_page(official_joint_round_seven, identities);
    assert(real_round_seven.page == Page::Preparation && !real_round_seven.contradictory);
    assert(real_round_seven.round == 7 && real_round_seven.funds == 10 && real_round_seven.remaining_deployment == 2);
    auto contradictory_wallet = official_joint_round_seven;
    contradictory_wallet.push_back({ "9", .99, 1210, 521 });
    const auto wallet_conflict = observe_page(contradictory_wallet, identities);
    assert(wallet_conflict.contradictory && !wallet_conflict.round && !wallet_conflict.funds);
    auto folded_wallet = official_joint_round_seven;
    folded_wallet[5].text = "14";
    folded_wallet[8].text = "11";
    folded_wallet[8].score = .95;
    folded_wallet.push_back({ "7", .84, 1189, 518 });
    assert(observe_page(folded_wallet, identities).contradictory);
    const auto verified_folded_wallet = observe_page(folded_wallet, identities, 11);
    assert(
        !verified_folded_wallet.contradictory && verified_folded_wallet.round == 14 &&
        verified_folded_wallet.funds == 11);
    folded_wallet.back().score = .99;
    assert(observe_page(folded_wallet, identities, 11).contradictory);
    auto free_refresh_preparation = preparation;
    free_refresh_preparation.push_back({ "FREEx1", 0.99, 1153, 419 });
    assert(observe_page(free_refresh_preparation, identities).free_refreshes == 1);
    free_refresh_preparation.back().text = "FREE × 2";
    assert(observe_page(free_refresh_preparation, identities).free_refreshes == 2);
    free_refresh_preparation.back() = { "FREE", 0.99, 1153, 419 };
    free_refresh_preparation.push_back({ "3", 0.99, 1220, 419 });
    assert(observe_page(free_refresh_preparation, identities).free_refreshes == 3);
    auto distinct_refresh_counters = preparation;
    distinct_refresh_counters.push_back({ "FREEx1", .99, 1153, 419 });
    distinct_refresh_counters.push_back({ "6", .99, 1255, 378 });
    const auto separate_refresh = observe_page(distinct_refresh_counters, identities);
    assert(
        !separate_refresh.contradictory && separate_refresh.free_refreshes == 1 &&
        separate_refresh.remaining_deployment == 6);
    const auto refresh_fixture = json::open(std::filesystem::current_path() / "spa-free-refresh-conflict-fixture.json");
    assert(refresh_fixture);
    std::vector<TextObservation> refresh_fixture_texts;
    for (const auto& item : refresh_fixture->at("texts").as_array()) {
        refresh_fixture_texts.push_back(
            { item.at("text").as_string(),
              item.at("score").as_double(),
              item.at("x").as_integer(),
              item.at("y").as_integer() });
    }
    const auto actual_refresh_preparation = observe_page(refresh_fixture_texts, identities);
    assert(actual_refresh_preparation.page == Page::Preparation && !actual_refresh_preparation.contradictory);
    assert(actual_refresh_preparation.round == 8 && actual_refresh_preparation.funds == 6);
    assert(actual_refresh_preparation.remaining_deployment == 0 && actual_refresh_preparation.free_refreshes == 1);
    auto paid_refresh_preparation = preparation;
    std::vector<TextObservation> joint_bonus_preparation { { "险境模拟", .999, 144, 21 },
                                                           { "回合", .999, 445, 21 },
                                                           { "??", .829, 489, 23 },
                                                           { "准备就绪", .999, 1130, 110 },
                                                           { "剩余可放置角色", .999, 1100, 378 } };
    const auto joint_bonus = observe_page(joint_bonus_preparation, identities);
    assert(
        joint_bonus.page == Page::Preparation && joint_bonus.round == HiddenCoreRound &&
        joint_bonus.bonus_round == HiddenRoundMode::JointRisk);
    assert(!joint_bonus.result_completed && !joint_bonus.contradictory);
    auto conflicting_bonus = joint_bonus_preparation;
    conflicting_bonus.push_back({ "14", .999, 489, 23 });
    const auto contradictory_bonus = observe_page(conflicting_bonus, identities);
    assert(contradictory_bonus.contradictory && !contradictory_bonus.round && !contradictory_bonus.bonus_round);
    for (const auto& mode : { "规程等级5", "规程等级14", "规程等级20" }) {
        auto solo_bonus = joint_bonus_preparation;
        solo_bonus[0].text = mode;
        solo_bonus[2].text = "？？";
        const auto solo = observe_page(solo_bonus, identities);
        assert(
            solo.page == Page::Preparation && solo.round == HiddenCoreRound &&
            solo.bonus_round == HiddenRoundMode::Independent && !solo.contradictory);
        assert(!solo.result_completed);
        solo_bonus.push_back({ "标准模拟", .999, 145, 21 });
        assert(!observe_page(solo_bonus, identities).round);
    }
    for (const auto& mode : { "规程等级2", "规程等级4", "规程等级21", "极速模拟", "标准模拟" }) {
        auto other_mode_bonus = joint_bonus_preparation;
        other_mode_bonus[0].text = mode;
        assert(!observe_page(other_mode_bonus, identities).round);
    }
    auto invalid_bonus = joint_bonus_preparation;
    invalid_bonus[2].score = .79;
    assert(!observe_page(invalid_bonus, identities).round);
    invalid_bonus = joint_bonus_preparation;
    invalid_bonus[2].x = 800;
    assert(!observe_page(invalid_bonus, identities).bonus_round);
    invalid_bonus = joint_bonus_preparation;
    invalid_bonus[1].x = 900;
    assert(!observe_page(invalid_bonus, identities).bonus_round);
    paid_refresh_preparation.push_back({ "1", 0.99, 1180, 419 });
    paid_refresh_preparation.push_back({ "FREE x9", 0.99, 200, 640 });
    const auto paid_refresh_observed = observe_page(paid_refresh_preparation, identities);
    assert(paid_refresh_observed.free_refreshes == 0 && paid_refresh_observed.paid_refresh_price == 1);
    auto leveled_preparation = preparation;
    leveled_preparation.push_back({ "LEVEL", 0.99, 376, 558 });
    leveled_preparation.push_back({ "5", 0.99, 389, 530 });
    observed = observe_page(leveled_preparation, identities);
    assert(observed.page == Page::Preparation && !observed.shop_level); // Upgrade price is not book V.
    leveled_preparation.push_back({ "V", 0.99, 389, 580 });
    observed = observe_page(leveled_preparation, identities);
    assert(observed.page == Page::Preparation && observed.shop_level == 5);
    auto low_confidence_funds = preparation;
    low_confidence_funds.push_back({ "7", 0.455, 1180, 520 });
    assert(!observe_page(low_confidence_funds, identities).funds);
    low_confidence_funds.push_back({ "7", 0.65, 1180, 520 });
    assert(observe_page(low_confidence_funds, identities).funds == 7);
    low_confidence_funds.push_back({ "1", 0.99, 1180, 520 });
    assert(observe_page(low_confidence_funds, identities).contradictory);
    observed =
        observe_page({ { "回合", 0.99, 445, 20 }, { "/10", 0.99, 652, 18 }, { "0", 0.40, 645, 25 } }, identities);
    assert(observed.page == Page::Battle && observed.enemies_total == 10 && !observed.enemies_resolved);
    observed =
        observe_page({ { "回合", 0.99, 445, 20 }, { "/10", 0.99, 652, 18 }, { "1/11", 0.99, 640, 20 } }, identities);
    assert(observed.contradictory && !observed.enemies_total && !observed.enemies_resolved);
    const auto battle_counter_gap = observe_page({ { "回合", 0.99, 445, 20 }, { "54", 0.99, 1140, 31 } }, identities);
    assert(battle_counter_gap.page == Page::Battle && !battle_counter_gap.enemies_total);
    // D4 R13 opening: the gold enemy icon was reported as the leading "1".
    const auto counter_with_icon = observe_page(
        { { "回合", .999373, 445, 21 }, { "10/22", .924192, 597, 15 }, { "109", .99, 1137, 35 } },
        identities);
    assert(
        counter_with_icon.page == Page::Battle && !counter_with_icon.enemies_resolved &&
        !counter_with_icon.enemies_total);
    const auto clean_counter =
        observe_page({ { "回合", .999574, 445, 21 }, { "10/22", .999961, 636, 18 } }, identities);
    assert(
        clean_counter.page == Page::Battle && clean_counter.enemies_resolved == 10 &&
        clean_counter.enemies_total == 22);

    // D4 R14: a result banner arrives before the animated count and Return home.
    const auto animating_result = observe_page(
        { { "模拟完成", .999823, 158, 189 },
          { "通过回合", .999938, 42, 270 },
          { "规程等级4", .999950, 204, 154 },
          { "60", .999956, 1172, 109 } },
        identities);
    assert(animating_result.page == Page::Unknown && !settlement_text_verified(animating_result));

    const std::vector<TextObservation> final_boss_hud { { "规程等级5", .99994, 138, 21 },
                                                        { "自己", .999966, 620, 604 },
                                                        { "中12/13", .857279, 462, 19 },
                                                        { "12/1", .992874, 489, 23 } };
    const auto boss_fight = observe_page(final_boss_hud, identities);
    assert(boss_fight.page == Page::Battle && boss_fight.enemies_resolved == 12 && boss_fight.enemies_total == 13);
    assert(!boss_fight.round && !boss_fight.contradictory);
    auto no_self_view = final_boss_hud;
    no_self_view.erase(no_self_view.begin() + 1);
    assert(observe_page(no_self_view, identities).page != Page::Battle);
    auto boss_with_ready = final_boss_hud;
    boss_with_ready.push_back({ "准备就绪", .99, 1160, 103 });
    assert(observe_page(boss_with_ready, identities).page != Page::Battle);
    // Regulation 4, R14: the red enemy icon contaminated the ratio for
    // over 30 seconds while the game was visibly running.
    std::vector<TextObservation> weak_boss_hud { { "规程等级4", .999940, 138, 21 },
                                                 { "自己", .999949, 620, 604 },
                                                 { "年0/8", .775224, 470, 21 },
                                                 { "89", .998109, 1133, 35 } };
    const auto weak_boss = observe_page(weak_boss_hud, identities);
    assert(
        weak_boss.page == Page::Battle && !weak_boss.enemies_resolved && !weak_boss.enemies_total && !weak_boss.round);
    weak_boss_hud.push_back({ "准备就绪", .99, 1160, 103 });
    assert(observe_page(weak_boss_hud, identities).page != Page::Battle);
    weak_boss_hud.pop_back();
    weak_boss_hud[2].text = "12/8";
    assert(observe_page(weak_boss_hud, identities).page != Page::Battle);
    weak_boss_hud[2].text = "年0/8";
    weak_boss_hud[1].text = "全景";
    weak_boss_hud[0].text = "险境模拟";
    weak_boss_hud.push_back({ "返回战场", .99, 22, 267 });
    assert(observe_page(weak_boss_hud, identities).page != Page::Battle);
    weak_boss_hud[0].text = "规程等级4";
    weak_boss_hud[1].text = "自己";
    weak_boss_hud[3].score = .5;
    assert(observe_page(weak_boss_hud, identities).page != Page::Battle);
    // Actual quick batch child 2 R9 OCR. No ordinary round HUD is visible.
    std::vector<TextObservation> quick_boss_hud { { "极速模拟", .999930, 145, 19 },
                                                  { "7/25", .970192, 466, 19 },
                                                  { "自己", .999953, 620, 604 } };
    const auto quick_boss = observe_page(quick_boss_hud, identities);
    assert(quick_boss.page == Page::Battle && quick_boss.enemies_resolved == 7 && quick_boss.enemies_total == 25);
    assert(!quick_boss.round && !quick_boss.contradictory);
    quick_boss_hud.push_back({ "准备就绪", .99, 1165, 104 });
    assert(observe_page(quick_boss_hud, identities).page != Page::Battle);
    quick_boss_hud.pop_back();
    quick_boss_hud.pop_back();
    assert(observe_page(quick_boss_hud, identities).page != Page::Battle);
    std::vector<TextObservation> joint_boss_hud { { "险境模拟", .999, 144, 21 },
                                                  { "40/41", .999, 460, 21 },
                                                  { "全景", .999, 617, 603 },
                                                  { "返回战场", .999, 22, 267 } };
    const auto joint_boss = observe_page(joint_boss_hud, identities);
    assert(joint_boss.page == Page::Battle && joint_boss.enemies_resolved == 40 && joint_boss.enemies_total == 41);
    assert(!joint_boss.round && !joint_boss.contradictory);
    joint_boss_hud.back().y = 434; // Own avatar is fourth in the next live match.
    assert(observe_page(joint_boss_hud, identities).page == Page::Battle);
    joint_boss_hud.pop_back();
    assert(observe_page(joint_boss_hud, identities).page != Page::Battle);
    const std::vector<TextObservation> joint_self_boss_hud { { "险境模拟", .999, 145, 21 },
                                                            { "35/49", .999, 462, 21 },
                                                            { "自己", .999, 622, 606 },
                                                            { "交流", .999, 111, 659 } };
    const auto joint_self_boss = observe_page(joint_self_boss_hud, identities);
    assert(joint_self_boss.page == Page::Battle && joint_self_boss.enemies_resolved == 35 &&
           joint_self_boss.enemies_total == 49);
    assert(!joint_self_boss.round && !joint_self_boss.contradictory);
    preparation.push_back({ "0", 0.99, 1180, 520 });
    assert(observe_page(preparation, identities).funds == 0);
    preparation.push_back({ "2", 0.99, 1180, 520 });
    observed = observe_page(preparation, identities);
    assert(observed.contradictory && !observed.funds);
    auto fixture_path = std::filesystem::current_path();
    fixture_path /= "spa-preparation-fixture.json";
    const auto fixture = json::open(fixture_path);
    assert(fixture);
    std::vector<TextObservation> live_texts;
    for (const auto& item : fixture->at("texts").as_array()) {
        live_texts.push_back(
            { item.at("text").as_string(),
              item.at("score").as_double(),
              item.at("x").as_integer(),
              item.at("y").as_integer() });
    }
    observed = observe_page(live_texts, identities);
    assert(observed.page == Page::Preparation && !observed.contradictory);
    assert(observed.round == 1 && observed.funds == 0 && observed.remaining_deployment == 6);
    live_texts.push_back({ "6", 0.847, 1240, 537 });
    observed = observe_page(live_texts, identities);
    assert(!observed.contradictory && observed.funds == 0);
    observed =
        observe_page({ { "回合", 0.99, 445, 20 }, { "1/10", 0.99, 640, 20 }, { "36", 0.99, 1180, 520 } }, identities);
    assert(observed.page == Page::Battle && observed.enemies_resolved == 1 && observed.enemies_total == 10);
    assert(!observed.funds);
    observed =
        observe_page({ { "回合", 0.99, 445, 20 }, { "/10", 0.99, 652, 18 }, { "0", 0.40, 645, 25 } }, identities);
    assert(observed.page == Page::Battle && observed.enemies_total == 10 && !observed.enemies_resolved);
    observed =
        observe_page({ { "回合", 0.99, 445, 20 }, { "/10", 0.99, 652, 18 }, { "1/11", 0.99, 640, 20 } }, identities);
    assert(observed.contradictory && !observed.enemies_total && !observed.enemies_resolved);
    observed =
        observe_page({ { "道具补给", 0.99, 150, 30 }, { "无需消耗资金，获得装备补给。", 0.99, 370, 30 } }, identities);
    assert(observed.page == Page::EquipmentSupply && !observed.funds);
    const auto secret_supply = observe_page(
        { { "机密商店", 0.99, 160, 30 },
          { "无需消耗资金，获得装备补给。", 0.99, 370, 30 },
          { "动能单手弩", 0.99, 280, 290 },
          { "盟约之币", 0.99, 620, 290 },
          { "M3茧甲", 0.99, 960, 290 } },
        identities);
    assert(secret_supply.page == Page::EquipmentSupply);
    assert(observe_page({ { "机密商店", 0.99, 160, 30 } }, identities).page != Page::EquipmentSupply);
    const auto tactical_fixture = json::open(std::filesystem::current_path() / "spa-tactical-decision-fixture.json");
    assert(observe_page({ { "数据已更新，即将进行同步", .999, 482, 317 } }, identities).page == Page::DataUpdated);
    assert(observe_page({ { "数据已更新，即将进行同步", .999, 482, 617 } }, identities).page != Page::DataUpdated);
    // Actual R12 modal OCR: its long warning starts at x184, outside the old
    // narrow modal ROI. It must dispatch back to the existing session.
    const std::vector<TextObservation> temporary_inventory_modal {
        { "确认准备就绪吗?当前仍处于临时整备区的干员和装备,将在进入战斗后自动销毁", .986556, 184, 287 },
        { "(召唤物仍会在下个休整期出现)", .995604, 461, 324 },
        { "取消", .99936, 313, 467 },
        { "确认", .999893, 941, 468 }
    };
    assert(observe_ready_confirmation(temporary_inventory_modal));
    assert(observe_page(temporary_inventory_modal, identities).page == Page::ReadyConfirmation);
    const auto review_again = ready_confirmation_control(temporary_inventory_modal, false);
    const auto ready_to_fight = ready_confirmation_control(temporary_inventory_modal, true);
    assert(review_again && review_again->text == "取消" && review_again->x == 313 && review_again->y == 467);
    assert(ready_to_fight && ready_to_fight->text == "确认" && ready_to_fight->x == 941 && ready_to_fight->y == 468);
    assert(!ready_confirmation_control(live_texts, true));
    assert(observe_ready_confirmation(
        { { "确认准备吗？", .99, 550, 290 }, { "取消", .99, 320, 467 }, { "确认", .99, 941, 468 } }));
    assert(observe_ready_confirmation(
        { { "剩余资金将在离开休整期时清空", .99, 460, 320 }, { "取消", .99, 320, 467 }, { "确认", .99, 941, 468 } }));
    for (std::size_t index = 0; index < temporary_inventory_modal.size(); ++index) {
        if (index == 1) {
            continue;
        }
        auto incomplete_modal = temporary_inventory_modal;
        incomplete_modal.erase(incomplete_modal.begin() + index);
        assert(!observe_ready_confirmation(incomplete_modal));
        assert(!ready_confirmation_control(incomplete_modal, false));
        assert(!ready_confirmation_control(incomplete_modal, true));
    }
    auto duplicate_modal = temporary_inventory_modal;
    duplicate_modal.push_back(temporary_inventory_modal.back());
    assert(!observe_ready_confirmation(duplicate_modal));
    assert(!ready_confirmation_control(duplicate_modal, true));
    auto misplaced_modal = temporary_inventory_modal;
    misplaced_modal.front().y = 600;
    assert(!observe_ready_confirmation(misplaced_modal));
    auto uncertain_modal = temporary_inventory_modal;
    uncertain_modal.front().score = .89;
    assert(!observe_ready_confirmation(uncertain_modal));
    assert(!observe_ready_confirmation(
        { { "确认放弃模拟吗？", .99, 550, 290 }, { "取消", .99, 320, 467 }, { "确认", .99, 941, 468 } }));
    assert(tactical_fixture);
    std::vector<TextObservation> tactical_texts;
    for (const auto& item : tactical_fixture->at("texts").as_array()) {
        tactical_texts.push_back(
            { item.at("text").as_string(),
              item.at("score").as_double(),
              item.at("x").as_integer(),
              item.at("y").as_integer() });
    }
    assert(observe_page(tactical_texts, identities).page == Page::TacticalDecision);
    assert(observe_page({ { "战术决策", .99, 176, 30 } }, identities).page != Page::TacticalDecision);
    // The same R8 reward was repeatedly OCR'd with 決 while its cards and
    // confirmation warning stayed readable.
    std::vector<TextObservation> r8_tactical_texts {
        { "战术決策", .914029, 176, 30 },
        { "进行协同调整，做好迎战准备。", .999950, 368, 35 },
        { "选定后将无法更改", .999861, 366, 56 },
        { "补给", .998558, 281, 285 },
        { "你接下来的2次刷新变为免费（可叠", .978436, 182, 357 },
        { "加），若存在其他队友则他们也获得", .978910, 184, 382 },
    };
    assert(observe_page(r8_tactical_texts, identities).page == Page::TacticalDecision);
    assert(choose_tactical_adjustment(observe_tactical_offers(r8_tactical_texts), "乌萨斯", { "乌萨斯" }, 8) == 0);
    r8_tactical_texts[0].y = 200;
    assert(observe_page(r8_tactical_texts, identities).page != Page::TacticalDecision);
    r8_tactical_texts[0].y = 30;
    r8_tactical_texts.erase(r8_tactical_texts.begin() + 2);
    assert(observe_page(r8_tactical_texts, identities).page != Page::TacticalDecision);
    const auto tactical_offers = observe_tactical_offers(tactical_texts);
    assert(
        tactical_offers.size() == 3 && tactical_offers[0].title == "锏的盟誓" &&
        tactical_offers[1].title == "阿戈尔驰援" && tactical_offers[2].title == "补给");
    assert(choose_tactical_adjustment(tactical_offers, "阿戈尔", { "阿戈尔", "迅捷" }, 8) == 2);
    assert(choose_tactical_adjustment(tactical_offers, "阿戈尔", { "阿戈尔" }, 4) == 1);
    assert(choose_tactical_adjustment(tactical_offers, "谢拉格", { "谢拉格" }, 8) == 0);
    assert(choose_tactical_adjustment({ { "补给", "unknown text", 2 } }, "阿戈尔", {}, 8) == -1);
    const TacticalOffer iberia_recruitment { "伊比利亚驰援",
                                             "你获得1名随机【伊比利亚】干员棋子(不超过当前调度中心等级)",
                                             0 };
    assert(tactical_recruitment_pact(iberia_recruitment) == "伊比利亚");
    assert(!tactical_recruitment_pact({ "阿戈尔驰援", iberia_recruitment.description, 0 }));
    assert(
        !tactical_recruitment_pact({ "伊比利亚驰援", "你获得2名随机【伊比利亚】干员棋子(不超过当前调度中心等级)", 0 }));
    assert(choose_tactical_adjustment({ iberia_recruitment }, "伊比利亚", {}, 8) == 0);
    assert(choose_tactical_adjustment({ iberia_recruitment }, "伊比利亚", {}, 10) == -1);
    // This shape occurred with 真理 in the difficulty-7 run, unrelated to the copy recipient.
    assert((subtract_operator_forms({ 1, 1 }, { 0, 1 }) == OperatorFormCounts { 1, 0 }));
    assert((subtract_operator_forms({ 1, 1 }, { 1, 0 }) == OperatorFormCounts { 0, 1 }));
    assert(!subtract_operator_forms({ 1, 1 }, { 2, 0 }));
    assert(!subtract_operator_forms({ 1, 1 }, { 0, -1 }));
    const ObservedOperatorInventory before_copy { true, { { "深靛", { 1, 0 } } } };
    const ObservedOperatorInventory after_copy { true, { { "深靛", { 1, 0 } }, { "初雪", { 0, 1 } } } };
    assert(verify_strategy_copy_delta(before_copy, after_copy, "初雪", true));
    assert(!verify_strategy_copy_delta(before_copy, after_copy, "初雪", false));
    assert(!verify_strategy_copy_delta(before_copy, after_copy, "地灵", true));
    auto incomplete_copy = after_copy;
    incomplete_copy.complete = false;
    assert(!verify_strategy_copy_delta(before_copy, incomplete_copy, "初雪", true));
    assert(strategy_copy_remained_unspent(before_copy, before_copy, before_copy, true));
    assert(!strategy_copy_remained_unspent(before_copy, before_copy, before_copy, false));
    assert(!strategy_copy_remained_unspent(before_copy, incomplete_copy, before_copy, true));
    assert(!strategy_copy_remained_unspent(before_copy, before_copy, incomplete_copy, true));
    assert(!strategy_copy_remained_unspent(before_copy, after_copy, before_copy, true));
    assert(!strategy_copy_remained_unspent(before_copy, before_copy, after_copy, true));
    incomplete_copy = after_copy;
    incomplete_copy.members["深靛"].initial++;
    assert(!verify_strategy_copy_delta(before_copy, incomplete_copy, "初雪", true));
    const ObservedOperatorInventory before_reinforcement { true, { { "深靛", { 2, 0 } } } };
    const ObservedOperatorInventory after_reinforcement { true, { { "深靛", { 0, 1 } } } };
    const auto reinforcement = verify_pact_recruitment_delta(
        before_reinforcement,
        after_reinforcement,
        *tactical_recruitment_pact(iberia_recruitment),
        1);
    assert(reinforcement.verified && reinforcement.promoted_operators == std::vector<std::string> { "深靛" });
    const ObservedOperatorInventory after_later_purchase { true, { { "深靛", { 1, 1 } } } };
    assert(!verify_pact_recruitment_delta(before_reinforcement, after_later_purchase, "伊比利亚", 1).verified);
    assert(verify_pact_recruitment_delta(after_reinforcement, after_later_purchase, "伊比利亚", 1).verified);
    const ObservedOperatorInventory before_leithania_reward { true, { { "折光", { 2, 0 } } } };
    const auto new_leithania_forms = new_tactical_recruitment_forms(before_leithania_reward, "莱塔尼亚", 4);
    assert(new_leithania_forms.contains("卡涅利安") && !new_leithania_forms.at("卡涅利安"));
    assert(!new_leithania_forms.contains("折光") && !new_leithania_forms.contains("归溟幽灵鲨"));
    assert(!new_tactical_recruitment_forms(before_leithania_reward, "莱塔尼亚", 2).contains("卡涅利安"));
    assert(new_tactical_recruitment_forms({ false, before_leithania_reward.members }, "莱塔尼亚", 4).empty());
    auto after_leithania_reward = before_leithania_reward;
    after_leithania_reward.members.emplace("卡涅利安", OperatorFormCounts { 1, 0 });
    assert(verify_pact_recruitment_delta(before_leithania_reward, after_leithania_reward, "莱塔尼亚", 1).verified);
    after_leithania_reward.members.at("卡涅利安") = { 0, 1 };
    assert(!verify_pact_recruitment_delta(before_leithania_reward, after_leithania_reward, "莱塔尼亚", 1).verified);
    // Real round-9 tactical OCR for the stalled difficulty-2 purchase.
    const auto elite_offer = observe_tactical_offers(
        { { "升华", .99, 281, 285 }, { "你接下来购买的1名干员变为精锐状", .99, 184, 358 }, { "态", .99, 182, 381 } });
    assert(tactical_elite_purchase(elite_offer[0]));
    assert(!tactical_elite_purchase({ "升华", "已部署的1名干员变为精锐状态", 0 }));
    assert(!tactical_elite_purchase({ "整备", elite_offer[0].description, 0 }));
    assert(choose_tactical_adjustment(elite_offer, "维多利亚", {}, 3) == 0);
    const auto bench_harold =
        observe_operator_card({ { "哈洛德", .99, 12, 182 }, { "55", .99, 105, 214 } }, { "哈洛德" });
    assert(bench_harold && bench_harold->elite);
    OwnedOperator harold { 2, false, true };
    const auto has_harold_forms = [&](int initial, int elite) {
        const auto forms = owned_form_counts(harold);
        return forms && forms->initial == initial && forms->elite == elite;
    };
    assert(add_purchased_operator(harold, true));
    assert(harold.copies == 3 && harold.deployed);
    assert(has_harold_forms(2, 1));
    assert(!promote_initial_copies(harold, promotion_copies_required("哈洛德")));
    assert(add_purchased_operator(harold, false));
    assert(has_harold_forms(3, 1));
    assert(promote_initial_copies(harold, promotion_copies_required("哈洛德")));
    assert(has_harold_forms(0, 2));
    assert(tactical_layer_gain("【萨尔贡】【灵巧】层数+15，若存在其他队友则他们也获得") == 15);
    assert(!tactical_layer_gain("层数+0"));
    assert(!tactical_layer_gain("层数+1O"));
    assert(!tactical_layer_gain("层数+15%"));
    assert(!tactical_layer_gain("层数+15％"));
    assert(!tactical_layer_gain("层数+15.5"));
    assert(!tactical_layer_gain("层数+12，层数+15"));
    const auto layers15_fixture = json::open(std::filesystem::current_path() / "spa-tactical-layers15-fixture.json");
    assert(layers15_fixture);
    std::vector<TextObservation> layers15_texts;
    for (const auto& item : layers15_fixture->at("texts").as_array()) {
        layers15_texts.push_back(
            { item.at("text").as_string(),
              item.at("score").as_double(),
              item.at("x").as_integer(),
              item.at("y").as_integer() });
    }
    assert(observe_page(layers15_texts, identities).page == Page::TacticalDecision);
    const auto layers15_offers = observe_tactical_offers(layers15_texts);
    assert(layers15_offers[1].title == "佩佩的盟誓");
    assert(choose_tactical_adjustment(layers15_offers, "萨尔贡", { "萨尔贡" }, 8) == 1);
    assert(choose_tactical_adjustment(layers15_offers, "谢拉格", { "谢拉格" }, 8) == 2);
    assert(choose_tactical_adjustment(layers15_offers, "维多利亚", { "维多利亚" }, 8) == 0);
    auto tactical_without_description = tactical_texts;
    std::erase_if(tactical_without_description, [](const auto& text) { return text.y >= 330 && text.y < 430; });
    assert(choose_tactical_adjustment(observe_tactical_offers(tactical_without_description), "阿戈尔", {}, 8) == -1);
    observed = observe_page({ { "点击取消", 0.99, 400, 120 }, { "攻击范围", 0.99, 140, 250 } }, identities);
    assert(observed.page == Page::Placement && !observed.funds);
    observed = observe_page({ { "出售", 0.99, 620, 346 }, { "攻击范围", 0.99, 140, 250 } }, identities);
    assert(observed.page == Page::Placement && !observed.funds);
    assert(shop_column_from_right(973) == 0);
    assert(shop_column_from_right(645) == 2);
    assert(shop_column_from_right(318) == 4);
    // Both names came from the same round-14 scan. Nightingale's label
    // starts just inside the fifth slot from the left.
    assert(shop_column_from_right(638) == 2);
    assert(shop_column_from_right(778) == 1);
    assert(!shop_column_from_right(20));
    const auto catalog = operator_pacts();
    const auto requirements = pact_requirements();
    // The catalogue grows as current-season identities are added.  Keep a
    // lower-bound regression check instead of freezing the test to an old
    // snapshot size.
    assert(catalog.size() >= 143);
    const auto argo_candidates = choose_formation_candidates(
        "阿戈尔",
        { "幽灵鲨", "unknown-card", "归溟幽灵鲨", "歌蕾蒂娅", "幽灵鲨" },
        catalog,
        requirements);
    assert(
        (argo_candidates.valid && argo_candidates.core_pact == "阿戈尔" &&
         argo_candidates.operators == std::vector<std::string> { "幽灵鲨", "归溟幽灵鲨", "歌蕾蒂娅" }));
    const auto argo_incomplete =
        choose_formation_candidates("阿戈尔", { "幽灵鲨", "归溟幽灵鲨", "unknown-card" }, catalog, requirements);
    assert(!argo_incomplete.valid && argo_incomplete.operators.empty());
    const auto auto_candidates = choose_formation_candidates(
        "auto",
        { "慕斯", "Miss.Christine", "幽灵鲨", "归溟幽灵鲨", "歌蕾蒂娅" },
        catalog,
        requirements);
    assert(auto_candidates.valid && auto_candidates.core_pact == "阿戈尔");
    assert(!choose_formation_candidates("unknown-faction", { "幽灵鲨" }, catalog, requirements).valid);
    std::vector<RosterUnit> roster { { "慕斯", true, {} },           { "灰喉", true, {} }, { "拉普兰德", true, {} },
                                     { "Miss.Christine", true, {} }, { "卡达", true, {} }, { "褐果", true, {} },
                                     { "波登可", true, {} } };
    const std::vector<std::string> enabled { "维多利亚", "精准", "叙拉古", "奥术", "聚合", "迅捷" };
    assert(!evaluate_formation({}, catalog, requirements, { "unrecognized_pact" }).complete);
    PreparationPolicy preparation_policy;
    preparation_policy.primary_pact = "谢拉格";
    preparation_policy.carries = { "灵知" };
    preparation_policy.owned["角峰"] = { 1, false };
    const auto core_carry =
        choose_preparation(preparation_policy, 5, { { "角峰", 2, 0 }, { "灵知", 4, 1 }, { "灰喉", 2, 2 } }, catalog);
    assert(core_carry.action == PreparationAction::Buy && core_carry.name == "灵知");
    PreparationPolicy kazimierz_policy;
    kazimierz_policy.primary_pact = "卡西米尔";
    kazimierz_policy.carries = { "远牙" };
    kazimierz_policy.owned["砾"] = { 1, false, true };
    const auto kazimierz_choice = choose_preparation(kazimierz_policy, 4, { { "远牙", 2, 0 } }, catalog);
    assert(kazimierz_choice.action == PreparationAction::Buy && kazimierz_choice.name == "远牙");
    assert(
        choose_preparation(preparation_policy, 1, { { "灰喉", 2, 0 } }, catalog).action == PreparationAction::Review);
    assert(
        choose_preparation(preparation_policy, 3, { { "灰喉", 2, 0 } }, catalog).action == PreparationAction::Refresh);
    preparation_policy.owned["角峰"].copies = 2;
    preparation_policy.allow_refresh = false;
    assert(choose_preparation(preparation_policy, 10, { { "角峰", 2, 0 } }, catalog).action == PreparationAction::Buy);
    assert(
        choose_preparation(preparation_policy, 10, { { "灵知", 4, 0 }, { "角峰", 2, 0 } }, catalog).action ==
        PreparationAction::Review);
    preparation_policy.bench_occupied = 10;
    assert(
        choose_preparation(preparation_policy, 10, { { "灵知", 4, 0 } }, catalog).action == PreparationAction::Review);
    preparation_policy.bench_occupied = 2;
    preparation_policy.round = 7;
    preparation_policy.allow_refresh = true;
    preparation_policy.owned["角峰"] = { 0, true, true };
    preparation_policy.owned["雪猎"] = { 1, false, true };
    const auto late_core = choose_preparation(preparation_policy, 10, { { "灰喉", 2, 0 } }, catalog);
    assert(late_core.action == PreparationAction::Refresh);
    const auto late_pair = choose_preparation(preparation_policy, 4, { { "雪猎", 2, 0 } }, catalog);
    assert(late_pair.action == PreparationAction::Buy && late_pair.name == "雪猎");
    PreparationPolicy last_coin_probe;
    last_coin_probe.selected_strategy_id = "band_fang";
    last_coin_probe.primary_pact = "维多利亚";
    last_coin_probe.early_board_ready = true;
    last_coin_probe.dynamic_decision_mode = true;
    last_coin_probe.allow_refresh = true;
    last_coin_probe.round = 5;
    last_coin_probe.bench_occupied = 1;
    last_coin_probe.ordinary_refreshes_this_round = 0;
    last_coin_probe.economy_scenario_horizon_round = 14;
    assert(can_search_before_funds_expire(last_coin_probe, 1));
    assert(!can_search_before_funds_expire(last_coin_probe, 0));
    assert(!can_search_before_funds_expire(last_coin_probe, 2));
    last_coin_probe.selected_strategy_id = "band_cannot";
    assert(!can_search_before_funds_expire(last_coin_probe, 1));
    last_coin_probe.selected_strategy_id = "band_fang";
    last_coin_probe.ordinary_refreshes_this_round = 1;
    assert(!can_search_before_funds_expire(last_coin_probe, 1));
    last_coin_probe.ordinary_refreshes_this_round = 0;
    last_coin_probe.primary_locked_after_activation = true;
    assert(!can_search_before_funds_expire(last_coin_probe, 1));
    PreparationPolicy freeze_value;
    freeze_value.primary_pact = "谢拉格";
    freeze_value.primary_locked_after_activation = true;
    freeze_value.shop_level = 5;
    freeze_value.owned = { { "角峰", { 2, false, true } },
                           { "初雪", { 1, false, true } },
                           { "雪猎", { 2, false, true } } };
    assert(choose_preparation(freeze_value, 0, { { "角峰", 2, 0 } }, catalog).action != PreparationAction::Freeze);
    assert(choose_preparation(freeze_value, 0, { { "雪猎", 2, 0 } }, catalog).action != PreparationAction::Freeze);
    assert(choose_preparation(freeze_value, 0, { { "凛御银灰", 4, 0 } }, catalog).action == PreparationAction::Freeze);
    freeze_value.owned["凛御银灰"] = { 1, true, true };
    assert(choose_preparation(freeze_value, 0, { { "凛御银灰", 4, 0 } }, catalog).action != PreparationAction::Freeze);
    freeze_value.owned["初雪"].copies = 2;
    assert(choose_preparation(freeze_value, 0, { { "初雪", 3, 0 } }, catalog).action == PreparationAction::Freeze);
    const std::vector<ShopOffer> weak_frozen_shop { { "初雪", 3, 0 },
                                                    { "灰喉", 2, 1 },
                                                    { "拉普兰德", 2, 2 },
                                                    { "卡达", 2, 3 } };
    assert(choose_preparation(freeze_value, 0, weak_frozen_shop, catalog).action != PreparationAction::Freeze);
    freeze_value.owned.erase("凛御银灰");
    auto crucial_frozen_shop = weak_frozen_shop;
    crucial_frozen_shop.front() = { "凛御银灰", 4, 0 };
    const auto freeze_choice = choose_preparation(freeze_value, 0, crucial_frozen_shop, catalog);
    assert(freeze_choice.action == PreparationAction::Freeze);
    assert(freeze_choice.freeze_target && freeze_choice.freeze_target->name == "凛御银灰");
    auto sale_and_freeze = freeze_value;
    sale_and_freeze.bench_occupied = 3;
    const auto funded_kept = choose_freeze_target_funding(sale_and_freeze, 0, crucial_frozen_shop, catalog, freeze_choice);
    assert(funded_kept && funded_kept->offer.name == "凛御银灰" && funded_kept->deficit == 4);
    auto different_shop = crucial_frozen_shop;
    different_shop[0].right_slot = 5;
    assert(!choose_freeze_target_funding(sale_and_freeze, 0, different_shop, catalog, freeze_choice));
    assert(choose_preparation(freeze_value, 2, crucial_frozen_shop, catalog).action != PreparationAction::Freeze);
    assert(choose_preparation(freeze_value, 11, crucial_frozen_shop, catalog).action != PreparationAction::Freeze);
    freeze_value.allow_freeze = false;
    assert(choose_preparation(freeze_value, 0, crucial_frozen_shop, catalog).action != PreparationAction::Freeze);
    // The live R2 shop froze Indigo without owning any Iberia member;
    // R4 froze Skadi with only Specter. Neither preserves an executable
    // faction package, even if the card is named as a future growth engine.
    PreparationPolicy speculative_freeze;
    speculative_freeze.primary_pact = "伊比利亚";
    speculative_freeze.round = 2;
    speculative_freeze.shop_level = 2;
    speculative_freeze.owned = { { "烈夏", { 1, false, true } }, { "幽灵鲨", { 1, false, true } } };
    assert(
        choose_preparation(speculative_freeze, 1, { { "卡达", 2, 2 }, { "夏栎", 2, 1 }, { "深靛", 2, 0 } }, catalog)
            .action != PreparationAction::Freeze);
    speculative_freeze.primary_pact = "阿戈尔";
    speculative_freeze.round = 4;
    speculative_freeze.shop_level = 3;
    assert(
        choose_preparation(speculative_freeze, 1, { { "斯卡蒂", 3, 0 } }, catalog).action != PreparationAction::Freeze);
    // Two actual members plus a missing third carry are a real activation
    // package. A low round number alone must not forbid that preservation.
    speculative_freeze.owned["安哲拉"] = { 1, false, true };
    assert(
        choose_preparation(speculative_freeze, 1, { { "乌尔比安", 4, 0 } }, catalog).action ==
        PreparationAction::Freeze);
    PreparationPolicy leithanien_core;
    leithanien_core.primary_pact = "莱塔尼亚";
    leithanien_core.primary_locked_after_activation = true;
    leithanien_core.dynamic_decision_mode = true;
    leithanien_core.deployed_population = 8;
    leithanien_core.shop_level = 5;
    leithanien_core.support_pacts = { "奥术" };
    leithanien_core.owned = { { "地灵", { 1, false, true } },
                              { "折光", { 1, false, true } },
                              { "卡涅利安", { 1, false, true } } };
    leithanien_core.early_board_scores = { { "棘刺", 900 } };
    const auto carry_before_auxiliary =
        choose_preparation(leithanien_core, 4, { { "棘刺", 4, 0 }, { "艾雅法拉", 3, 1 } }, catalog);
    assert(carry_before_auxiliary.action == PreparationAction::Buy && carry_before_auxiliary.name == "艾雅法拉");
    auto zero_layer_auxiliary = leithanien_core;
    zero_layer_auxiliary.support_pacts.clear();
    zero_layer_auxiliary.derive_support_pacts = true;
    zero_layer_auxiliary.owned["艾雅法拉"] = { 1, false, true };
    assert(choose_preparation(zero_layer_auxiliary, 4, { { "棘刺", 4, 0 } }, catalog).action != PreparationAction::Buy);
    zero_layer_auxiliary.owned["霍尔海雅"] = { 1, false, true };
    // Hoolheyak plus Eyjafjalla already activate the two-member pact;
    // another unrelated member does not solve a missing activation.
    assert(choose_preparation(zero_layer_auxiliary, 4, { { "棘刺", 4, 0 } }, catalog).action != PreparationAction::Buy);
    zero_layer_auxiliary.owned.erase("霍尔海雅");
    assert(
        choose_preparation(zero_layer_auxiliary, 4, { { "霍尔海雅", 4, 0 } }, catalog).action ==
        PreparationAction::Buy);
    assert(choose_preparation(preparation_policy, 4, { { "灵知", 4, 0 } }, catalog).action == PreparationAction::Buy);
    PreparationPolicy yan_economy_policy;
    yan_economy_policy.primary_pact = "炎";
    yan_economy_policy.derive_support_pacts = true;
    yan_economy_policy.shop_level = 3;
    yan_economy_policy.owned["山"] = { 1, false, true };
    yan_economy_policy.owned["锡人"] = { 1, false, true };
    yan_economy_policy.owned["渡桥"] = { 1, false, true };
    const auto yan_support =
        choose_preparation(yan_economy_policy, 4, { { "可露希尔", 2, 0 }, { "寒檀", 2, 1 } }, catalog);
    assert(yan_support.action == PreparationAction::Buy && yan_support.name == "可露希尔");
    auto activation_first = preparation_policy;
    activation_first.round = 3;
    activation_first.owned.clear();
    activation_first.owned["角峰"] = { 1, false, true };
    activation_first.owned["圣聆初雪"] = { 1, false, true };
    assert(choose_preparation(activation_first, 4, { { "圣聆初雪", 4, 0 }, { "雪猎", 3, 1 } }, catalog).name == "雪猎");
    activation_first.owned["雪猎"] = { 1, false, true };
    activation_first.owned.erase("圣聆初雪");
    activation_first.owned["灵知"] = { 1, false, true };
    assert(
        choose_preparation(activation_first, 4, { { "灵知", 3, 0 }, { "圣聆初雪", 4, 1 } }, catalog).name ==
        "圣聆初雪");
    activation_first.owned["灵知"].deployed = false;
    const auto awaiting_deployment = choose_preparation(activation_first, 4, { { "圣聆初雪", 4, 0 } }, catalog);
    assert(awaiting_deployment.action == PreparationAction::Buy && awaiting_deployment.name == "圣聆初雪");
    PreparationPolicy dynamic_policy;
    dynamic_policy.primary_pact = "阿戈尔";
    dynamic_policy.enabled_core_pacts = { "阿戈尔", "维多利亚" };
    dynamic_policy.bench_occupied = 0;
    dynamic_policy.round = 2;
    const auto dynamic_choice = choose_dynamic_primary_pact(
        dynamic_policy,
        { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } },
        catalog);
    assert(dynamic_choice.valid && dynamic_choice.primary_pact == "维多利亚");
    assert(dynamic_choice.reason.find("Pivot") != std::string::npos);
    auto specified_faction = dynamic_policy;
    specified_faction.requested_primary_pact = "阿戈尔";
    const std::vector<ShopOffer> faction_shop { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } };
    assert(choose_dynamic_primary_pact(specified_faction, faction_shop, catalog).primary_pact == "阿戈尔");
    specified_faction.disabled_pacts = { "阿戈尔" };
    assert(choose_dynamic_primary_pact(specified_faction, faction_shop, catalog).primary_pact == "维多利亚");
    // The D5 Black and White opening shop had no Yan offer. Its faction
    // strategy still directs development while availability remains verified.
    PreparationPolicy faction_strategy;
    faction_strategy.primary_pact = "auto";
    faction_strategy.selected_strategy_id = "band_yan2";
    faction_strategy.enabled_core_pacts = { "炎", "阿戈尔" };
    faction_strategy.round = 1;
    faction_strategy.shop_level = 1;
    const std::vector<ShopOffer> black_and_white_shop { { "幽灵鲨", 2, 0 }, { "陨星", 2, 1 }, { "褐果", 2, 2 } };
    const auto yan_opening = choose_dynamic_primary_pact(faction_strategy, black_and_white_shop, catalog, 4);
    assert(
        yan_opening.valid && yan_opening.primary_pact == "炎" && yan_opening.declared_strategy_pact_restricted &&
        yan_opening.ranking.empty());
    faction_strategy.requested_primary_pact = "阿戈尔";
    assert(choose_dynamic_primary_pact(faction_strategy, black_and_white_shop, catalog, 4).primary_pact == "阿戈尔");
    faction_strategy.requested_primary_pact.clear();
    faction_strategy.disabled_pacts = { "炎" };
    const auto banned_yan = choose_dynamic_primary_pact(faction_strategy, black_and_white_shop, catalog, 4);
    assert(banned_yan.valid && banned_yan.primary_pact == "阿戈尔" && !banned_yan.declared_strategy_pact_restricted);
    faction_strategy.disabled_pacts.clear();
    faction_strategy.selected_strategy_id = "band_takecare";
    assert(choose_dynamic_primary_pact(faction_strategy, black_and_white_shop, catalog, 4).primary_pact == "阿戈尔");
    std::set<std::string> guide_ids;
    for (const auto& route : strategy_guide_routes()) {
        assert(!route.guide_id.empty() && !route.primary.empty() && !route.strategies.empty());
        assert(guide_ids.insert(route.guide_id).second);
    }
    auto guided_policy = dynamic_policy;
    // Unstable Elements still covers Ursus/Leithanien; Jessica now also
    // has a documented Victoria route, exercised separately below.
    guided_policy.selected_strategy_id = "band_mess";
    guided_policy.enabled_core_pacts = { "乌萨斯", "莱塔尼亚", "维多利亚" };
    guided_policy.primary_pact = "维多利亚";
    guided_policy.primary_locked_after_activation = true;
    const std::vector<ShopOffer> guided_shop { { "烈夏", 2, 0 }, { "烛煌", 2, 1 }, { "慕斯", 2, 2 } };
    const auto guided_choice = choose_dynamic_primary_pact(guided_policy, guided_shop, catalog, 6);
    assert(guided_choice.valid && guided_choice.guide_restricted && guided_choice.primary_pact == "乌萨斯");
    assert(std::none_of(guided_choice.ranking.begin(), guided_choice.ranking.end(), [](const auto& signal) {
        return signal.pact == "维多利亚";
    }));
    auto expanded_guide_policy = guided_policy;
    expanded_guide_policy.selected_strategy_id = "band_jesica";
    const auto expanded_guide = choose_dynamic_primary_pact(expanded_guide_policy, guided_shop, catalog, 6);
    assert(expanded_guide.valid && expanded_guide.guide_restricted && expanded_guide.primary_pact == "维多利亚");
    guided_policy.requested_primary_pact = "维多利亚";
    assert(choose_dynamic_primary_pact(guided_policy, guided_shop, catalog, 6).primary_pact == "维多利亚");
    guided_policy.requested_primary_pact.clear();
    guided_policy.disabled_pacts = { "乌萨斯", "莱塔尼亚" };
    const auto all_guide_routes_banned = choose_dynamic_primary_pact(guided_policy, guided_shop, catalog, 6);
    assert(all_guide_routes_banned.primary_pact == "维多利亚" && !all_guide_routes_banned.guide_restricted);
    guided_policy.disabled_pacts.clear();
    guided_policy.selected_strategy_id = "band_mech";
    const auto mixed_guide_choice = choose_dynamic_primary_pact(guided_policy, guided_shop, catalog, 6);
    assert(mixed_guide_choice.guide_restricted && !mixed_guide_choice.noncore_guide_pending);
    assert(mixed_guide_choice.primary_pact == "乌萨斯");
    const std::vector<ShopOffer> precision_shop { { "承曦格雷伊", 2, 0 }, { "空弦", 3, 1 }, { "慕斯", 2, 2 } };
    guided_policy.disabled_pacts = { "乌萨斯" };
    const auto precision_guide = choose_dynamic_primary_pact(guided_policy, precision_shop, catalog, 7);
    assert(precision_guide.valid && precision_guide.guide_restricted && precision_guide.primary_pact == "精准");
    assert(!precision_guide.noncore_guide_pending);
    assert(std::all_of(precision_guide.ranking.begin(), precision_guide.ranking.end(), [](const auto& signal) {
        return signal.pact == "精准";
    }));
    auto precision_purchase_policy = guided_policy;
    precision_purchase_policy.primary_pact = "auto";
    precision_purchase_policy.primary_locked_after_activation = false;
    precision_purchase_policy.early_board_ready = true;
    const auto precision_purchase = choose_preparation(precision_purchase_policy, 7, precision_shop, catalog);
    assert(precision_purchase.selected_pact == "精准" && precision_purchase.action == PreparationAction::Buy);
    assert(precision_purchase.name == "承曦格雷伊" || precision_purchase.name == "空弦");
    guided_policy.disabled_pacts.push_back("精准");
    const auto banned_mech_routes = choose_dynamic_primary_pact(guided_policy, precision_shop, catalog, 7);
    assert(banned_mech_routes.valid && !banned_mech_routes.guide_restricted);
    assert(banned_mech_routes.primary_pact == "维多利亚");
    guided_policy.disabled_pacts.clear();
    guided_policy.selected_strategy_id = "band_takecare";
    const auto unguided_precision = choose_dynamic_primary_pact(guided_policy, precision_shop, catalog, 7);
    assert(unguided_precision.primary_pact == "维多利亚" && !unguided_precision.guide_restricted);
    guided_policy.selected_strategy_id = "band_sell";
    const auto pending_miracle = choose_dynamic_primary_pact(guided_policy, precision_shop, catalog, 7);
    assert(pending_miracle.noncore_guide_pending && !pending_miracle.guide_restricted);
    const auto mech_guides = guided_primary_choices("band_mech");
    assert(mech_guides.pacts == std::vector<std::string>({ "乌萨斯", "精准" }));
    assert(!guided_primary_choices("band_takecare").guide_found);
    // D6 band_lmlee, round six: an owned defender and an affordable cold
    // source give the only available guided route a recruitable foundation.
    auto kjerag_opening = dynamic_policy;
    kjerag_opening.primary_pact = "auto";
    kjerag_opening.enabled_core_pacts.clear();
    kjerag_opening.disabled_pacts = { "阿戈尔", "叙拉古", "维多利亚", "萨尔贡", "莱塔尼亚",
                                      "精准",   "迅捷",   "奇迹",     "突袭",   "不屈" };
    kjerag_opening.selected_strategy_id = "band_lmlee";
    kjerag_opening.round = 6;
    kjerag_opening.shop_level = 3;
    kjerag_opening.bench_occupied = 1;
    kjerag_opening.deployed_population = 7;
    kjerag_opening.early_board_ready = true;
    kjerag_opening.owned = { { "卡达", { 1, true, true } },    { "承曦格雷伊", { 1, false, false } },
                             { "摆渡人", { 2, false, true } }, { "深靛", { 1, false, true } },
                             { "矩", { 1, false, true } },     { "褐果", { 1, false, true } },
                             { "角峰", { 1, false, true } } };
    const std::vector<ShopOffer> kjerag_opening_shop { { "耶拉", 3, 3 },
                                                       { "野鬃", 2, 2 },
                                                       { "渡桥", 3, 1 },
                                                       { "夏栎", 2, 0 } };
    const auto found_kjerag = choose_dynamic_primary_pact(kjerag_opening, kjerag_opening_shop, catalog, 5);
    assert(found_kjerag.valid && found_kjerag.guide_restricted && found_kjerag.primary_pact == "谢拉格");
    assert(found_kjerag.ranking.front().kjerag_freeze_foundation && !found_kjerag.ranking.front().activation_ready);
    assert(!found_kjerag.ranking.front().role_signal && !found_kjerag.ranking.front().funded_growth_package_cost);
    const auto buy_yela = choose_preparation(kjerag_opening, 5, kjerag_opening_shop, catalog);
    assert(buy_yela.action == PreparationAction::Buy && buy_yela.name == "耶拉");
    assert(!choose_dynamic_primary_pact(kjerag_opening, kjerag_opening_shop, catalog, 2).valid);
    assert(!choose_dynamic_primary_pact(kjerag_opening, kjerag_opening_shop, catalog).valid);
    kjerag_opening.boss_preparation = true;
    assert(!choose_dynamic_primary_pact(kjerag_opening, kjerag_opening_shop, catalog, 5).valid);
    kjerag_opening.boss_preparation = false;
    kjerag_opening.disabled_pacts.push_back("谢拉格");
    assert(choose_dynamic_primary_pact(kjerag_opening, kjerag_opening_shop, catalog, 5).primary_pact != "谢拉格");
    // The documented Ursus/Arcane route does not require a dual-pact bridge,
    // but still needs a distinct activation pair and its actual growth unit.
    PreparationPolicy ursus_arcane;
    ursus_arcane.primary_pact = "乌萨斯";
    ursus_arcane.selected_strategy_id = "band_jesica";
    ursus_arcane.shop_level = 4;
    ursus_arcane.derive_support_pacts = true;
    ursus_arcane.owned["霍尔海雅"] = { 1, false, true };
    const std::map<std::string, std::vector<std::string>> arcane_only { { "霍尔海雅", { "奥术" } },
                                                                        { "黑键", { "奥术" } } };
    assert(belongs_to_planned_lineup("黑键", ursus_arcane, arcane_only));
    ursus_arcane.selected_strategy_id = "band_takecare";
    assert(!belongs_to_planned_lineup("黑键", ursus_arcane, arcane_only));
    ursus_arcane.selected_strategy_id = "band_jesica";
    ursus_arcane.disabled_pacts = { "奥术" };
    assert(!belongs_to_planned_lineup("黑键", ursus_arcane, arcane_only));
    ursus_arcane.disabled_pacts.clear();
    ursus_arcane.owned.clear();
    ursus_arcane.owned["黑键"] = { 1, false, true };
    assert(!belongs_to_planned_lineup("黑键", ursus_arcane, arcane_only));
    assert(guided_support_choices("band_jesica", "精准").empty());
    const auto weakness_without_lethania = guided_primary_choices("band_weakness", { "莱塔尼亚" });
    assert(weakness_without_lethania.pacts == std::vector<std::string>({ "精准", "乌萨斯" }));
    const auto weakness_without_arcane = guided_primary_choices("band_weakness", { "莱塔尼亚", "奥术" });
    assert(weakness_without_arcane.pacts == std::vector<std::string>({ "乌萨斯" }));
    assert(guided_primary_choices("band_weakness", { "奥术" }).pacts == std::vector<std::string>({ "乌萨斯" }));
    assert(guided_primary_choices("band_weakness", { "奥术", "乌萨斯" }).pacts.empty());
    assert(guided_support_choices("band_weakness", "精准", { "奥术" }).empty());
    assert(inferred_route_contention("乌萨斯", { "band_jesica" }, {}) == 0);
    assert(inferred_route_contention("乌萨斯", { "band_ursus", "band_ursus" }, {}) == 100);
    assert(inferred_route_contention("乌萨斯", { "band_ursus" }, { "乌萨斯" }) == 0);
    assert(inferred_route_contention("精准", { "band_jesica", "unknown-strategy" }, {}) == 0);
    auto competition_policy = dynamic_policy;
    competition_policy.primary_pact = "auto";
    const auto no_competition = choose_dynamic_primary_pact(competition_policy, faction_shop, catalog);
    competition_policy.occupied_strategy_ids = { "band_lmlee" };
    const auto with_competition = choose_dynamic_primary_pact(competition_policy, faction_shop, catalog);
    // Inferred competition must never delete every legal fallback.
    assert(with_competition.valid && with_competition.ranking.size() == no_competition.ranking.size());
    for (const auto& signal : with_competition.ranking) {
        const auto before =
            std::find_if(no_competition.ranking.begin(), no_competition.ranking.end(), [&](const auto& s) {
                return s.pact == signal.pact;
            });
        assert(before != no_competition.ranking.end());
        assert(signal.score == before->score - signal.inferred_contention * 6);
        assert(signal.inferred_contention == 0);
    }
    assert(leading_core_pact({ { "阿戈尔", 35 }, { "维多利亚", 20 }, { "迅捷", 99 } }) == "阿戈尔");
    assert(!leading_core_pact({ { "阿戈尔", 20 }, { "维多利亚", 20 } }));
    assert(!leading_core_pact({ { "阿戈尔", 0 }, { "迅捷", 99 }, { "维多利亚", 1000 } }));
    competition_policy.round = 6;
    competition_policy.observed_teammate_core_pacts = {
        { "current#1234", { "阿戈尔", 5 } },
        { "recent#1234", { "阿戈尔", 4 } },
        { "stale#1234", { "阿戈尔", 3 } },
        { "future#1234", { "维多利亚", 8 } },
    };
    const auto with_observations = choose_dynamic_primary_pact(competition_policy, faction_shop, catalog);
    assert(with_observations.valid && with_observations.ranking.size() == no_competition.ranking.size());
    const auto observed_route = std::ranges::find(with_observations.ranking, "阿戈尔", &DynamicPactSignal::pact);
    const auto uncontrolled_route = std::ranges::find(no_competition.ranking, "阿戈尔", &DynamicPactSignal::pact);
    assert(observed_route != with_observations.ranking.end() && uncontrolled_route != no_competition.ranking.end());
    assert(observed_route->observed_competing_teammates == 2);
    assert(observed_route->score == uncontrolled_route->score);
    const auto other_route = std::ranges::find(with_observations.ranking, "维多利亚", &DynamicPactSignal::pact);
    assert(other_route != with_observations.ranking.end() && other_route->observed_competing_teammates == 0);
    competition_policy.committed_joint_primary_pact = "维多利亚";
    assert(choose_dynamic_primary_pact(competition_policy, faction_shop, catalog).primary_pact == "维多利亚");
    competition_policy.disabled_pacts = { "维多利亚" };
    assert(choose_dynamic_primary_pact(competition_policy, faction_shop, catalog).primary_pact != "维多利亚");
    // One already-owned transition card must not pin the route when a live
    // shop offer contains another faction's named stacker/output hand.
    auto transition_pivot_policy = dynamic_policy;
    transition_pivot_policy.owned["慕斯"] = { 1, false, true };
    transition_pivot_policy.enabled_core_pacts = { "维多利亚", "阿戈尔" };
    const auto transition_pivot = choose_dynamic_primary_pact(transition_pivot_policy, { { "幽灵鲨", 2, 0 } }, catalog);
    assert(transition_pivot.valid && transition_pivot.primary_pact == "阿戈尔");
    const auto transition_victoria =
        std::find_if(transition_pivot.ranking.begin(), transition_pivot.ranking.end(), [](const auto& signal) {
            return signal.pact == "维多利亚";
        });
    const auto transition_argo =
        std::find_if(transition_pivot.ranking.begin(), transition_pivot.ranking.end(), [](const auto& signal) {
            return signal.pact == "阿戈尔";
        });
    assert(transition_victoria != transition_pivot.ranking.end());
    assert(transition_argo != transition_pivot.ranking.end());
    assert(transition_argo->growth_engine_offers == 1 && transition_argo->output_offers == 1);
    assert(transition_argo->score > transition_victoria->score);
    const auto unaffordable_pivot =
        choose_dynamic_primary_pact(transition_pivot_policy, { { "幽灵鲨", 2, 0 } }, catalog, 1);
    assert(unaffordable_pivot.valid && unaffordable_pivot.primary_pact == "维多利亚");
    assert(std::none_of(unaffordable_pivot.ranking.begin(), unaffordable_pivot.ranking.end(), [](const auto& signal) {
        return signal.pact == "阿戈尔";
    }));
    // On N12 m09 R4 one Siracusa quote briefly displaced the fielded Wild
    // Mane route. The upgrade then made the same shop quote unaffordable.
    PreparationPolicy r4_route;
    r4_route.primary_pact = "卡西米尔";
    r4_route.dynamic_primary_pact = true;
    r4_route.dynamic_decision_mode = true;
    r4_route.shop_level = 2;
    r4_route.round = 4;
    r4_route.bench_occupied = 0;
    r4_route.deployed_population = 5;
    r4_route.enabled_core_pacts = { "卡西米尔", "叙拉古" };
    r4_route.owned = {
        { "野鬃", { 1, false, true } },
        { "拉普兰德", { 1, false, true } },
        { "摆渡人", { 2, false, true } },
        { "夏栎", { 1, false, true } },
    };
    const std::vector<ShopOffer> single_siracusa_quote { { "复奏", 3, 0 } };
    const auto stable_opening = choose_dynamic_primary_pact(r4_route, single_siracusa_quote, catalog, 8);
    assert(stable_opening.valid && stable_opening.ranking.front().pact == "叙拉古");
    assert(stable_opening.primary_pact == "卡西米尔");
    auto siracusa_activation_quotes = single_siracusa_quote;
    siracusa_activation_quotes.push_back({ "伺夜", 3, 1 });
    assert(choose_dynamic_primary_pact(r4_route, siracusa_activation_quotes, catalog, 8).primary_pact == "叙拉古");

    // The round-six shop had two Victoria engines and an installed Iberia
    // pair. Paying five funds for the two could still activate neither pact.
    auto installed_iberia = dynamic_policy;
    installed_iberia.primary_pact = "伊比利亚";
    installed_iberia.enabled_core_pacts = { "伊比利亚", "维多利亚" };
    installed_iberia.round = 6;
    installed_iberia.shop_level = 3;
    installed_iberia.bench_occupied = 1;
    installed_iberia.owned = { { "深靛", { 1, true, true } }, { "蓝毒", { 1, false, true } } };
    std::vector<ShopOffer> victoria_pivot { { "慕斯", 2, 0 }, { "Miss.Christine", 3, 1 } };
    assert(choose_dynamic_primary_pact(installed_iberia, victoria_pivot, catalog, 9).primary_pact == "伊比利亚");
    victoria_pivot.push_back({ "凯瑟琳", 3, 2 });
    assert(choose_dynamic_primary_pact(installed_iberia, victoria_pivot, catalog, 7).primary_pact == "伊比利亚");
    assert(choose_dynamic_primary_pact(installed_iberia, victoria_pivot, catalog, 9).primary_pact == "维多利亚");
    installed_iberia.bench_occupied = 8;
    assert(choose_dynamic_primary_pact(installed_iberia, victoria_pivot, catalog, 9).primary_pact == "伊比利亚");
    installed_iberia.bench_occupied = 1;
    installed_iberia.disabled_pacts = { "伊比利亚" };
    assert(choose_dynamic_primary_pact(installed_iberia, victoria_pivot, catalog, 9).primary_pact == "维多利亚");

    {
        // Buying three cheap members and affording the named growth source
        // individually does not mean the same funded package contains both.
        installed_iberia.disabled_pacts.clear();
        const std::vector<ShopOffer> partial_victoria { { "哈洛德", 3, 0 },
                                                        { "凯瑟琳", 3, 1 },
                                                        { "白铁", 3, 2 },
                                                        { "涤火杰西卡", 4, 3 } };
        const auto victoria_signal = [](const DynamicPactChoice& choice) -> DynamicPactSignal {
            const auto signal = std::ranges::find(choice.ranking, "维多利亚", &DynamicPactSignal::pact);
            assert(signal != choice.ranking.end());
            return *signal;
        };
        const auto partial_quote = choose_dynamic_primary_pact(installed_iberia, partial_victoria, catalog, 9);
        assert(
            victoria_signal(partial_quote).activation_ready && !victoria_signal(partial_quote).funded_growth_package_cost);
        assert(partial_quote.primary_pact == "伊比利亚");
        const auto funded_quote = choose_dynamic_primary_pact(installed_iberia, partial_victoria, catalog, 10);
        assert(victoria_signal(funded_quote).funded_growth_package_cost == 10);
        const auto locked_iberia = [&] {
            auto locked = installed_iberia;
            locked.primary_locked_after_activation = true;
            locked.owned["流明"] = { 1, false, true };
            locked.observed_pact_layers["伊比利亚"] = 0;
            locked.bench_occupied = -1;
            return locked;
        }();
        const auto unknown_slots = choose_dynamic_primary_pact(locked_iberia, partial_victoria, catalog, 10);
        assert(!victoria_signal(unknown_slots).funded_growth_package_cost && unknown_slots.primary_pact == "伊比利亚");
    }

    {
        // N12 R6: a verified recruit filled Victoria's remaining membership
        // slot before a paid refresh produced the competing Kjerag quotes.
        PreparationPolicy route;
        route.primary_pact = "卡西米尔";
        route.selected_strategy_id = "band_survive";
        route.dynamic_primary_pact = true;
        route.round = 6;
        route.shop_level = 3;
        route.deployed_population = 8;
        route.bench_occupied = 1;
        route.owned = { { "哈洛德", { 1, false, true } }, { "慕斯", { 1, false, true } },
                        { "拜松", { 1, false, true } },   { "波登可", { 1, false, true } },
                        { "瑕光", { 1, false, true } },   { "褐果", { 1, false, false } },
                        { "角峰", { 1, false, true } },   { "野鬃", { 1, false, true } },
                        { "霜叶", { 1, true, true } } };
        const std::vector<ShopOffer> first_shop { { "拜松", 2, 3 },
                                                  { "幽灵鲨", 2, 2 },
                                                  { "风絮", 3, 1 },
                                                  { "Miss.Christine", 3, 0 } };
        const std::vector<ShopOffer> refreshed_shop { { "极光", 3, 3 },
                                                      { "哈洛德", 3, 2 },
                                                      { "摆渡人", 2, 1 },
                                                      { "初雪", 3, 0 } };
        assert(choose_dynamic_primary_pact(route, first_shop, catalog, 9).primary_pact == "维多利亚");
        route.primary_pact = "维多利亚";
        assert(choose_dynamic_primary_pact(route, refreshed_shop, catalog, 5).primary_pact == "谢拉格");
        route.owned["Miss.Christine"] = { 1, false, false };
        ++route.bench_occupied;
        const auto funded = choose_dynamic_primary_pact(route, refreshed_shop, catalog, 5);
        assert(funded.primary_pact == "维多利亚" && funded.ranking.front().pact == "谢拉格");
        assert(funded.ranking.front().funded_growth_package_cost == 3);
        const auto incumbent = std::ranges::find(funded.ranking, "维多利亚", &DynamicPactSignal::pact);
        assert(incumbent != funded.ranking.end() && incumbent->funded_growth_package_cost == 0);
        assert(choose_preparation(route, 5, refreshed_shop, catalog).selected_pact == "维多利亚");

        auto alternate_ready = route;
        alternate_ready.owned.erase("拜松");
        alternate_ready.owned.erase("野鬃");
        alternate_ready.owned["初雪"] = { 1, false, true };
        alternate_ready.owned["极光"] = { 1, false, true };
        assert(choose_dynamic_primary_pact(alternate_ready, {}, catalog, 5).primary_pact == "谢拉格");
        route.disabled_pacts = { "维多利亚" };
        assert(choose_dynamic_primary_pact(route, refreshed_shop, catalog, 5).primary_pact == "谢拉格");
    }

    {
        // N12 R6: two newly purchased Syracuse operators were still on the
        // bench when a refresh offered Istina and no third Ursus member.
        PreparationPolicy syracusa_opening;
        syracusa_opening.primary_pact = "叙拉古";
        syracusa_opening.selected_strategy_id = "band_copy";
        syracusa_opening.dynamic_primary_pact = true;
        syracusa_opening.round = 6;
        syracusa_opening.shop_level = 3;
        syracusa_opening.deployed_population = 8;
        syracusa_opening.bench_occupied = 3;
        syracusa_opening.enabled_core_pacts = { "阿戈尔", "叙拉古", "乌萨斯" };
        syracusa_opening.owned = { { "霜叶", { 1, false, true } },
                                   { "幽灵鲨", { 2, false, true } },
                                   { "折桠", { 1, false, true } },
                                   { "复奏", { 1, false, false } },
                                   { "忍冬", { 1, false, false } } };
        std::vector<ShopOffer> refreshed { { "深巡", 3, 3 }, { "真理", 1, 2 }, { "灰喉", 2, 1 }, { "极光", 3, 0 } };
        const auto speculative = choose_dynamic_primary_pact(syracusa_opening, refreshed, catalog, 3);
        assert(speculative.primary_pact == "叙拉古" && speculative.ranking.front().pact == "乌萨斯");
        assert(!speculative.ranking.front().funded_growth_package_cost);
        refreshed.push_back({ "奥尔佳", 2, 4 });
        assert(choose_dynamic_primary_pact(syracusa_opening, refreshed, catalog, 3).primary_pact == "乌萨斯");
        syracusa_opening.disabled_pacts = { "叙拉古" };
        assert(choose_dynamic_primary_pact(syracusa_opening, refreshed, catalog, 3).primary_pact == "乌萨斯");
    }

    // Live regulation 5 R5. Purchasing Pramanix kept two owned Kjerag
    // members but removed her offer score before she could be deployed.
    PreparationPolicy bought_kjerag_engine;
    bought_kjerag_engine.primary_pact = "谢拉格";
    bought_kjerag_engine.enabled_core_pacts = { "谢拉格", "莱塔尼亚" };
    bought_kjerag_engine.round = 5;
    bought_kjerag_engine.shop_level = 3;
    bought_kjerag_engine.bench_occupied = 1;
    bought_kjerag_engine.owned = { { "角峰", { 1, false, true } }, { "初雪", { 1, false, false } } };
    const std::vector<ShopOffer> competing_two_cards { { "地灵", 2, 1 }, { "卡涅利安", 3, 3 } };
    const auto after_kjerag_purchase = choose_dynamic_primary_pact(bought_kjerag_engine, competing_two_cards, catalog, 5);
    assert(after_kjerag_purchase.valid && after_kjerag_purchase.primary_pact == "谢拉格");
    assert(after_kjerag_purchase.ranking.front().pact == "莱塔尼亚");
    assert(!after_kjerag_purchase.ranking.front().funded_growth_package_cost);
    bought_kjerag_engine.disabled_pacts = { "谢拉格" };
    assert(choose_dynamic_primary_pact(bought_kjerag_engine, competing_two_cards, catalog, 5).primary_pact == "莱塔尼亚");

    auto live_ursus_transition = transition_pivot_policy;
    live_ursus_transition.primary_pact = "乌萨斯";
    live_ursus_transition.enabled_core_pacts = { "乌萨斯", "阿戈尔" };
    live_ursus_transition.owned = { { "折桠", { 1, false, true } } };
    const auto keep_transition = choose_dynamic_primary_pact(live_ursus_transition, { { "幽灵鲨", 2, 0 } }, catalog);
    assert(keep_transition.valid && keep_transition.primary_pact == "乌萨斯");
    const auto denser_argo = choose_dynamic_primary_pact(
        live_ursus_transition,
        { { "幽灵鲨", 2, 0 }, { "斯卡蒂", 3, 1 }, { "海沫", 3, 2 } },
        catalog);
    assert(denser_argo.valid && denser_argo.primary_pact == "阿戈尔");
    assert(is_primary_output_candidate("幽灵鲨", "阿戈尔"));
    assert(is_primary_growth_engine("幽灵鲨", "阿戈尔"));
    auto ussus_shop_policy = dynamic_policy;
    ussus_shop_policy.primary_pact = "维多利亚";
    ussus_shop_policy.enabled_core_pacts = { "乌萨斯", "维多利亚" };
    const auto ussus_shop_choice = choose_dynamic_primary_pact(
        ussus_shop_policy,
        { { "烈夏", 2, 0 }, { "折桠", 2, 1 }, { "夏栎", 2, 2 } },
        catalog);
    assert(ussus_shop_choice.valid && ussus_shop_choice.primary_pact == "乌萨斯");
    const auto ussus_shop_signal =
        std::find_if(ussus_shop_choice.ranking.begin(), ussus_shop_choice.ranking.end(), [](const auto& signal) {
            return signal.pact == "乌萨斯";
        });
    assert(ussus_shop_signal != ussus_shop_choice.ranking.end());
    assert(ussus_shop_signal->growth_engine_offers == 2 && ussus_shop_signal->role_signal);
    const auto density_only_choice = choose_dynamic_primary_pact(
        dynamic_policy,
        { { "慕斯", 2, 0 }, { "涤火杰西卡", 2, 1 }, { "白铁", 2, 2 } },
        catalog);
    assert(density_only_choice.valid && density_only_choice.primary_pact == "维多利亚");
    const auto density_signal =
        std::find_if(density_only_choice.ranking.begin(), density_only_choice.ranking.end(), [](const auto& signal) {
            return signal.pact == "维多利亚";
        });
    assert(density_signal != density_only_choice.ranking.end() && density_signal->distinct_members >= 3);
    assert(density_signal->activation_ready && density_signal->role_signal);
    auto budgeted_formation = dynamic_policy;
    budgeted_formation.enabled_core_pacts = { "维多利亚" };
    const std::vector<ShopOffer> activation_quotes { { "慕斯", 3, 0 },
                                                     { "涤火杰西卡", 2, 1 },
                                                     { "白铁", 2, 2 },
                                                     { "慕斯", 2, 3 } };
    auto activation = choose_dynamic_primary_pact(budgeted_formation, activation_quotes, catalog, 3);
    assert(activation.valid && activation.ranking.front().distinct_members == 3);
    assert(activation.ranking.front().reachable_members == 1 && !activation.ranking.front().activation_ready);
    activation = choose_dynamic_primary_pact(budgeted_formation, activation_quotes, catalog, 6);
    assert(activation.ranking.front().reachable_members == 3 && activation.ranking.front().activation_ready);
    budgeted_formation.bench_occupied = 8;
    activation = choose_dynamic_primary_pact(budgeted_formation, activation_quotes, catalog, 6);
    assert(activation.ranking.front().reachable_members == 2 && !activation.ranking.front().activation_ready);
    auto below_victoria_window = dynamic_policy;
    below_victoria_window.enabled_core_pacts = { "维多利亚" };
    below_victoria_window.shop_level = 2;
    const auto below_window_choice = choose_dynamic_primary_pact(
        below_victoria_window,
        { { "慕斯", 2, 0 }, { "涤火杰西卡", 2, 1 }, { "白铁", 2, 2 } },
        catalog);
    assert(below_window_choice.valid && below_window_choice.primary_pact == "维多利亚");
    const auto below_window_signal =
        std::find_if(below_window_choice.ranking.begin(), below_window_choice.ranking.end(), [](const auto& signal) {
            return signal.pact == "维多利亚";
        });
    assert(below_window_signal != below_window_choice.ranking.end() && !below_window_signal->book_window_met);
    below_victoria_window.shop_level = 3;
    assert(choose_dynamic_primary_pact(
               below_victoria_window,
               { { "慕斯", 2, 0 }, { "涤火杰西卡", 2, 1 }, { "白铁", 2, 2 } },
               catalog)
               .valid);
    auto yan_density_policy = dynamic_policy;
    yan_density_policy.primary_pact = "阿戈尔";
    yan_density_policy.enabled_core_pacts = { "炎", "阿戈尔" };
    const auto yan_density_choice = choose_dynamic_primary_pact(
        yan_density_policy,
        { { "望", 2, 0 }, { "拜松", 2, 1 }, { "烛煌", 2, 2 } },
        catalog);
    assert(yan_density_choice.valid && yan_density_choice.primary_pact == "炎");
    auto owned_engine_policy = dynamic_policy;
    owned_engine_policy.owned["幽灵鲨"] = { 1, false, false };
    const auto owned_engine_choice = choose_dynamic_primary_pact(owned_engine_policy, { { "烛煌", 2, 0 } }, catalog);
    assert(owned_engine_choice.valid && !owned_engine_choice.ranking.empty());
    const auto argo_signal =
        std::find_if(owned_engine_choice.ranking.begin(), owned_engine_choice.ranking.end(), [](const auto& signal) {
            return signal.pact == "阿戈尔";
        });
    assert(argo_signal != owned_engine_choice.ranking.end() && argo_signal->growth_engine_owned == 1);
    assert(!argo_signal->activation_ready && argo_signal->role_signal);
    const auto argo_roles = assess_primary_roles("阿戈尔", { "幽灵鲨", "归溟幽灵鲨", "歌蕾蒂娅" }, catalog);
    assert(argo_roles.complete() && argo_roles.growth_engine_owned >= 1 && argo_roles.output_owned >= 1);
    const auto argo_late_roles = assess_primary_roles("阿戈尔", { "浊心斯卡蒂", "乌尔比安", "克莱门莎" }, catalog);
    assert(argo_late_roles.growth_engine_owned >= 1 && argo_late_roles.output_owned >= 2);
    const auto argo_density_without_roles = assess_primary_roles("阿戈尔", { "歌蕾蒂娅", "深巡", "水月" }, catalog);
    assert(!argo_density_without_roles.complete() && argo_density_without_roles.growth_engine_owned == 0);
    const auto victoria_roles = assess_primary_roles("维多利亚", { "慕斯", "水灯心", "涤火杰西卡" }, catalog);
    assert(victoria_roles.output_owned >= 2);
    const auto explicit_preference = [&] {
        auto policy = dynamic_policy;
        policy.dynamic_primary_pact = true;
        policy.primary_pact = "阿戈尔";
        policy.shop_level = 4;
        policy.allow_refresh = false;
        return choose_preparation(policy, 4, { { "慕斯", 2, 0 }, { "涤火杰西卡", 2, 1 }, { "白铁", 2, 2 } }, catalog);
    }();
    assert(
        explicit_preference.action == PreparationAction::Buy && explicit_preference.selected_pact == "维多利亚" &&
        explicit_preference.name == "涤火杰西卡");
    auto dynamic_buy = dynamic_policy;
    dynamic_buy.primary_pact = "auto";
    dynamic_buy.allow_refresh = false;
    const auto dynamic_preparation =
        choose_preparation(dynamic_buy, 4, { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } }, catalog);
    assert(dynamic_preparation.action == PreparationAction::Buy && dynamic_preparation.selected_pact == "维多利亚");
    // The normal GUI always enables dynamic decisions while reusing the
    // guarded executor. The deterministic legacy test mode remains separate.
    auto dynamic_decision = dynamic_policy;
    dynamic_decision.basic_mode = true;
    dynamic_decision.dynamic_decision_mode = true;
    dynamic_decision.primary_pact = "auto";
    dynamic_decision.allow_refresh = false;
    const auto dynamic_decision_preparation =
        choose_preparation(dynamic_decision, 4, { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } }, catalog);
    assert(
        dynamic_decision_preparation.action == PreparationAction::Buy &&
        dynamic_decision_preparation.selected_pact == "维多利亚" &&
        dynamic_decision_preparation.name == dynamic_preparation.name && dynamic_decision_preparation.name == "烛煌" &&
        dynamic_decision_preparation.reason.find("Phase one") == std::string::npos);
    auto upgrade_window = dynamic_decision;
    upgrade_window.primary_pact = "维多利亚";
    upgrade_window.shop_level = 2;
    assert(should_upgrade_dynamic_shop(upgrade_window, 5, 4, {}, catalog));
    assert(!should_upgrade_dynamic_shop(upgrade_window, 5, 4, { { "慕斯", 2, 0 } }, catalog));
    upgrade_window.shop_level = 3;
    assert(!should_upgrade_dynamic_shop(upgrade_window, 5, 4, {}, catalog));
    upgrade_window.owned["慕斯"] = { 1, false, true };
    upgrade_window.owned["Miss.Christine"] = { 1, false, true };
    upgrade_window.owned["水灯心"] = { 1, false, true };
    assert(dynamic_target_shop_level(upgrade_window, catalog) == 5);
    assert(should_upgrade_dynamic_shop(upgrade_window, 8, 4, {}, catalog));
    auto full_upgrade_window = upgrade_window;
    full_upgrade_window.shop_level = 4;
    full_upgrade_window.deployed_population = 8;
    for (const auto* name : { "泡泡", "地灵", "空弦", "褐果", "摆渡人" }) {
        full_upgrade_window.owned[name] = { 1, false, true };
    }
    assert(!should_upgrade_dynamic_shop(full_upgrade_window, 10, 8, { { "慕斯", 2, 0 } }, catalog));
    full_upgrade_window.full_field_offer_improvements["慕斯"] = 0;
    assert(should_upgrade_dynamic_shop(full_upgrade_window, 10, 8, { { "慕斯", 2, 0 } }, catalog));
    full_upgrade_window.full_field_offer_improvements["慕斯"] = 100;
    assert(!should_upgrade_dynamic_shop(full_upgrade_window, 10, 8, { { "慕斯", 2, 0 } }, catalog));
    full_upgrade_window.full_field_offer_improvements["慕斯"] = 0;
    full_upgrade_window.owned["慕斯"].copies = 2;
    assert(!should_upgrade_dynamic_shop(full_upgrade_window, 10, 8, { { "慕斯", 2, 0 } }, catalog));
    auto harmony_window = upgrade_window;
    harmony_window.owned.erase("水灯心");
    harmony_window.owned["魔王"] = { 1, false, true };
    assert(dynamic_target_shop_level(harmony_window, catalog) == 5);
    harmony_window.disabled_pacts = { "调和" };
    assert(dynamic_target_shop_level(harmony_window, catalog) == 3);
    PreparationPolicy egir_terminal_window;
    egir_terminal_window.primary_pact = "阿戈尔";
    egir_terminal_window.shop_level = 5;
    egir_terminal_window.owned = { { "幽灵鲨", { 1, false, true } }, { "安哲拉", { 1, true, true } },
                                   { "深巡", { 1, false, true } },   { "水月", { 1, false, true } },
                                   { "灰喉", { 1, false, true } },   { "纯烬艾雅法拉", { 1, false, true } } };
    assert(dynamic_target_shop_level(egir_terminal_window, catalog) == 6);
    auto egir_pair_window = egir_terminal_window;
    egir_pair_window.dynamic_decision_mode = true;
    egir_pair_window.owned["斯卡蒂"] = { 2, false, true };
    egir_pair_window.early_board_ready = true;
    egir_pair_window.current_life = 18;
    egir_pair_window.last_round_life_loss = 0;
    egir_pair_window.round = 9;
    egir_pair_window.economy_scenario_horizon_round = 14;
    std::optional<ShopUpgradeHold> upgrade_hold;
    assert(!should_upgrade_dynamic_shop(egir_pair_window, 10, 6, {}, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->promotion_target == "斯卡蒂" && upgrade_hold->promotion_recruit_budget == 4);
    assert(!should_upgrade_dynamic_shop(egir_pair_window, 3, 0, { { "斯卡蒂", 3, 0 } }, catalog, &upgrade_hold));
    assert(!upgrade_hold);
    egir_pair_window.last_round_life_loss = 6;
    assert(should_upgrade_dynamic_shop(egir_pair_window, 10, 6, {}, catalog, &upgrade_hold));
    assert(!upgrade_hold);
    egir_pair_window.owned.erase("斯卡蒂");
    assert(should_upgrade_dynamic_shop(egir_pair_window, 10, 6, {}, catalog, &upgrade_hold));
    auto victoria_pair_window = full_upgrade_window;
    victoria_pair_window.shop_level = 5;
    victoria_pair_window.carries = { "水灯心", "涤火杰西卡", "烛煌" };
    assert(dynamic_target_shop_level(victoria_pair_window, catalog) == 6);
    assert(!should_upgrade_dynamic_shop(victoria_pair_window, 10, 6, {}, catalog, &upgrade_hold));
    assert(upgrade_hold && !upgrade_hold->next_round_upgrade_price);

    auto discount_window = upgrade_window;
    discount_window.shop_level = 3;
    discount_window.early_board_ready = true;
    discount_window.current_life = 21;
    discount_window.last_round_life_loss = 0;
    discount_window.deployed_population = 5;
    discount_window.round = 8;
    discount_window.economy_scenario_horizon_round = 14;
    discount_window.early_board_scores = { { "褐果", 900 } };
    const std::vector<ShopOffer> available_healer { { "褐果", 2, 0 } };
    assert(!should_upgrade_dynamic_shop(discount_window, 7, 6, available_healer, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->next_round_upgrade_price == 5);
    discount_window.boss_preparation = true;
    assert(!should_upgrade_dynamic_shop(discount_window, 7, 6, available_healer, catalog, &upgrade_hold));
    assert(upgrade_hold && !upgrade_hold->next_round_upgrade_price);
    discount_window.boss_preparation = false;
    discount_window.shop_discount_wait_level = 3;
    discount_window.shop_discount_wait_round = 8;
    discount_window.round = 9;
    assert(should_upgrade_dynamic_shop(discount_window, 6, 5, available_healer, catalog, &upgrade_hold));

    // D7 round 4: five fielded bodies and no bench did not make book III
    // more useful than the affordable first healer on the current page.
    auto opening_roles = discount_window;
    opening_roles.shop_level = 2;
    opening_roles.shop_discount_wait_level = 0;
    opening_roles.shop_discount_wait_round = 0;
    opening_roles.round = 4;
    opening_roles.selected_strategy_id = "band_evolve";
    opening_roles.primary_pact = "阿戈尔";
    opening_roles.bench_occupied = 0;
    opening_roles.deployed_population = 5;
    opening_roles.owned = { { "幽灵鲨", { 1, false, true } },
                            { "杰克", { 2, false, true } },
                            { "卡达", { 1, false, true } },
                            { "夏栎", { 1, false, true } } };
    opening_roles.early_board_scores = { { "幽灵鲨", 500 }, { "哈洛德", 900 }, { "复奏", 600 }, { "波登可", 600 } };
    const std::vector<ShopOffer> opening_roles_quotes { { "幽灵鲨", 2, 0 },
                                                        { "哈洛德", 3, 1 },
                                                        { "复奏", 3, 2 },
                                                        { "波登可", 3, 3 } };
    assert(choose_preparation(opening_roles, 7, opening_roles_quotes, catalog).name == "哈洛德");
    assert(!should_upgrade_dynamic_shop(opening_roles, 7, 7, opening_roles_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("哈洛德") != std::string::npos);
    assert(should_upgrade_dynamic_shop(opening_roles, 7, 0, opening_roles_quotes, catalog));
    assert(should_upgrade_dynamic_shop(opening_roles, 7, 7, {}, catalog));
    assert(should_upgrade_dynamic_shop(opening_roles, 10, 7, opening_roles_quotes, catalog));

    // D4 R14 took a ten-gold book-VI upgrade with eleven gold and a
    // full bench. Neither the reroll nor a new four-gold carry fit.
    auto boss_book = victoria_pair_window;
    boss_book.boss_preparation = true;
    boss_book.round = 14;
    boss_book.early_board_ready = true;
    boss_book.last_round_life_loss = 8;
    boss_book.deployed_population = 8;
    boss_book.bench_occupied = 10;
    boss_book.allow_refresh = true;
    boss_book.carries = { "水灯心", "涤火杰西卡", "烛煌" };
    assert(!should_upgrade_dynamic_shop(boss_book, 11, 10, {}, catalog, &upgrade_hold));
    assert(upgrade_hold && !upgrade_hold->next_round_upgrade_price);
    assert(!should_upgrade_dynamic_shop(boss_book, 15, 10, {}, catalog));
    boss_book.bench_occupied = 8;
    assert(!should_upgrade_dynamic_shop(boss_book, 11, 10, {}, catalog));
    assert(!should_upgrade_dynamic_shop(boss_book, 14, 10, {}, catalog));
    assert(should_upgrade_dynamic_shop(boss_book, 15, 10, {}, catalog));
    boss_book.free_refreshes = 1;
    assert(should_upgrade_dynamic_shop(boss_book, 14, 10, {}, catalog));
    boss_book.shop_frozen_this_round = true;
    assert(!should_upgrade_dynamic_shop(boss_book, 15, 10, {}, catalog));

    // Regulation 4, round 3. The book-I upgrade and one 2-gold recruit
    // leave one coin. The visible shop can instead develop two field roles.
    auto early_budget = discount_window;
    early_budget.primary_pact = "乌萨斯";
    early_budget.selected_strategy_id = "band_price";
    early_budget.shop_level = 1;
    early_budget.round = 3;
    early_budget.deployed_population = 4;
    early_budget.bench_occupied = 0;
    early_budget.primary_locked_after_activation = false;
    early_budget.dynamic_primary_pact = true;
    early_budget.disabled_pacts = { "维多利亚", "莱塔尼亚", "炎", "叙拉古", "助力", "聚合" };
    early_budget.enabled_core_pacts.clear();
    for (const auto& rule : pact_requirements()) {
        if (rule.core &&
            std::ranges::find(early_budget.disabled_pacts, rule.name) == early_budget.disabled_pacts.end()) {
            early_budget.enabled_core_pacts.push_back(rule.name);
        }
    }
    early_budget.owned = { { "折桠", { 1, false, true } },
                           { "摆渡人", { 1, false, true } },
                           { "灰喉", { 1, false, true } },
                           { "角峰", { 1, false, true } } };
    early_budget.early_board_scores = { { "卡达", 1600 }, { "烈夏", 500 }, { "角峰", 500 } };
    const std::vector<ShopOffer> early_quotes { { "角峰", 2, 2 }, { "烈夏", 2, 1 }, { "卡达", 2, 0 } };
    assert(!should_upgrade_dynamic_shop(early_budget, 6, 3, early_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->next_round_upgrade_price == 2);
    assert(
        upgrade_hold->reason.find("卡达") != std::string::npos &&
        upgrade_hold->reason.find("烈夏") != std::string::npos);
    early_budget.shop_discount_wait_level = 1;
    early_budget.shop_discount_wait_round = 3;
    assert(!should_upgrade_dynamic_shop(early_budget, 4, 3, { { "烈夏", 2, 1 } }, catalog));
    assert(should_upgrade_dynamic_shop(early_budget, 4, 0, { { "烈夏", 2, 1 } }, catalog));
    early_budget.round = 4;
    assert(should_upgrade_dynamic_shop(early_budget, 7, 2, {}, catalog));
    early_budget.round = 3;
    early_budget.shop_discount_wait_level = 0;
    early_budget.selected_strategy_id = "band_cannot";
    assert(should_upgrade_dynamic_shop(early_budget, 6, 3, early_quotes, catalog));

    // Independent D4 round 5 offered Christine at book II. Opening III
    // for seven of eight funds left her card visible but unaffordable.
    PreparationPolicy victoria_opening;
    victoria_opening.primary_pact = "维多利亚";
    victoria_opening.selected_strategy_id = "band_sarkazb";
    victoria_opening.dynamic_decision_mode = true;
    victoria_opening.dynamic_primary_pact = true;
    victoria_opening.shop_level = 2;
    victoria_opening.round = 5;
    victoria_opening.current_life = 40;
    victoria_opening.last_round_life_loss = 0;
    victoria_opening.early_board_ready = true;
    victoria_opening.deployed_population = 8;
    victoria_opening.bench_occupied = 0;
    victoria_opening.economy_scenario_horizon_round = 14;
    victoria_opening.growth_scenario_horizon_round = 14;
    victoria_opening.disabled_pacts = { "叙拉古", "谢拉格", "炎", "莱塔尼亚", "迅捷", "不屈" };
    for (const auto* name : { "卡达", "夏栎", "慕斯", "摆渡人", "深靛", "灰喉", "烈夏", "褐果" }) {
        victoria_opening.owned[name] = { 1, false, true };
    }
    victoria_opening.full_field_offer_improvements = { { "Miss.Christine", 1420 },
                                                       { "折桠", 0 },
                                                       { "波登可", 120 },
                                                       { "蛇屠箱", 120 } };
    const std::vector<ShopOffer> victoria_quotes { { "Miss.Christine", 3, 3 },
                                                   { "蛇屠箱", 3, 2 },
                                                   { "波登可", 3, 1 },
                                                   { "折桠", 2, 0 } };
    assert(choose_preparation(victoria_opening, 8, victoria_quotes, catalog).name == "Miss.Christine");
    assert(!should_upgrade_dynamic_shop(victoria_opening, 8, 7, victoria_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("Miss.Christine") != std::string::npos);
    assert(should_upgrade_dynamic_shop(victoria_opening, 10, 7, victoria_quotes, catalog));
    assert(should_upgrade_dynamic_shop(victoria_opening, 8, 0, victoria_quotes, catalog));
    victoria_opening.full_field_offer_improvements["Miss.Christine"] = 0;
    assert(should_upgrade_dynamic_shop(victoria_opening, 8, 7, victoria_quotes, catalog));

    // Unchanged D4 second run: round 5 had a three-gold Harold with a
    // positive full-field replacement review, but upgrading left one gold.
    auto d4_victoria = victoria_opening;
    d4_victoria.selected_strategy_id = "band_dance";
    d4_victoria.current_life = 28;
    d4_victoria.disabled_pacts = { "谢拉格", "萨尔贡", "乌萨斯", "伊比利亚", "精准", "不屈" };
    d4_victoria.owned = { { "卡达", { 2, false, true } }, { "摆渡人", { 2, false, true } },
                          { "夏栎", { 1, false, true } }, { "慕斯", { 1, false, true } },
                          { "褐果", { 1, false, true } }, { "陨星", { 1, false, true } } };
    d4_victoria.full_field_offer_improvements = { { "哈洛德", 520 },
                                                  { "奥斯塔", 240 },
                                                  { "渡桥", 240 },
                                                  { "蛇屠箱", 240 } };
    const std::vector<ShopOffer> d4_round5 { { "蛇屠箱", 3, 3 },
                                             { "奥斯塔", 3, 2 },
                                             { "哈洛德", 3, 1 },
                                             { "渡桥", 3, 0 } };
    assert(choose_preparation(d4_victoria, 8, d4_round5, catalog).name == "哈洛德");
    assert(!should_upgrade_dynamic_shop(d4_victoria, 8, 7, d4_round5, catalog, &upgrade_hold));
    assert(
        upgrade_hold && upgrade_hold->reason.find("哈洛德") != std::string::npos &&
        !upgrade_hold->next_round_upgrade_price);
    assert(should_upgrade_dynamic_shop(d4_victoria, 10, 7, d4_round5, catalog));
    d4_victoria.full_field_offer_improvements["哈洛德"] = 0;
    assert(should_upgrade_dynamic_shop(d4_victoria, 8, 7, d4_round5, catalog));
    d4_victoria.full_field_offer_improvements.erase("哈洛德");
    assert(should_upgrade_dynamic_shop(d4_victoria, 8, 7, d4_round5, catalog));

    // Round 6 at book III can already roll missing Victoria names. A
    // ten-gold upgrade with eleven in hand would leave no recruitment budget.
    d4_victoria.shop_level = 3;
    d4_victoria.round = 6;
    d4_victoria.full_field_offer_improvements.clear();
    const std::vector<ShopOffer> d4_round6 { { "陨星", 2, 3 }, { "罗比菈塔", 3, 2 }, { "矩", 3, 1 }, { "青枳", 3, 0 } };
    assert(!should_upgrade_dynamic_shop(d4_victoria, 11, 10, d4_round6, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->next_round_upgrade_price == 9);
    assert(choose_preparation(d4_victoria, 11, d4_round6, catalog).action == PreparationAction::Refresh);
    assert(should_upgrade_dynamic_shop(d4_victoria, 14, 10, d4_round6, catalog));
    auto no_refresh_window = d4_victoria;
    no_refresh_window.allow_refresh = false;
    assert(should_upgrade_dynamic_shop(no_refresh_window, 11, 10, d4_round6, catalog));
    no_refresh_window = d4_victoria;
    no_refresh_window.last_round_life_loss = 3;
    assert(should_upgrade_dynamic_shop(no_refresh_window, 11, 10, d4_round6, catalog));
    auto thin_current_pool = catalog;
    thin_current_pool.erase("Miss.Christine");
    thin_current_pool.erase("哈洛德");
    thin_current_pool.erase("凯瑟琳");
    assert(should_upgrade_dynamic_shop(d4_victoria, 11, 10, d4_round6, thin_current_pool));
    auto retaining_window = d4_victoria;
    retaining_window.selected_strategy_id = "band_cannot";
    assert(should_upgrade_dynamic_shop(retaining_window, 11, 10, d4_round6, catalog));
    d4_victoria.shop_discount_wait_level = 3;
    d4_victoria.shop_discount_wait_round = 6;
    d4_victoria.round = 7;
    assert(should_upgrade_dynamic_shop(d4_victoria, 11, 9, d4_round6, catalog));

    // Regulation 4, third trial, round 7. After the book-IV fee, two
    // gold covers a refresh and Istina, but not a book-III conversion source.
    auto d4_ursus = d4_victoria;
    d4_ursus.primary_pact = "乌萨斯";
    d4_ursus.disabled_pacts.clear();
    d4_ursus.shop_discount_wait_level = 0;
    d4_ursus.shop_discount_wait_round = -1;
    d4_ursus.bench_occupied = 1;
    d4_ursus.minimum_recruit_price = 1;
    d4_ursus.owned = { { "折桠", { 1, true, true } },  { "烈夏", { 1, false, true } }, { "灰喉", { 1, false, true } },
                       { "夏栎", { 1, false, true } }, { "寒檀", { 1, false, true } }, { "空弦", { 1, false, true } },
                       { "褐果", { 1, false, true } }, { "角峰", { 1, false, true } } };
    const std::vector<ShopOffer> d4_ursus_round7 { { "风丸", 3, 3 },
                                                   { "雪猎", 3, 2 },
                                                   { "摆渡人", 2, 1 },
                                                   { "宴", 3, 0 } };
    assert(!should_upgrade_dynamic_shop(d4_ursus, 11, 9, d4_ursus_round7, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->next_round_upgrade_price == 8);
    assert(should_upgrade_dynamic_shop(d4_ursus, 13, 9, d4_ursus_round7, catalog));
    auto without_conversion_source = catalog;
    without_conversion_source.erase("乌啾");
    assert(should_upgrade_dynamic_shop(d4_ursus, 11, 9, d4_ursus_round7, without_conversion_source));
    assert(!should_upgrade_dynamic_shop(d4_ursus, 3, 2, d4_ursus_round7, catalog));
    d4_ursus.free_refreshes = 1;
    assert(should_upgrade_dynamic_shop(d4_ursus, 12, 9, d4_ursus_round7, catalog));
    d4_ursus.shop_discount_wait_level = 3;
    d4_ursus.shop_discount_wait_round = 6;
    assert(should_upgrade_dynamic_shop(d4_ursus, 11, 9, d4_ursus_round7, catalog));

    // The N12 m12 round-7 pair already owned Istina. Its remaining
    // activation choices cannot be bought with the single post-refresh coin.
    auto n12_ursus = d4_ursus;
    n12_ursus.selected_strategy_id = "band_fang";
    n12_ursus.current_life = 24;
    n12_ursus.bench_occupied = 0;
    n12_ursus.free_refreshes = 0;
    n12_ursus.owned = { { "折桠", { 1, false, true } }, { "真理", { 1, false, true } },
                        { "野鬃", { 1, false, true } }, { "拉普兰德", { 1, false, true } },
                        { "渡桥", { 1, false, true } }, { "夏栎", { 1, false, true } },
                        { "复奏", { 1, false, true } }, { "莎草", { 1, false, true } } };
    const std::vector<ShopOffer> n12_ursus_round7 {
        { "罗比菈塔", 3, 0 },
        { "伊桑", 3, 2 },
        { "瑕光", 3, 3 },
        { "折光", 3, 4 },
    };
    assert(!should_upgrade_dynamic_shop(n12_ursus, 11, 9, n12_ursus_round7, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("activation roll") != std::string::npos);
    assert(choose_preparation(n12_ursus, 11, n12_ursus_round7, catalog).action == PreparationAction::Refresh);
    assert(should_upgrade_dynamic_shop(n12_ursus, 11, 8, n12_ursus_round7, catalog));
    n12_ursus.free_refreshes = 1;
    assert(should_upgrade_dynamic_shop(n12_ursus, 11, 9, n12_ursus_round7, catalog));

    // Recorded regulation-3 round-7 shop and roster. The positive and zero
    // outcomes isolate the live replacement review input to the policy.
    auto kjerag_market = discount_window;
    kjerag_market.primary_pact = "谢拉格";
    kjerag_market.primary_locked_after_activation = true;
    kjerag_market.growth_primary_active_verified = true;
    kjerag_market.current_life = 26;
    kjerag_market.round = 7;
    kjerag_market.shop_discount_wait_round = 6;
    kjerag_market.deployed_population = 8;
    kjerag_market.bench_occupied = 0;
    kjerag_market.observed_pact_layers = { { "谢拉格", 4 } };
    kjerag_market.owned = {};
    for (const auto* name : { "初雪", "哈洛德", "摆渡人", "极光", "波登可", "空弦", "角峰", "陨星" }) {
        kjerag_market.owned[name] = { 1, std::string_view(name) == "陨星", true };
    }
    kjerag_market.full_field_offer_improvements = { { "雪猎", 2800 }, { "初雪", 0 }, { "风絮", 0 } };
    const std::vector<ShopOffer> kjerag_quotes { { "雪猎", 3, 2 }, { "初雪", 3, 0 }, { "风絮", 3, 3 } };
    assert(choose_preparation(kjerag_market, 10, kjerag_quotes, catalog).name == "雪猎");
    assert(!should_upgrade_dynamic_shop(kjerag_market, 10, 8, kjerag_quotes, catalog, &upgrade_hold));
    assert(
        upgrade_hold && upgrade_hold->reason.find("雪猎") != std::string::npos &&
        !upgrade_hold->next_round_upgrade_price);
    assert(should_upgrade_dynamic_shop(kjerag_market, 11, 8, kjerag_quotes, catalog, &upgrade_hold));
    kjerag_market.full_field_offer_improvements["雪猎"] = 0;
    assert(should_upgrade_dynamic_shop(kjerag_market, 10, 8, kjerag_quotes, catalog, &upgrade_hold));
    kjerag_market.full_field_offer_improvements["雪猎"] = 2800;
    kjerag_market.growth_primary_active_verified = false;
    assert(should_upgrade_dynamic_shop(kjerag_market, 10, 8, kjerag_quotes, catalog, &upgrade_hold));

    auto kjerag_first_stacker = kjerag_market;
    kjerag_first_stacker.selected_strategy_id = "band_lmlee";
    kjerag_first_stacker.allow_refresh = true;
    kjerag_first_stacker.growth_primary_active_verified = true;
    kjerag_first_stacker.shop_level = 4;
    kjerag_first_stacker.round = 10;
    kjerag_first_stacker.current_life = 16;
    kjerag_first_stacker.economy_scenario_horizon_round = 14;
    kjerag_first_stacker.growth_scenario_horizon_round = 14;
    kjerag_first_stacker.shop_discount_wait_level = 0;
    kjerag_first_stacker.shop_discount_wait_round = 0;
    kjerag_first_stacker.owned.erase("初雪");
    kjerag_first_stacker.owned["灵知"] = { 1, false, true };
    kjerag_first_stacker.full_field_offer_improvements.clear();
    const std::vector<ShopOffer> d6_kjerag_book_four {
        { "维伊", 3, 4 }, { "烈夏", 2, 3 }, { "山", 3, 2 }, { "维伊", 3, 1 }, { "淬羽赫默", 3, 0 },
    };
    assert(!should_upgrade_dynamic_shop(kjerag_first_stacker, 12, 9, d6_kjerag_book_four, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("first Kjerag freeze stacker") != std::string::npos);
    assert(upgrade_hold->next_round_upgrade_price == 8);
    assert(should_upgrade_dynamic_shop(kjerag_first_stacker, 13, 9, {}, catalog));
    assert(should_upgrade_dynamic_shop(kjerag_first_stacker, 12, 0, {}, catalog));
    kjerag_first_stacker.shop_discount_wait_level = 4;
    kjerag_first_stacker.shop_discount_wait_round = 10;
    assert(choose_preparation(kjerag_first_stacker, 4, {}, catalog).action == PreparationAction::Refresh);
    assert(choose_preparation(kjerag_first_stacker, 3, {}, catalog).action != PreparationAction::Refresh);
    ++kjerag_first_stacker.round;
    assert(should_upgrade_dynamic_shop(kjerag_first_stacker, 12, 8, {}, catalog));
    kjerag_first_stacker.shop_level = 5;
    assert(!should_upgrade_dynamic_shop(kjerag_first_stacker, 12, 12, {}, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->next_round_upgrade_price == 11);
    kjerag_first_stacker.owned["初雪"] = { 1, false, false };
    assert(should_upgrade_dynamic_shop(kjerag_first_stacker, 12, 12, {}, catalog));

    auto ordinary_budget = dynamic_decision;
    ordinary_budget.selected_strategy_id = "band_siracusa";
    ordinary_budget.deployed_population = 3;
    ordinary_budget.early_board_scores = { { "褐果", 900 }, { "赫默", 900 } };
    const auto healer_catalog = std::map<std::string, std::vector<std::string>> { { "褐果", {} }, { "赫默", {} } };
    const std::vector<ShopOffer> healer_quotes { { "褐果", 2, 0 }, { "赫默", 3, 1 } };
    assert(choose_preparation(ordinary_budget, 3, healer_quotes, healer_catalog).name == "赫默");
    ordinary_budget.selected_strategy_id = "band_cannot";
    assert(choose_preparation(ordinary_budget, 3, healer_quotes, healer_catalog).name == "褐果");
    ordinary_budget.selected_strategy_id = "band_siracusa";
    ordinary_budget.early_board_scores["褐果"] = 1100;
    assert(choose_preparation(ordinary_budget, 3, healer_quotes, healer_catalog).name == "褐果");

    egir_terminal_window.owned["乌尔比安"] = { 1, false, false };
    assert(dynamic_target_shop_level(egir_terminal_window, catalog) == 5);
    egir_terminal_window.owned.erase("乌尔比安");
    egir_terminal_window.owned["克莱门莎"] = { 1, false, true };
    assert(dynamic_target_shop_level(egir_terminal_window, catalog) == 5);
    assert(is_primary_output_candidate("克莱门莎", "阿戈尔"));
    assert(is_primary_output_candidate("幽灵鲨", "阿戈尔"));
    assert(is_primary_output_candidate("斯卡蒂", "阿戈尔"));
    assert(!is_terminal_output_candidate("幽灵鲨", "阿戈尔"));
    assert(!is_terminal_output_candidate("斯卡蒂", "阿戈尔"));
    assert(is_terminal_output_candidate("克莱门莎", "阿戈尔"));
    assert(is_terminal_output_candidate("乌尔比安", "阿戈尔"));
    assert(is_primary_output_candidate("维伊", "乌萨斯"));
    assert(!is_terminal_output_candidate("维伊", "乌萨斯"));
    assert(is_terminal_output_candidate("怒潮凛冬", "乌萨斯"));
    assert(is_terminal_output_candidate("塔露拉", "乌萨斯"));
    assert(!is_primary_output_candidate("归溟幽灵鲨", "阿戈尔"));
    assert(!is_primary_output_candidate("浊心斯卡蒂", "阿戈尔"));
    auto egir_gift = egir_terminal_window;
    egir_gift.dynamic_decision_mode = true;
    egir_gift.owned.erase("克莱门莎");
    const auto egir_gift_ranking = rank_promotion_rewards(egir_gift, { "浊心斯卡蒂", "克莱门莎" }, catalog);
    assert(egir_gift_ranking.size() == 2 && egir_gift_ranking.front().name == "克莱门莎");
    upgrade_window.primary_pact = "auto";
    assert(!should_upgrade_dynamic_shop(upgrade_window, 5, 4, {}, catalog));
    upgrade_window.early_board_ready = true;
    upgrade_window.last_round_life_loss = 2;
    upgrade_window.shop_level = 2;
    assert(should_upgrade_dynamic_shop(upgrade_window, 5, 4, { { "慕斯", 2, 0 } }, catalog));
    assert(!should_upgrade_dynamic_shop(upgrade_window, 3, 4, {}, catalog));
    upgrade_window.last_round_life_loss = 6;
    assert(!should_upgrade_dynamic_shop(upgrade_window, 5, 4, {}, catalog));
    // D5 R9: a verified 10-point loss left 15 life and 11 funds, equal to
    // the book-V quote. An improvement could still be found in the live shop.
    auto damaged_ursus_board = dynamic_decision;
    damaged_ursus_board.selected_strategy_id = "band_weakness";
    damaged_ursus_board.primary_pact = "乌萨斯";
    damaged_ursus_board.primary_locked_after_activation = true;
    damaged_ursus_board.round = 9;
    damaged_ursus_board.shop_level = 4;
    damaged_ursus_board.current_life = 15;
    damaged_ursus_board.last_round_life_loss = 10;
    damaged_ursus_board.deployed_population = 8;
    damaged_ursus_board.bench_occupied = 5;
    damaged_ursus_board.early_board_ready = true;
    damaged_ursus_board.allow_refresh = true;
    damaged_ursus_board.minimum_recruit_price = 1;
    damaged_ursus_board.owned = { { "折桠", { 1, false, true } },   { "野鬃", { 1, false, true } },
                                  { "真理", { 1, false, true } },   { "奥尔佳", { 1, false, true } },
                                  { "锡人", { 1, false, true } },   { "卡达", { 1, false, true } },
                                  { "哈洛德", { 1, false, true } }, { "Miss.Christine", { 1, false, true } } };
    const std::vector<ShopOffer> recovery_quotes { { "至简", 1, 4 },
                                                   { "历阵锐枪芬", 3, 3 },
                                                   { "远牙", 3, 2 },
                                                   { "瑕光", 3, 1 },
                                                   { "波登可", 3, 0 } };
    assert(dynamic_target_shop_level(damaged_ursus_board, catalog) > damaged_ursus_board.shop_level);
    assert(!should_upgrade_dynamic_shop(damaged_ursus_board, 11, 11, recovery_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("recent durability loss") != std::string::npos);
    assert(should_upgrade_dynamic_shop(damaged_ursus_board, 11, 0, recovery_quotes, catalog, &upgrade_hold));
    assert(!upgrade_hold);
    damaged_ursus_board.allow_refresh = false;
    assert(should_upgrade_dynamic_shop(damaged_ursus_board, 11, 11, {}, catalog, &upgrade_hold));
    assert(!upgrade_hold);

    // At the N12 boss shop neither individually quoted Hellagur improved
    // the full field. Two separate refreshes could not pay for a promotion.
    auto ursus_boss_shop = damaged_ursus_board;
    ursus_boss_shop.round = 14;
    ursus_boss_shop.shop_level = 5;
    ursus_boss_shop.boss_preparation = true;
    ursus_boss_shop.bench_occupied = 8;
    ursus_boss_shop.full_field_offer_improvements["赫拉格"] = 0;
    const std::vector<ShopOffer> hellagur_quote { { "赫拉格", 3, 3 } };
    assert(choose_preparation(ursus_boss_shop, 9, hellagur_quote, catalog).action != PreparationAction::Buy);
    ursus_boss_shop.owned["赫拉格"] = { 1, false, false };
    assert(choose_preparation(ursus_boss_shop, 6, hellagur_quote, catalog).action != PreparationAction::Buy);
    const std::vector<ShopOffer> hellagur_pair { { "赫拉格", 3, 3 }, { "赫拉格", 3, 4 } };
    assert(choose_preparation(ursus_boss_shop, 6, hellagur_pair, catalog).name == "赫拉格");
    assert(choose_preparation(ursus_boss_shop, 5, hellagur_pair, catalog).action != PreparationAction::Buy);
    ursus_boss_shop.owned.erase("赫拉格");
    ursus_boss_shop.full_field_offer_improvements["赫拉格"] = 600;
    assert(choose_preparation(ursus_boss_shop, 9, hellagur_quote, catalog).name == "赫拉格");
    ursus_boss_shop.full_field_offer_improvements["赫拉格"] = 0;
    ursus_boss_shop.boss_preparation = false;
    assert(choose_preparation(ursus_boss_shop, 9, hellagur_quote, catalog).name == "赫拉格");

    // N12 R8: the projected full-field Black Key exchange is affordable,
    // but paying the visible book quote leaves only enough for equipment.
    auto damaged_kazimierz = damaged_ursus_board;
    damaged_kazimierz.primary_pact = "卡西米尔";
    damaged_kazimierz.selected_strategy_id = "band_survive";
    damaged_kazimierz.current_life = 13;
    damaged_kazimierz.round = 8;
    damaged_kazimierz.bench_occupied = 2;
    damaged_kazimierz.allow_refresh = true;
    damaged_kazimierz.enabled_core_pacts = { "卡西米尔", "莱塔尼亚", "伊比利亚", "阿戈尔" };
    damaged_kazimierz.owned = {
        { "历阵锐枪芬", { 1, false, true } }, { "吉星", { 1, false, true } },   { "哈洛德", { 1, false, true } },
        { "复奏", { 1, false, true } },       { "幽灵鲨", { 1, false, false } }, { "深靛", { 1, true, true } },
        { "灰喉", { 1, false, true } },       { "砾", { 1, false, true } },       { "野鬃", { 2, false, true } }
    };
    assert(dynamic_target_shop_level(damaged_kazimierz, catalog) == 6);
    damaged_kazimierz.full_field_offer_improvements = {
        { "黑键", 360 }, { "伊桑", 240 }, { "夜莺", 240 }, { "斯卡蒂", 0 }, { "杰克", 0 }
    };
    const std::vector<ShopOffer> live_recovery { { "多功能补剂", 2, 5 }, { "黑键", 3, 4 }, { "斯卡蒂", 3, 3 },
                                                  { "伊桑", 3, 2 }, { "杰克", 2, 1 }, { "夜莺", 3, 0 } };
    auto black_key_recovery = choose_preparation(damaged_kazimierz, 13, live_recovery, catalog);
    assert(black_key_recovery.action == PreparationAction::Buy && black_key_recovery.name == "黑键" &&
           black_key_recovery.selected_pact == "卡西米尔");
    assert(!should_upgrade_dynamic_shop(damaged_kazimierz, 13, 11, live_recovery, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("recent durability loss") != std::string::npos);
    assert(should_upgrade_dynamic_shop(damaged_kazimierz, 14, 11, live_recovery, catalog));
    damaged_kazimierz.current_life = 21;
    assert(choose_preparation(damaged_kazimierz, 13, live_recovery, catalog)
               .reason.find("on-field improvement after recent durability loss") == std::string::npos);

    // N12 Victoria R7 bought U-Official for a 240-point tier difference,
    // then spent again to replace him with Catherine before either could fight.
    auto victoria_recovery = damaged_kazimierz;
    victoria_recovery.primary_pact = "维多利亚";
    victoria_recovery.selected_strategy_id = "band_fang";
    victoria_recovery.enabled_core_pacts = { "维多利亚" };
    victoria_recovery.support_pacts = { "奥术", "远见" };
    victoria_recovery.owned = { { "Miss.Christine", { 1, false, true } },
                                { "慕斯", { 1, false, true } },
                                { "渡桥", { 1, false, true } } };
    victoria_recovery.round = 7;
    victoria_recovery.growth_scenario_horizon_round = 14;
    victoria_recovery.shop_level = 4;
    victoria_recovery.last_round_life_loss = 7;
    victoria_recovery.earlier_round_life_loss = 1;
    victoria_recovery.current_life = 16;
    victoria_recovery.ordinary_refreshes_this_round = 0;
    victoria_recovery.full_field_offer_improvements = { { "乌有", 240 }, { "初雪", 0 }, { "星源", 0 }, { "莎草", 0 } };
    victoria_recovery.full_field_tier_only_offers = { "乌有" };
    const std::vector<ShopOffer> victoria_weak_shop { { "乌有", 3, 4 },
                                                      { "初雪", 3, 3 },
                                                      { "星源", 3, 2 },
                                                      { "莎草", 3, 1 } };
    const auto kate_search = choose_preparation(victoria_recovery, 10, victoria_weak_shop, catalog);
    assert(
        kate_search.action == PreparationAction::Refresh && kate_search.price == 1 &&
        kate_search.reason.find("tier-only exchange") != std::string::npos);
    assert(choose_preparation(victoria_recovery, 3, victoria_weak_shop, catalog).name == "乌有");
    assert(prefer_owned_urgent_reinforcement(victoria_recovery, 10, victoria_weak_shop, catalog, 120));
    victoria_recovery.ordinary_refreshes_this_round = 1;
    assert(choose_preparation(victoria_recovery, 10, victoria_weak_shop, catalog).name == "乌有");
    victoria_recovery.ordinary_refreshes_this_round = 0;
    victoria_recovery.current_life = 7;
    assert(choose_preparation(victoria_recovery, 10, victoria_weak_shop, catalog).name == "乌有");
    victoria_recovery.current_life = 16;
    victoria_recovery.full_field_offer_improvements["凯瑟琳"] = 1600;
    const std::vector<ShopOffer> victoria_real_recruit { { "凯瑟琳", 3, 2 }, { "乌有", 3, 4 } };
    assert(choose_preparation(victoria_recovery, 10, victoria_real_recruit, catalog).name == "凯瑟琳");

    // N12 R11 spent three on U-Official before using the stronger owned Fang.
    // Compare verified full-field quotes before spending or selling for space.
    auto late_kazimierz = damaged_kazimierz;
    late_kazimierz.round = 11;
    late_kazimierz.current_life = 2;
    late_kazimierz.last_round_life_loss = 7;
    late_kazimierz.earlier_round_life_loss = 1;
    late_kazimierz.bench_occupied = 8;
    late_kazimierz.full_field_offer_improvements = { { "乌有", 1990 }, { "归溟幽灵鲨", 1210 } };
    const std::vector<ShopOffer> late_recovery_quotes { { "乌有", 3, 3 }, { "归溟幽灵鲨", 3, 2 } };
    assert(prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 3590));
    assert(prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 1990));
    assert(!prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 1210));
    assert(!prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 0));
    late_kazimierz.bench_occupied = 10;
    assert(prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 3590));
    assert(!prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 1210));
    assert(prefer_owned_urgent_reinforcement(late_kazimierz, 1, late_recovery_quotes, catalog, 1210));
    late_kazimierz.boss_preparation = true;
    assert(!prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 3590));
    late_kazimierz.boss_preparation = false;
    late_kazimierz.last_round_life_loss = 0;
    assert(!prefer_owned_urgent_reinforcement(late_kazimierz, 11, late_recovery_quotes, catalog, 3590));

    const ReplacementChoice held_reinforcement { .found = true,
                                                 .incoming = "安洁莉娜",
                                                 .outgoing = "摆渡人",
                                                 .x = 620,
                                                 .y = 330,
                                                 .improvement = 2980 };
    ReplacementChoice weak_quote { .found = true,
                                   .incoming = "风丸",
                                   .outgoing = "摆渡人",
                                   .x = 620,
                                   .y = 330,
                                   .improvement = 120 };
    assert(owned_reinforcement_reserves_receiver(held_reinforcement, weak_quote));
    weak_quote.outgoing = "矩";
    assert(!owned_reinforcement_reserves_receiver(held_reinforcement, weak_quote));
    weak_quote.outgoing = held_reinforcement.outgoing;
    weak_quote.improvement = 3100;
    assert(!owned_reinforcement_reserves_receiver(held_reinforcement, weak_quote));
    weak_quote.improvement = 120;
    weak_quote.heals_frontline = true;
    assert(!owned_reinforcement_reserves_receiver(held_reinforcement, weak_quote));
    weak_quote.heals_frontline = false;
    weak_quote.restores_strategy_core = true;
    assert(!owned_reinforcement_reserves_receiver(held_reinforcement, weak_quote));

    // N12 Sargon R9, entering with 17 life after losing 6 and 5 in
    // consecutive waves. Paying 10 of 11 leaves no budget for Ethan.
    auto damaged_sargon = damaged_kazimierz;
    damaged_sargon.selected_strategy_id = "band_copy";
    damaged_sargon.primary_pact = "萨尔贡";
    damaged_sargon.round = 9;
    damaged_sargon.growth_scenario_horizon_round = 14;
    damaged_sargon.current_life = 17;
    damaged_sargon.last_round_life_loss = 5;
    damaged_sargon.earlier_round_life_loss = 6;
    damaged_sargon.bench_occupied = 5;
    damaged_sargon.enabled_core_pacts = { "萨尔贡", "乌萨斯", "莱塔尼亚", "炎" };
    damaged_sargon.owned = { { "泡泡", { 1, false, true } },     { "艾丝黛尔", { 1, false, true } },
                             { "卡涅利安", { 2, false, true } }, { "莎草", { 1, false, true } },
                             { "空弦", { 1, false, true } },     { "灰喉", { 1, false, true } },
                             { "至简", { 2, false, true } },     { "拜松", { 1, false, true } } };
    damaged_sargon.full_field_offer_improvements = { { "伊桑", 240 }, { "锡人", 120 }, { "风絮", 0 }, { "凯瑟琳", 0 } };
    const std::vector<ShopOffer> damaged_sargon_quotes { { "M3茧甲", 2, 5 }, { "凯瑟琳", 3, 4 }, { "风絮", 3, 3 },
                                                         { "锡人", 3, 2 },   { "伊桑", 3, 1 },   { "风絮", 3, 0 } };
    assert(choose_preparation(damaged_sargon, 11, damaged_sargon_quotes, catalog).name == "伊桑");
    assert(!should_upgrade_dynamic_shop(damaged_sargon, 11, 10, damaged_sargon_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("recent durability loss") != std::string::npos);
    assert(should_upgrade_dynamic_shop(damaged_sargon, 13, 10, damaged_sargon_quotes, catalog));
    damaged_sargon.earlier_round_life_loss = -1;
    assert(should_upgrade_dynamic_shop(damaged_sargon, 11, 10, damaged_sargon_quotes, catalog));

    // N12 Kjerag R10 entered with six life after two eight-life losses.
    // Book V took nine of twelve gold and the last three bought an idle
    // second Pramanix; a refresh would have required a useful recruit budget.
    auto critical_kjerag = damaged_kazimierz;
    critical_kjerag.primary_pact = "谢拉格";
    critical_kjerag.enabled_core_pacts = { "谢拉格", "维多利亚", "卡西米尔" };
    critical_kjerag.round = 10;
    critical_kjerag.current_life = 6;
    critical_kjerag.last_round_life_loss = 8;
    critical_kjerag.earlier_round_life_loss = 8;
    critical_kjerag.growth_scenario_horizon_round = 14;
    critical_kjerag.bench_occupied = 9;
    critical_kjerag.owned = {
        { "初雪", { 1, false, true } },  { "哈洛德", { 1, false, true } }, { "星源", { 1, false, true } },
        { "极光", { 1, false, true } },  { "空弦", { 1, false, true } },   { "耶拉", { 1, false, true } },
        { "角峰", { 1, true, true } },   { "青枳", { 1, false, true } },   { "华法琳", { 1, false, false } },
        { "忍冬", { 1, false, false } }, { "慕斯", { 1, false, false } },  { "摆渡人", { 1, false, false } },
        { "深靛", { 1, false, false } }, { "瑰盐", { 1, false, false } },  { "蓝毒", { 1, false, false } },
        { "褐果", { 1, false, false } }, { "锡人", { 1, false, false } }
    };
    const std::vector<ShopOffer> critical_kjerag_quotes {
        { "拉普兰德", 2, 0 }, { "初雪", 3, 1 },   { "白铁", 3, 2 },
        { "夏栎", 2, 3 },     { "凯瑟琳", 3, 4 }, { "卡西米尔竞技旗", 2, 5 },
    };
    critical_kjerag.full_field_offer_improvements = {
        { "拉普兰德", 0 }, { "初雪", 0 }, { "白铁", 0 }, { "夏栎", 0 }, { "凯瑟琳", 0 },
    };
    assert(
        choose_preparation(critical_kjerag, 12, critical_kjerag_quotes, catalog).action == PreparationAction::Refresh);
    assert(!should_upgrade_dynamic_shop(critical_kjerag, 12, 9, critical_kjerag_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("recent durability loss") != std::string::npos);
    assert(should_upgrade_dynamic_shop(critical_kjerag, 13, 9, critical_kjerag_quotes, catalog));
    // The N12 Victoria R12 sale brought funds from 12 to 13, with nine
    // needed for book VI and none of the visible recruits strengthening the field.
    auto late_victoria = critical_kjerag;
    late_victoria.primary_pact = "维多利亚";
    late_victoria.selected_strategy_id = "band_fang";
    late_victoria.enabled_core_pacts = { "维多利亚" };
    late_victoria.round = 12;
    late_victoria.shop_level = 5;
    late_victoria.current_life = 3;
    late_victoria.earlier_round_life_loss = 6;
    late_victoria.owned = { { "Miss.Christine", { 1, false, true } }, { "凯瑟琳", { 1, true, true } },
                            { "卡达", { 1, false, false } },          { "塔露拉", { 1, false, false } },
                            { "夜莺", { 1, false, true } },           { "慕斯", { 1, false, true } },
                            { "摆渡人", { 1, true, false } },         { "水灯心", { 1, false, true } },
                            { "涤火杰西卡", { 2, false, true } },     { "深巡", { 1, false, false } },
                            { "空弦", { 1, false, true } },           { "维娜·维多利亚", { 1, false, true } },
                            { "罗比菈塔", { 1, false, false } } };
    late_victoria.full_field_offer_improvements = { { "深巡", 0 },
                                                    { "雪猎", 0 },
                                                    { "奥尔佳", 0 },
                                                    { "烈夏", 0 },
                                                    { "山", 0 } };
    const std::vector<ShopOffer> late_victoria_quotes { { "深巡", 3, 3 },
                                                        { "雪猎", 3, 4 },
                                                        { "奥尔佳", 3, 1 },
                                                        { "烈夏", 2, 0 },
                                                        { "山", 3, 2 } };
    assert(next_wave_may_be_lethal(late_victoria));
    assert(choose_preparation(late_victoria, 13, late_victoria_quotes, catalog).action == PreparationAction::Refresh);
    assert(!should_upgrade_dynamic_shop(late_victoria, 13, 9, late_victoria_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("potentially fatal late wave") != std::string::npos);
    assert(should_upgrade_dynamic_shop(late_victoria, 14, 9, late_victoria_quotes, catalog));
    late_victoria.last_round_life_loss = 0;
    assert(!next_wave_may_be_lethal(late_victoria));
    critical_kjerag.owned["初雪"].copies = 2;
    assert(choose_preparation(critical_kjerag, 12, critical_kjerag_quotes, catalog).name == "初雪");
    critical_kjerag.owned["初雪"].copies = 1;
    critical_kjerag.current_life = 14;
    assert(choose_preparation(critical_kjerag, 12, critical_kjerag_quotes, catalog).name == "初雪");

    // N12 m03 R11 had 9 durability, kept after one clean round and a
    // seven-point loss. Wendy had no available swap on either shop.
    auto late_iberia = late_victoria;
    late_iberia.primary_pact = "伊比利亚";
    late_iberia.enabled_core_pacts = { "伊比利亚" };
    late_iberia.round = 11;
    late_iberia.shop_level = 4;
    late_iberia.current_life = 9;
    late_iberia.earlier_round_life_loss = 7;
    late_iberia.bench_occupied = 5;
    late_iberia.owned = { { "历阵锐枪芬", { 1, false, true } }, { "复奏", { 1, true, true } },
                          { "拉普兰德", { 2, false, true } },   { "旅骨", { 2, false, true } },
                          { "深靛", { 1, true, true } },        { "蓝毒", { 2, false, true } },
                          { "褐果", { 1, false, true } },       { "流明", { 1, false, true } } };
    late_iberia.full_field_offer_improvements = { { "温蒂", 0 } };
    const std::vector<ShopOffer> wendy_quote { { "温蒂", 3, 0 } };
    assert(choose_preparation(late_iberia, 11, wendy_quote, catalog).action == PreparationAction::Refresh);
    late_iberia.owned["温蒂"] = { 1, false, false };
    assert(choose_preparation(late_iberia, 6, wendy_quote, catalog).action == PreparationAction::Refresh);
    const std::vector<ShopOffer> wendy_pair { { "温蒂", 3, 0 }, { "温蒂", 3, 1 } };
    assert(choose_preparation(late_iberia, 6, wendy_pair, catalog).name == "温蒂");
    late_iberia.owned.erase("温蒂");
    late_iberia.full_field_offer_improvements.at("温蒂") = 500;
    assert(choose_preparation(late_iberia, 11, wendy_quote, catalog).name == "温蒂");
    late_iberia.full_field_offer_improvements.at("温蒂") = 0;
    late_iberia.current_life = 16;
    assert(choose_preparation(late_iberia, 11, wendy_quote, catalog).name == "温蒂");

    // N12 m03 R12 with three durability. Paying eight for book V exhausted
    // all funds beyond Pith, while the visible board still needed help.
    late_iberia.round = 12;
    late_iberia.bench_occupied = 9;
    late_iberia.current_life = 3;
    late_iberia.last_round_life_loss = 6;
    late_iberia.earlier_round_life_loss = 0;
    late_iberia.full_field_offer_improvements = {
        { "莎草", 450 }, { "山", 120 }, { "海沫", 0 }, { "安洁莉娜", 0 }, { "奥斯塔", 0 },
    };
    late_iberia.full_field_tier_only_offers = { "山" };
    const std::vector<ShopOffer> lethal_iberia_quotes {
        { "莎草", 3, 3 }, { "山", 3, 4 }, { "海沫", 3, 2 }, { "安洁莉娜", 3, 1 }, { "奥斯塔", 3, 0 },
    };
    assert(choose_preparation(late_iberia, 11, lethal_iberia_quotes, catalog).name == "莎草");
    assert(!should_upgrade_dynamic_shop(late_iberia, 11, 8, lethal_iberia_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("another recruit opportunity") != std::string::npos);
    assert(should_upgrade_dynamic_shop(late_iberia, 11, 4, lethal_iberia_quotes, catalog));
    late_iberia.allow_refresh = false;
    assert(should_upgrade_dynamic_shop(late_iberia, 11, 8, lethal_iberia_quotes, catalog));

    auto same_shop_window = dynamic_decision;
    same_shop_window.primary_pact = "乌萨斯";
    same_shop_window.shop_level = 2;
    same_shop_window.round = 4;
    same_shop_window.deployed_population = 4;
    same_shop_window.early_board_ready = true;
    same_shop_window.last_round_life_loss = 0;
    same_shop_window.owned = { { "烈夏", { 1, false, true } } };
    const std::vector<ShopOffer> ursus_triple { { "真理", 1, 0 },
                                                { "真理", 1, 1 },
                                                { "摆渡人", 2, 2 },
                                                { "真理", 1, 3 } };
    assert(!should_upgrade_dynamic_shop(same_shop_window, 7, 7, ursus_triple, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->promotion_target == "真理" && upgrade_hold->promotion_recruit_budget == 3);
    assert(should_upgrade_dynamic_shop(same_shop_window, 10, 7, ursus_triple, catalog, &upgrade_hold));
    auto promotion_purchase = choose_preparation(same_shop_window, 7, ursus_triple, catalog);
    assert(promotion_purchase.action == PreparationAction::Buy && promotion_purchase.name == "真理");
    assert(promotion_purchase.reason.find("visible copies") != std::string::npos);
    same_shop_window.bench_occupied = 8;
    assert(should_upgrade_dynamic_shop(same_shop_window, 7, 7, ursus_triple, catalog, &upgrade_hold));
    same_shop_window.bench_occupied = 0;
    assert(should_upgrade_dynamic_shop(same_shop_window, 2, 2, ursus_triple, catalog, &upgrade_hold));
    same_shop_window.tactical_elite_purchase_pending = true;
    assert(should_upgrade_dynamic_shop(same_shop_window, 7, 7, ursus_triple, catalog, &upgrade_hold));
    // N12 band_survive, round 3. Paying 3 gold for book II first
    // leaves only enough for one of the two visible Indigo copies.
    auto opening_indigo = dynamic_decision;
    opening_indigo.selected_strategy_id = "band_survive";
    opening_indigo.primary_pact = "卡西米尔";
    opening_indigo.enabled_core_pacts = { "卡西米尔", "伊比利亚", "阿戈尔" };
    opening_indigo.dynamic_primary_pact = true;
    opening_indigo.shop_level = 1;
    opening_indigo.round = 3;
    opening_indigo.deployed_population = 4;
    opening_indigo.bench_occupied = 0;
    opening_indigo.early_board_ready = true;
    opening_indigo.last_round_life_loss = 0;
    opening_indigo.owned = {
        { "幽灵鲨", { 1, false, true } }, { "野鬃", { 2, false, true } }, { "深靛", { 1, false, true } }
    };
    const std::vector<ShopOffer> indigo_shop {
        { "深靛", 2, 0 }, { "卡达", 2, 1 }, { "深靛", 2, 2 }, { "虹彩活血饮料", 1, 3 }
    };
    assert(!should_upgrade_dynamic_shop(opening_indigo, 6, 3, indigo_shop, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->promotion_target == "深靛" && upgrade_hold->promotion_recruit_budget == 4);
    const auto first_indigo = choose_preparation(opening_indigo, 6, indigo_shop, catalog);
    assert(first_indigo.action == PreparationAction::Buy && first_indigo.name == "深靛" &&
           first_indigo.selected_pact == "卡西米尔");
    assert(first_indigo.reason.find("opening field stacker") != std::string::npos);
    auto paired_indigo = opening_indigo;
    assert(add_initial_copies(paired_indigo.owned.at("深靛")));
    ++paired_indigo.bench_occupied;
    const std::vector<ShopOffer> after_first_indigo(indigo_shop.begin() + 1, indigo_shop.end());
    assert(!should_upgrade_dynamic_shop(paired_indigo, 4, 3, after_first_indigo, catalog));
    const auto last_indigo = choose_preparation(paired_indigo, 4, after_first_indigo, catalog);
    assert(last_indigo.action == PreparationAction::Buy && last_indigo.name == "深靛");
    opening_indigo.primary_locked_after_activation = true;
    const auto locked_opening = choose_preparation(opening_indigo, 6, indigo_shop, catalog);
    assert(locked_opening.reason.find("opening field stacker") == std::string::npos);
    opening_indigo.primary_locked_after_activation = false;
    opening_indigo.disabled_pacts = { "伊比利亚" };
    const auto banned_opening = choose_preparation(opening_indigo, 6, indigo_shop, catalog);
    assert(banned_opening.reason.find("opening field stacker") == std::string::npos);

    // N12 m03 R4. After leaking three, five deployed and no healer, the
    // seven-coin book upgrade consumed the entire budget on this live shop.
    auto damaged_opening = dynamic_decision;
    damaged_opening.allow_refresh = true;
    damaged_opening.dynamic_primary_pact = true;
    damaged_opening.selected_strategy_id = "band_fang";
    damaged_opening.primary_pact = "莱塔尼亚";
    damaged_opening.round = 4;
    damaged_opening.shop_level = 2;
    damaged_opening.deployed_population = 5;
    damaged_opening.bench_occupied = 0;
    damaged_opening.early_board_ready = true;
    damaged_opening.early_frontline_count = 3;
    damaged_opening.last_round_life_loss = 3;
    damaged_opening.earlier_round_life_loss = 0;
    damaged_opening.current_life = 21;
    damaged_opening.ordinary_refreshes_this_round = 0;
    damaged_opening.owned = { { "地灵", { 1, false, true } },
                              { "慕斯", { 1, false, true } },
                              { "拜松", { 1, false, true } },
                              { "摆渡人", { 1, false, true } },
                              { "陨星", { 1, false, true } } };
    damaged_opening.early_board_scores = { { "矩", 600 },
                                           { "砾", 500 },
                                           { "幽灵鲨", 500 },
                                           { "摆渡人", 500 },
                                           { "莎草", early_recruit_score(PlacementRole::Healer, 3, 2, 0, false, true) },
                                           { "褐果",
                                             early_recruit_score(PlacementRole::Healer, 3, 2, 0, false, true) } };
    damaged_opening.opening_healer_recruits = { "莎草", "褐果" };
    const std::vector<ShopOffer> damaged_opening_shop { { "砾", 3, 0 },
                                                        { "矩", 3, 1 },
                                                        { "幽灵鲨", 2, 2 },
                                                        { "摆渡人", 2, 3 } };
    assert(!should_upgrade_dynamic_shop(damaged_opening, 7, 7, damaged_opening_shop, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reserved_refresh && upgrade_hold->reserved_refresh->price == 1);
    damaged_opening.free_refreshes = 1;
    assert(!should_upgrade_dynamic_shop(damaged_opening, 7, 7, damaged_opening_shop, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reserved_refresh && upgrade_hold->reserved_refresh->free_refresh);
    damaged_opening.free_refreshes = 0;
    damaged_opening.ordinary_refreshes_this_round = 1;
    assert(should_upgrade_dynamic_shop(damaged_opening, 7, 7, damaged_opening_shop, catalog));
    const std::vector<ShopOffer> visible_opening_healer { { "莎草", 3, 2 }, { "矩", 3, 1 } };
    assert(!should_upgrade_dynamic_shop(damaged_opening, 7, 7, visible_opening_healer, catalog, &upgrade_hold));
    assert(upgrade_hold && !upgrade_hold->reserved_refresh);
    assert(choose_preparation(damaged_opening, 7, visible_opening_healer, catalog).name == "莎草");
    damaged_opening.ordinary_refreshes_this_round = 0;
    assert(should_upgrade_dynamic_shop(damaged_opening, 11, 7, damaged_opening_shop, catalog));
    assert(should_upgrade_dynamic_shop(damaged_opening, 7, 0, damaged_opening_shop, catalog));
    damaged_opening.last_round_life_loss = 0;
    assert(should_upgrade_dynamic_shop(damaged_opening, 7, 7, damaged_opening_shop, catalog));
    damaged_opening.last_round_life_loss = 3;
    damaged_opening.opening_healer_recruits.clear();
    assert(should_upgrade_dynamic_shop(damaged_opening, 7, 7, damaged_opening_shop, catalog));

    auto emperor_drone_opening = dynamic_decision;
    emperor_drone_opening.selected_strategy_id = "band_emperor";
    emperor_drone_opening.primary_pact = "乌萨斯";
    emperor_drone_opening.round = 4;
    emperor_drone_opening.shop_level = 2;
    emperor_drone_opening.deployed_population = 5;
    emperor_drone_opening.early_board_ready = true;
    emperor_drone_opening.early_frontline_count = 4;
    emperor_drone_opening.last_round_life_loss = 0;
    emperor_drone_opening.owned = {
        { "折桠", { 1, false, true } },
        { "拜松", { 1, false, true } },
        { "杰克", { 1, false, true } },
        { "烈夏", { 2, false, true } },
    };
    emperor_drone_opening.opening_anti_air_recruits = { "星源", "安哲拉", "陨星" };
    const std::vector<ShopOffer> emperor_drone_shop { { "星源", 3, 1 },
                                                      { "安哲拉", 3, 2 },
                                                      { "铸铁", 3, 3 },
                                                      { "陨星", 2, 4 } };
    assert(!should_upgrade_dynamic_shop(emperor_drone_opening, 7, 7, emperor_drone_shop, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("anti-air") != std::string::npos);
    const auto drone_recruit = choose_preparation(emperor_drone_opening, 7, emperor_drone_shop, catalog);
    assert(drone_recruit.action == PreparationAction::Buy && drone_recruit.name == "陨星" && drone_recruit.price == 2);
    assert(should_upgrade_dynamic_shop(emperor_drone_opening, 7, 5, emperor_drone_shop, catalog));
    assert(should_upgrade_dynamic_shop(emperor_drone_opening, 7, 0, emperor_drone_shop, catalog));
    auto stocked_drones = emperor_drone_opening;
    stocked_drones.owned["陨星"] = { 1, false, false };
    stocked_drones.opening_anti_air_recruits.clear();
    assert(should_upgrade_dynamic_shop(stocked_drones, 7, 7, emperor_drone_shop, catalog));
    emperor_drone_opening.bench_occupied = 3;
    assert(should_upgrade_dynamic_shop(emperor_drone_opening, 7, 7, emperor_drone_shop, catalog));
    // N12 m04 R3, after the last Wild Mane copy and the Angela reward.
    auto drone_wave = dynamic_decision;
    drone_wave.selected_strategy_id = "band_fang";
    drone_wave.primary_pact = "阿戈尔";
    drone_wave.round = 3;
    drone_wave.shop_level = 1;
    drone_wave.deployed_population = 3;
    drone_wave.bench_occupied = 1;
    drone_wave.early_frontline_count = 3;
    drone_wave.last_round_life_loss = 0;
    drone_wave.owned = {
        { "幽灵鲨", { 1, false, true } },
        { "摆渡人", { 1, false, true } },
        { "野鬃", { 1, true, true } },
        { "安哲拉", { 1, false, false } },
    };
    drone_wave.opening_anti_air_count = 1;
    drone_wave.opening_anti_air_recruits = { "霜叶", "安哲拉" };
    const std::vector<ShopOffer> frostleaf_quotes { { "霜叶", 2, 0 }, { "霜叶", 2, 1 } };
    assert(should_upgrade_dynamic_shop(drone_wave, 4, 3, frostleaf_quotes, catalog));
    drone_wave.opening_anti_air_target = 2;
    assert(!should_upgrade_dynamic_shop(drone_wave, 4, 3, frostleaf_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("霜叶") != std::string::npos);
    const auto second_shooter = choose_preparation(drone_wave, 4, frostleaf_quotes, catalog);
    assert(second_shooter.action == PreparationAction::Buy && second_shooter.name == "霜叶");
    assert(should_upgrade_dynamic_shop(drone_wave, 5, 3, frostleaf_quotes, catalog));
    assert(should_upgrade_dynamic_shop(drone_wave, 4, 0, frostleaf_quotes, catalog));
    const std::vector<ShopOffer> only_existing_shooter { { "安哲拉", 2, 0 } };
    assert(should_upgrade_dynamic_shop(drone_wave, 4, 3, only_existing_shooter, catalog));
    drone_wave.opening_anti_air_count = 2;
    drone_wave.owned["霜叶"] = { 1, false, false };
    ++drone_wave.bench_occupied;
    assert(should_upgrade_dynamic_shop(drone_wave, 4, 3, frostleaf_quotes, catalog));

    auto leave_first_shop = dynamic_decision;
    leave_first_shop.shop_level = 1;
    leave_first_shop.deployed_population = 2;
    assert(should_upgrade_dynamic_shop(leave_first_shop, 5, 3, {}, catalog));
    assert(!should_upgrade_dynamic_shop(leave_first_shop, 4, 3, {}, catalog));
    leave_first_shop.primary_pact = "萨尔贡";
    leave_first_shop.last_round_life_loss = 3;
    assert(!should_upgrade_dynamic_shop(leave_first_shop, 5, 4, {}, catalog));
    leave_first_shop.last_round_life_loss = 0;
    leave_first_shop.early_frontline_count = 2;
    assert(should_upgrade_dynamic_shop(leave_first_shop, 5, 4, {}, catalog));
    // Real D1 batch3 offers. Two standing bodies did not justify consuming
    // recruitment funds in both rounds just because R1 ended without loss.
    auto thin_opening = leave_first_shop;
    thin_opening.primary_pact = "维多利亚";
    thin_opening.round = 2;
    thin_opening.bench_occupied = 0;
    thin_opening.owned = { { "慕斯", { 1, false, true } }, { "拉普兰德", { 1, false, true } } };
    const std::vector<ShopOffer> d1_round_two { { "陨星", 2, 0 }, { "摆渡人", 2, 1 }, { "夏栎", 2, 2 } };
    assert(!should_upgrade_dynamic_shop(thin_opening, 5, 4, d1_round_two, catalog));
    assert(should_upgrade_dynamic_shop(thin_opening, 6, 4, d1_round_two, catalog));
    assert(should_upgrade_dynamic_shop(thin_opening, 5, 4, { { "慕斯", 2, 0 } }, catalog));
    thin_opening.bench_occupied = 2;
    assert(should_upgrade_dynamic_shop(thin_opening, 5, 4, d1_round_two, catalog));
    thin_opening.round = 3;
    thin_opening.bench_occupied = 0;
    thin_opening.shop_level = 2;
    const std::vector<ShopOffer> d1_round_three { { "褐果", 2, 0 },
                                                  { "角峰", 2, 1 },
                                                  { "陨星", 2, 2 },
                                                  { "奥斯塔", 3, 3 } };
    assert(!should_upgrade_dynamic_shop(thin_opening, 7, 7, d1_round_three, catalog));
    assert(should_upgrade_dynamic_shop(thin_opening, 7, 0, d1_round_three, catalog));
    // Run 10 R2: five funds, a two-cost Specter and a four-cost upgrade.
    // The clean opening must not spend away the first Egir chain head.
    auto egir_early_head = leave_first_shop;
    egir_early_head.primary_pact = "阿戈尔";
    egir_early_head.owned.clear();
    egir_early_head.bench_occupied = 0;
    assert(!should_upgrade_dynamic_shop(egir_early_head, 5, 4, { { "幽灵鲨", 2, 0 } }, catalog));
    assert(should_upgrade_dynamic_shop(egir_early_head, 5, 4, {}, catalog));
    assert(should_upgrade_dynamic_shop(egir_early_head, 5, 4, { { "幽灵鲨", 6, 0 } }, catalog));
    egir_early_head.bench_occupied = 10;
    assert(should_upgrade_dynamic_shop(egir_early_head, 5, 4, { { "幽灵鲨", 2, 0 } }, catalog));
    egir_early_head.bench_occupied = 0;
    egir_early_head.owned["幽灵鲨"] = { 1, false, true };
    assert(should_upgrade_dynamic_shop(egir_early_head, 5, 4, { { "幽灵鲨", 2, 0 } }, catalog));
    // D6 R4: the opening board was clean with Specter on it. Angela was
    // affordable at book II, even though a chain could not activate yet.
    auto egir_early_link = dynamic_decision;
    egir_early_link.primary_pact = "阿戈尔";
    egir_early_link.selected_strategy_id = "band_ducklord";
    egir_early_link.round = 4;
    egir_early_link.shop_level = 2;
    egir_early_link.current_life = 29;
    egir_early_link.early_board_ready = true;
    egir_early_link.last_round_life_loss = 0;
    egir_early_link.deployed_population = 5;
    egir_early_link.bench_occupied = 0;
    egir_early_link.economy_scenario_horizon_round = 14;
    egir_early_link.growth_scenario_horizon_round = 14;
    egir_early_link.owned = { { "幽灵鲨", { 1, false, true } },
                              { "摆渡人", { 1, false, true } },
                              { "烈夏", { 1, false, true } },
                              { "褐果", { 1, false, true } },
                              { "野鬃", { 1, false, true } } };
    egir_early_link.early_board_scores = { { "瑰盐", 250 }, { "雪猎", 600 }, { "褐果", 250 }, { "安哲拉", 600 } };
    const std::vector<ShopOffer> egir_opening_shop { { "瑰盐", 3, 3 },
                                                     { "雪猎", 3, 2 },
                                                     { "褐果", 2, 1 },
                                                     { "安哲拉", 3, 0 } };
    assert(!should_upgrade_dynamic_shop(egir_early_link, 7, 7, egir_opening_shop, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("安哲拉") != std::string::npos);
    const auto egir_link_purchase = choose_preparation(egir_early_link, 7, egir_opening_shop, catalog);
    assert(egir_link_purchase.action == PreparationAction::Buy && egir_link_purchase.name == "安哲拉");
    assert(should_upgrade_dynamic_shop(egir_early_link, 10, 7, egir_opening_shop, catalog));
    assert(should_upgrade_dynamic_shop(egir_early_link, 7, 0, egir_opening_shop, catalog));
    egir_early_link.disabled_pacts = { "阿戈尔" };
    assert(should_upgrade_dynamic_shop(egir_early_link, 7, 7, egir_opening_shop, catalog));
    auto live_activation_window = dynamic_decision;
    live_activation_window.primary_pact = "莱塔尼亚";
    live_activation_window.shop_level = 2;
    live_activation_window.early_board_ready = true;
    live_activation_window.last_round_life_loss = 0;
    live_activation_window.deployed_population = 5;
    live_activation_window.owned = { { "地灵", { 1, false, true } } };
    const std::vector<ShopOffer> real_activation_shop { { "折光", 3, 1 },
                                                        { "复奏", 3, 3 },
                                                        { "艾丝黛尔", 2, 2 },
                                                        { "宴", 3, 0 } };
    assert(!should_upgrade_dynamic_shop(live_activation_window, 8, 6, real_activation_shop, catalog));
    assert(should_upgrade_dynamic_shop(live_activation_window, 8, 6, { { "折光", 3, 1 } }, catalog));
    // Two copies of one shop identity cannot stand in for two distinct
    // activation members, even though they may be useful for synthesis.
    assert(should_upgrade_dynamic_shop(live_activation_window, 8, 6, { { "折光", 3, 1 }, { "折光", 3, 3 } }, catalog));
    assert(should_upgrade_dynamic_shop(live_activation_window, 6, 0, real_activation_shop, catalog));
    // N12 R5: one Aegir member was deployed. Buying book III left one
    // coin, so neither the newly unlocked recruits nor a useful roll fit.
    auto egir_pre_activation_search = live_activation_window;
    egir_pre_activation_search.selected_strategy_id = "band_fang";
    egir_pre_activation_search.primary_pact = "阿戈尔";
    egir_pre_activation_search.round = 5;
    egir_pre_activation_search.shop_level = 2;
    egir_pre_activation_search.deployed_population = 6;
    egir_pre_activation_search.bench_occupied = 1;
    egir_pre_activation_search.current_life = 23;
    egir_pre_activation_search.economy_scenario_horizon_round = 14;
    egir_pre_activation_search.growth_scenario_horizon_round = 14;
    egir_pre_activation_search.ordinary_refreshes_this_round = 0;
    egir_pre_activation_search.allow_refresh = true;
    egir_pre_activation_search.owned = { { "安哲拉", { 1, false, true } },
                                         { "角峰", { 1, false, false } },
                                         { "雪猎", { 1, false, true } } };
    const std::vector<ShopOffer> old_book_quotes { { "雪猎", 3, 1 }, { "奥斯塔", 3, 2 }, { "艾丝黛尔", 2, 4 } };
    assert(!should_upgrade_dynamic_shop(egir_pre_activation_search, 7, 6, old_book_quotes, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("missing stacker") != std::string::npos);
    assert(
        choose_preparation(egir_pre_activation_search, 7, old_book_quotes, catalog).action ==
        PreparationAction::Refresh);
    assert(should_upgrade_dynamic_shop(egir_pre_activation_search, 10, 6, old_book_quotes, catalog));
    egir_pre_activation_search.ordinary_refreshes_this_round = 1;
    assert(should_upgrade_dynamic_shop(egir_pre_activation_search, 7, 6, old_book_quotes, catalog));
    egir_pre_activation_search.ordinary_refreshes_this_round = 0;
    egir_pre_activation_search.bench_occupied = 2;
    assert(should_upgrade_dynamic_shop(egir_pre_activation_search, 7, 6, old_book_quotes, catalog));
    {
        // N12 round 5. The ordinary purchase fallback filled the final slot
        // with Indigo and caused the reserved book-II search to disappear.
        auto search = live_activation_window;
        search.selected_strategy_id = "band_fang";
        search.round = 5;
        search.deployed_population = 7;
        search.bench_occupied = 0;
        search.current_life = 23;
        search.economy_scenario_horizon_round = 14;
        search.growth_scenario_horizon_round = 14;
        search.ordinary_refreshes_this_round = 0;
        search.allow_refresh = true;
        search.early_board_scores = { { "深靛", 600 }, { "蛇屠箱", 500 }, { "砾", 500 }, { "星源", 600 } };
        const std::vector<ShopOffer> book_two {
            { "星源", 3, 0 }, { "深靛", 2, 1 }, { "蛇屠箱", 3, 4 }, { "砾", 3, 5 }
        };
        assert(choose_preparation(search, 9, book_two, catalog).name == "深靛");
        assert(!should_upgrade_dynamic_shop(search, 9, 6, book_two, catalog, &upgrade_hold));
        assert(upgrade_hold && upgrade_hold->reserved_refresh);
        assert(
            upgrade_hold->reserved_refresh->action == PreparationAction::Refresh &&
            upgrade_hold->reserved_refresh->price == 1 && !upgrade_hold->reserved_refresh->free_refresh);
        search.free_refreshes = 1;
        assert(should_upgrade_dynamic_shop(search, 9, 6, book_two, catalog));
        assert(!should_upgrade_dynamic_shop(search, 8, 6, book_two, catalog, &upgrade_hold));
        assert(
            upgrade_hold && upgrade_hold->reserved_refresh && upgrade_hold->reserved_refresh->free_refresh &&
            upgrade_hold->reserved_refresh->price == 0);
        search.free_refreshes = 0;
        search.ordinary_refreshes_this_round = 1;
        should_upgrade_dynamic_shop(search, 8, 6, book_two, catalog, &upgrade_hold);
        assert(!upgrade_hold || !upgrade_hold->reserved_refresh);
        search.ordinary_refreshes_this_round = 0;
        should_upgrade_dynamic_shop(search, 9, 6, { { "复奏", 3, 1 } }, catalog, &upgrade_hold);
        assert(!upgrade_hold || !upgrade_hold->reserved_refresh);
    }
    // D5 R9 had no primary units in the shop, two free refreshes and an
    // upgrade that would drop available funds from twelve to one.
    auto egir_free_refresh_window = live_activation_window;
    egir_free_refresh_window.primary_pact = "阿戈尔";
    egir_free_refresh_window.selected_strategy_id = "band_yan2";
    egir_free_refresh_window.round = 9;
    egir_free_refresh_window.economy_scenario_horizon_round = 14;
    egir_free_refresh_window.growth_scenario_horizon_round = 14;
    egir_free_refresh_window.shop_level = 4;
    egir_free_refresh_window.current_life = 19;
    egir_free_refresh_window.last_round_life_loss = 3;
    egir_free_refresh_window.early_board_ready = true;
    egir_free_refresh_window.allow_refresh = true;
    egir_free_refresh_window.deployed_population = 8;
    egir_free_refresh_window.bench_occupied = 2;
    egir_free_refresh_window.free_refreshes = 2;
    egir_free_refresh_window.primary_locked_after_activation = true;
    egir_free_refresh_window.growth_primary_active_verified = true;
    egir_free_refresh_window.owned = { { "幽灵鲨", { 1, true, true } },
                                       { "斯卡蒂", { 1, false, true } },
                                       { "深巡", { 1, false, true } } };
    const std::vector<ShopOffer> egir_book_four { { "霜叶", 2, 0 }, { "伺夜", 3, 2 }, { "青枳", 3, 5 } };
    assert(!should_upgrade_dynamic_shop(egir_free_refresh_window, 12, 11, egir_book_four, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("Use free refreshes") != std::string::npos);
    assert(
        choose_preparation(egir_free_refresh_window, 12, egir_book_four, catalog).action == PreparationAction::Refresh);
    assert(should_upgrade_dynamic_shop(egir_free_refresh_window, 12, 0, egir_book_four, catalog));
    assert(should_upgrade_dynamic_shop(egir_free_refresh_window, 12, 7, egir_book_four, catalog));
    egir_free_refresh_window.free_refreshes = 0;
    assert(should_upgrade_dynamic_shop(egir_free_refresh_window, 12, 11, egir_book_four, catalog));
    // The actual fifth-book refresh left enough room to recruit but just one coin.
    egir_free_refresh_window.shop_level = 5;
    const std::vector<ShopOffer> egir_after_upgrade {
        { "幽灵鲨", 2, 0 }, { "老鲤", 4, 1 },     { "异客", 3, 2 },
        { "余", 3, 3 },     { "歌蕾蒂娅", 4, 4 }, { "瓶装烈性反应", 2, 5 }
    };
    assert(
        choose_preparation(egir_free_refresh_window, 1, egir_after_upgrade, catalog).action !=
        PreparationAction::Freeze);
    egir_free_refresh_window.full_field_offer_improvements["歌蕾蒂娅"] = 3830;
    const auto keep_egir_relay = choose_preparation(egir_free_refresh_window, 1, egir_after_upgrade, catalog);
    assert(
        keep_egir_relay.action == PreparationAction::Freeze && keep_egir_relay.freeze_target &&
        keep_egir_relay.freeze_target->name == "歌蕾蒂娅");
    assert(
        choose_preparation(egir_free_refresh_window, 4, egir_after_upgrade, catalog).action == PreparationAction::Buy);
    egir_free_refresh_window.full_field_offer_improvements["歌蕾蒂娅"] = 0;
    assert(
        choose_preparation(egir_free_refresh_window, 1, egir_after_upgrade, catalog).action !=
        PreparationAction::Freeze);
    // D4 child 3, R7. The prior round waited at book III; its next quote
    // left only two funds even though two fieldable Elysium cards cost three.
    auto iberia_sale_engine_window = live_activation_window;
    iberia_sale_engine_window.primary_pact = "伊比利亚";
    iberia_sale_engine_window.selected_strategy_id = "band_dance";
    iberia_sale_engine_window.round = 7;
    iberia_sale_engine_window.shop_level = 3;
    iberia_sale_engine_window.shop_discount_wait_level = 3;
    iberia_sale_engine_window.shop_discount_wait_round = 6;
    iberia_sale_engine_window.current_life = 28;
    iberia_sale_engine_window.deployed_population = 8;
    iberia_sale_engine_window.bench_occupied = 0;
    iberia_sale_engine_window.economy_scenario_horizon_round = 14;
    iberia_sale_engine_window.growth_scenario_horizon_round = 14;
    iberia_sale_engine_window.primary_locked_after_activation = true;
    iberia_sale_engine_window.growth_primary_active_verified = true;
    iberia_sale_engine_window.owned = { { "伺夜", { 1, false, true } }, { "拉普兰德", { 1, true, true } },
                                        { "拜松", { 1, false, true } }, { "星源", { 1, false, true } },
                                        { "海沫", { 1, false, true } }, { "深靛", { 1, false, true } },
                                        { "瑰盐", { 2, false, true } } };
    iberia_sale_engine_window.full_field_offer_improvements = { { "旅骨", 2500 }, { "乌有", 240 } };
    const std::vector<ShopOffer> iberia_book_three { { "乌有", 3, 0 },
                                                     { "旅骨", 3, 1 },
                                                     { "旅骨", 3, 2 },
                                                     { "乌有", 3, 3 } };
    assert(choose_preparation(iberia_sale_engine_window, 10, iberia_book_three, catalog).name == "旅骨");
    assert(!should_upgrade_dynamic_shop(iberia_sale_engine_window, 10, 8, iberia_book_three, catalog, &upgrade_hold));
    assert(upgrade_hold && upgrade_hold->reason.find("sale-price pact growth") != std::string::npos);
    assert(should_upgrade_dynamic_shop(iberia_sale_engine_window, 12, 8, iberia_book_three, catalog));
    assert(should_upgrade_dynamic_shop(iberia_sale_engine_window, 10, 8, {}, catalog));
    assert(should_upgrade_dynamic_shop(iberia_sale_engine_window, 10, 0, iberia_book_three, catalog));
    iberia_sale_engine_window.full_field_offer_improvements["旅骨"] = 0;
    assert(should_upgrade_dynamic_shop(iberia_sale_engine_window, 10, 8, iberia_book_three, catalog));

    leave_first_shop.owned["烈夏"] = { 2, false, true };
    assert(!should_upgrade_dynamic_shop(leave_first_shop, 5, 3, { { "烈夏", 2, 0 } }, catalog));
    auto offered_pair = dynamic_decision;
    offered_pair.shop_level = 1;
    offered_pair.deployed_population = 2;
    offered_pair.early_board_scores = { { "烈夏", 700 }, { "拉普兰德", 700 } };
    offered_pair.owned["拉普兰德"] = { 2, false, true };
    const auto paired = choose_preparation(offered_pair, 4, { { "烈夏", 2, 0 }, { "拉普兰德", 2, 1 } }, catalog);
    assert(paired.action == PreparationAction::Buy && paired.name == "拉普兰德");
    {
        auto leaking_opening = offered_pair;
        leaking_opening.primary_pact = "莱塔尼亚";
        leaking_opening.selected_strategy_id = "band_fang";
        leaking_opening.round = 2;
        leaking_opening.current_life = 23;
        leaking_opening.last_round_life_loss = 1;
        leaking_opening.bench_occupied = 1;
        leaking_opening.owned = {
            { "卡达", { 1, false, true } }, { "地灵", { 1, false, true } }, { "拜松", { 1, false, false } },
        };
        leaking_opening.early_board_scores = { { "地灵", 600 }, { "深靛", 600 } };
        const std::vector<ShopOffer> after_buying_bison { { "地灵", 2, 1 }, { "深靛", 2, 0 } };
        assert(choose_preparation(leaking_opening, 3, after_buying_bison, catalog).name == "深靛");
        leaking_opening.last_round_life_loss = 0;
        assert(choose_preparation(leaking_opening, 3, after_buying_bison, catalog).name == "地灵");
        leaking_opening.last_round_life_loss = 1;
        leaking_opening.owned["地灵"].copies = 2;
        assert(choose_preparation(leaking_opening, 3, after_buying_bison, catalog).name == "地灵");
    }
    {
        using asst::battle::Role;
        using asst::battle::SubRole;
        assert(can_attack_air_with_basic_attack(Role::Warrior, SubRole::Warrior_Lord));
        assert(can_attack_air_with_basic_attack(Role::Sniper, SubRole::Sniper_FastShot));
        assert(can_attack_air_with_basic_attack(Role::Caster, SubRole::Caster_CoreCaster));
        assert(!can_attack_air_with_basic_attack(Role::Sniper, SubRole::Sniper_Bombarder));
        assert(!can_attack_air_with_basic_attack(Role::Caster, SubRole::Caster_Phalanx));
        assert(!can_attack_air_with_basic_attack(Role::Medic, SubRole::Unknown));

        auto airborne_gap = offered_pair;
        airborne_gap.round = 2;
        airborne_gap.owned = { { "拜松", { 1, false, true } }, { "摆渡人", { 1, false, true } } };
        airborne_gap.early_board_scores = {
            { "拜松", early_recruit_score(PlacementRole::Frontline, 2, 0, 0, false, false) },
            { "野鬃", early_recruit_score(PlacementRole::Frontline, 2, 0, 0, false, false) },
            { "霜叶", early_recruit_score(PlacementRole::Frontline, 2, 0, 0, true, false) },
        };
        const std::vector<ShopOffer> ground_heavy_opening { { "拜松", 2, 0 }, { "野鬃", 2, 1 }, { "霜叶", 2, 2 } };
        const auto anti_air = choose_preparation(airborne_gap, 5, ground_heavy_opening, catalog);
        assert(anti_air.action == PreparationAction::Buy && anti_air.name == "霜叶");
        airborne_gap.owned["霜叶"] = { 1, false, false };
        airborne_gap.early_board_scores["霜叶"] = early_recruit_score(PlacementRole::Frontline, 2, 0, 0, true, true);
        const auto after_anti_air = choose_preparation(airborne_gap, 3, ground_heavy_opening, catalog);
        assert(after_anti_air.action == PreparationAction::Buy && after_anti_air.name == "拜松");
    }
    auto missing_ranged = offered_pair;
    missing_ranged.primary_pact = "阿戈尔";
    missing_ranged.primary_locked_after_activation = false;
    missing_ranged.deployed_population = 6;
    missing_ranged.early_board_scores = { { "卡达", 1600 }, { "野鬃", 500 } };
    const auto ranged_repair = choose_preparation(missing_ranged, 4, { { "野鬃", 2, 0 }, { "卡达", 2, 1 } }, catalog);
    assert(ranged_repair.action == PreparationAction::Buy && ranged_repair.name == "卡达");
    auto vacant_opening = missing_ranged;
    vacant_opening.primary_pact = "莱塔尼亚";
    vacant_opening.dynamic_primary_pact = false;
    vacant_opening.round = 5;
    vacant_opening.bench_occupied = 0;
    vacant_opening.selected_strategy_id = "band_amiya";
    vacant_opening.owned = { { "卡达", { 1, false, true } },
                             { "宴", { 1, false, true } },
                             { "折光", { 1, false, true } },
                             { "拉普兰德", { 1, false, true } },
                             { "灰喉", { 1, true, true } },
                             { "矩", { 1, false, true } } };
    vacant_opening.early_board_scores = { { "夏栎", 250 }, { "摆渡人", 600 }, { "拉普兰德", 500 } };
    const std::vector<ShopOffer> surplus_recruit_shop { { "夏栎", 2, 3 },
                                                        { "摆渡人", 2, 1 },
                                                        { "拉普兰德", 2, 0 },
                                                        { "紧急调度券", 2, 4 },
                                                        { "宴", 3, 2 } };
    const auto spend_surplus = [&] {
        return choose_preparation(vacant_opening, 2, surplus_recruit_shop, catalog);
    };
    const auto bridge = spend_surplus();
    assert(bridge.action == PreparationAction::Buy && bridge.name == "摆渡人" && bridge.price == 2);
    vacant_opening.allow_refresh = true;
    vacant_opening.free_refreshes = 1;
    const auto refresh_before_bridge = spend_surplus();
    assert(refresh_before_bridge.action == PreparationAction::Refresh && refresh_before_bridge.free_refresh);
    vacant_opening.allow_refresh = false;
    vacant_opening.free_refreshes = 0;
    vacant_opening.bench_occupied = 2;
    assert(spend_surplus().action == PreparationAction::Review);
    vacant_opening.bench_occupied = 0;
    vacant_opening.deployed_population = 8;
    assert(spend_surplus().action == PreparationAction::Review);
    vacant_opening.deployed_population = 6;
    vacant_opening.selected_strategy_id = "band_cannot";
    assert(spend_surplus().action == PreparationAction::Review);
    // N12 m04 R4: the two remaining bench cards were a same-name healer pair.
    auto healer_pair_vacancy = vacant_opening;
    healer_pair_vacancy.primary_pact = "卡西米尔";
    healer_pair_vacancy.dynamic_primary_pact = true;
    healer_pair_vacancy.enabled_core_pacts = { "卡西米尔", "萨尔贡" };
    healer_pair_vacancy.early_board_ready = true;
    healer_pair_vacancy.early_frontline_count = 3;
    healer_pair_vacancy.selected_strategy_id = "band_fang";
    healer_pair_vacancy.round = 4;
    healer_pair_vacancy.shop_level = 2;
    healer_pair_vacancy.bench_occupied = 2;
    healer_pair_vacancy.owned = { { "摆渡人", { 1, false, true } },   { "灰喉", { 2, false, true } },
                                  { "艾丝黛尔", { 1, false, true } }, { "褐果", { 2, false, false } },
                                  { "野鬃", { 1, true, true } },      { "锡人", { 1, false, true } } };
    healer_pair_vacancy.verified_field_copies = {
        { "摆渡人", 1 }, { "灰喉", 2 }, { "艾丝黛尔", 1 }, { "野鬃", 1 }, { "锡人", 1 },
    };
    healer_pair_vacancy.early_board_scores = { { "角峰", 500 } };
    const std::vector<ShopOffer> matterhorn_quote { { "角峰", 2, 2 } };
    const auto fill_after_healer = [&] {
        return choose_preparation(healer_pair_vacancy, 2, matterhorn_quote, catalog);
    };
    assert(fill_after_healer().name == "角峰");
    healer_pair_vacancy.verified_field_copies.clear();
    assert(fill_after_healer().action == PreparationAction::Review);

    // The regulation 5 R3 offer was 卡达 at 2 with 2 funds, vacant
    // positions and no faction yet. The already fielded copy can form a pair.
    PreparationPolicy early_surplus_pair;
    early_surplus_pair.dynamic_decision_mode = true;
    early_surplus_pair.dynamic_primary_pact = true;
    early_surplus_pair.primary_pact = "auto";
    early_surplus_pair.enabled_core_pacts = { "乌萨斯" };
    early_surplus_pair.disabled_pacts = { "莱塔尼亚" };
    early_surplus_pair.selected_strategy_id = "band_weakness";
    early_surplus_pair.round = 3;
    early_surplus_pair.shop_level = 1;
    early_surplus_pair.deployed_population = 4;
    early_surplus_pair.bench_occupied = 2;
    early_surplus_pair.allow_refresh = false;
    early_surplus_pair.owned = { { "陨星", { 2, false, true } }, { "卡达", { 1, false, true } },
                                 { "拜松", { 2, false, true } }, { "灰喉", { 1, false, false } } };
    early_surplus_pair.early_board_scores = { { "卡达", 600 }, { "夏栎", 250 } };
    const auto pair_card = ShopOffer { "卡达", 2, 1 };
    const auto pair_choice = choose_preparation(early_surplus_pair, 2, { pair_card }, catalog);
    assert(pair_choice.action == PreparationAction::Buy && pair_choice.name == "卡达");
    const auto distinct_opening = choose_preparation(
        early_surplus_pair, 2, { pair_card, { "夏栎", 2, 3 } }, catalog);
    assert(distinct_opening.action == PreparationAction::Buy && distinct_opening.name == "夏栎");
    early_surplus_pair.bench_occupied = 4;
    assert(choose_preparation(early_surplus_pair, 2, { pair_card }, catalog).action == PreparationAction::Review);
    early_surplus_pair.bench_occupied = 2;
    early_surplus_pair.selected_strategy_id = "band_cannot";
    assert(choose_preparation(early_surplus_pair, 2, { pair_card }, catalog).action == PreparationAction::Review);
    missing_ranged.owned["野鬃"] = { 2, false, true };
    const auto off_faction_promotion = choose_preparation(missing_ranged, 2, { { "野鬃", 2, 0 } }, catalog);
    assert(off_faction_promotion.action == PreparationAction::Buy && off_faction_promotion.name == "野鬃");
    auto confirmed_line = missing_ranged;
    confirmed_line.primary_locked_after_activation = true;
    confirmed_line.dynamic_primary_pact = false;
    assert(choose_preparation(confirmed_line, 4, { { "卡达", 2, 0 } }, catalog).action != PreparationAction::Buy);
    assert(choose_preparation(confirmed_line, 2, { { "野鬃", 2, 0 } }, catalog).action != PreparationAction::Buy);
    confirmed_line.support_pacts = { "助力" };
    confirmed_line.owned["安哲拉"] = { 1, false, true };
    confirmed_line.owned.erase("野鬃");
    assert(belongs_to_planned_lineup("野鬃", confirmed_line, catalog));
    assert(choose_preparation(confirmed_line, 2, { { "野鬃", 2, 0 } }, catalog).name == "野鬃");
    confirmed_line.disabled_pacts = { "助力" };
    assert(!belongs_to_planned_lineup("野鬃", confirmed_line, catalog));
    auto full_missing_healer = missing_ranged;
    full_missing_healer.deployed_population = 8;
    full_missing_healer.early_board_scores = { { "褐果", 900 }, { "野鬃", 500 } };
    const auto healer_repair =
        choose_preparation(full_missing_healer, 4, { { "野鬃", 2, 0 }, { "褐果", 3, 1 } }, catalog);
    assert(healer_repair.action == PreparationAction::Buy && healer_repair.name == "褐果");
    const auto full_field_pair = choose_preparation(full_missing_healer, 2, { { "野鬃", 2, 0 } }, catalog);
    assert(full_field_pair.action == PreparationAction::Buy && full_field_pair.name == "野鬃");
    {
        // N12 m06 R6 could fund both 泡泡 and the last 雪猎 copy.
        auto sargon = full_missing_healer;
        sargon.primary_pact = "萨尔贡";
        sargon.round = 6;
        sargon.shop_level = 3;
        sargon.bench_occupied = 2;
        sargon.owned = { { "雪猎", { 2, false, true } },
                         { "艾丝黛尔", { 1, false, true } },
                         { "莎草", { 1, false, true } },
                         { "至简", { 1, false, false } } };
        sargon.early_board_scores = { { "雪猎", 600 }, { "泡泡", 500 }, { "真理", 600 } };
        sargon.full_field_offer_improvements = { { "泡泡", 6420 }, { "雪猎", 280 }, { "真理", 520 } };
        const std::vector<ShopOffer> visible { { "泡泡", 3, 1 }, { "雪猎", 3, 2 }, { "真理", 1, 3 } };
        const auto stacker_first = choose_preparation(sargon, 6, visible, catalog);
        assert(stacker_first.action == PreparationAction::Buy && stacker_first.name == "泡泡");
        assert(choose_preparation(sargon, 5, visible, catalog).name == "雪猎");
        sargon.bench_occupied = 9;
        assert(choose_preparation(sargon, 6, visible, catalog).name == "雪猎");
        sargon.bench_occupied = 2;
        sargon.full_field_offer_improvements["泡泡"] = 0;
        assert(choose_preparation(sargon, 6, visible, catalog).name == "雪猎");
        sargon.full_field_offer_improvements["泡泡"] = 6420;
        sargon.owned["泡泡"] = { 1, false, false };
        ++sargon.bench_occupied;
        assert(choose_preparation(sargon, 3, { visible[1], visible[2] }, catalog).name == "雪猎");
    }
    auto full_field_no_pair = full_missing_healer;
    full_field_no_pair.owned["野鬃"].copies = 1;
    assert(choose_preparation(full_field_no_pair, 2, { { "野鬃", 2, 0 } }, catalog).action != PreparationAction::Buy);
    full_field_no_pair.owned["星极"] = { 1, false, false };
    assert(choose_preparation(full_field_no_pair, 2, { { "星极", 2, 0 } }, catalog).name == "星极");
    full_field_no_pair.bench_occupied = 10;
    assert(
        choose_preparation(full_field_no_pair, 2, { { "星极", 2, 0 } }, catalog).action == PreparationAction::Review);
    full_missing_healer.early_board_scores["褐果"] = 250;
    assert(choose_preparation(full_missing_healer, 4, { { "褐果", 3, 1 } }, catalog).action != PreparationAction::Buy);
    full_missing_healer.early_board_scores["褐果"] = 900;
    full_missing_healer.owned["褐果"] = { 1, false, false };
    assert(choose_preparation(full_missing_healer, 4, { { "褐果", 3, 1 } }, catalog).action != PreparationAction::Buy);
    // Regulation 6 round 7: the full-field fit found Iberia's first
    // healer, but the former score granted the healing benefit only to off-pact cards.
    PreparationPolicy iberia_healing_gap;
    iberia_healing_gap.primary_pact = "伊比利亚";
    iberia_healing_gap.dynamic_decision_mode = true;
    iberia_healing_gap.primary_locked_after_activation = true;
    iberia_healing_gap.growth_primary_active_verified = true;
    iberia_healing_gap.allow_refresh = true;
    iberia_healing_gap.round = 7;
    iberia_healing_gap.shop_level = 3;
    iberia_healing_gap.deployed_population = 8;
    iberia_healing_gap.bench_occupied = 5;
    iberia_healing_gap.growth_scenario_horizon_round = 14;
    iberia_healing_gap.observed_pact_layers = { { "伊比利亚", 4 } };
    iberia_healing_gap.support_pacts = { "精准" };
    for (const auto& name : { "伊桑", "夏栎", "摆渡人", "海沫", "深靛", "灰喉", "蓝毒", "野鬃" }) {
        iberia_healing_gap.owned[name] = { 1, false, true };
    }
    for (const auto& name : { "地灵", "旅骨", "空弦" }) {
        iberia_healing_gap.owned[name] = { 1, false, false };
    }
    iberia_healing_gap.owned["深靛"].copies = 2;
    iberia_healing_gap.owned["蓝毒"].copies = 2;
    const std::vector<ShopOffer> r7_healer_offers { { "瑰盐", 3, 0 },
                                                    { "空弦", 3, 1 },
                                                    { "吉星", 3, 2 },
                                                    { "宴", 3, 3 } };
    iberia_healing_gap.full_field_offer_improvements = { { "瑰盐", 4820 },
                                                         { "空弦", 5840 },
                                                         { "吉星", 240 },
                                                         { "宴", 120 } };
    assert(choose_preparation(iberia_healing_gap, 3, r7_healer_offers, catalog).name == "空弦");
    iberia_healing_gap.first_healer_replacement_offers = { "瑰盐" };
    const auto recruit_primary_healer = choose_preparation(iberia_healing_gap, 3, r7_healer_offers, catalog);
    assert(recruit_primary_healer.action == PreparationAction::Buy && recruit_primary_healer.name == "瑰盐");
    assert(recruit_primary_healer.reason.find("first healer") != std::string::npos);
    assert(choose_preparation(iberia_healing_gap, 2, r7_healer_offers, catalog).action != PreparationAction::Buy);
    iberia_healing_gap.full_field_offer_improvements["瑰盐"] = 0;
    assert(choose_preparation(iberia_healing_gap, 3, r7_healer_offers, catalog).name == "空弦");

    // D4 R10 live wallet and offer sheet after eight refreshes. The
    // existing full-field fit said both healers could improve the lineup.
    PreparationPolicy siracusa_healing_gap;
    siracusa_healing_gap.primary_pact = "叙拉古";
    siracusa_healing_gap.dynamic_decision_mode = true;
    siracusa_healing_gap.primary_locked_after_activation = true;
    siracusa_healing_gap.allow_refresh = true;
    siracusa_healing_gap.round = 10;
    siracusa_healing_gap.shop_level = 5;
    siracusa_healing_gap.deployed_population = 8;
    siracusa_healing_gap.bench_occupied = 3;
    for (const auto& name : { "伺夜", "奥斯塔", "忍冬", "折桠", "拉普兰德", "斥罪", "空弦", "黑键" }) {
        siracusa_healing_gap.owned[name] = { 1, false, true };
    }
    const std::vector<ShopOffer> r10_healer_shop {
        { "哈洛德", 3, 0 }, { "星源", 3, 1 }, { "淬羽赫默", 3, 2 }, { "褐果", 2, 3 }, { "塞雷娅", 4, 4 }
    };
    siracusa_healing_gap.full_field_offer_improvements = {
        { "哈洛德", 1260 }, { "褐果", 1140 }, { "星源", 0 }, { "淬羽赫默", 0 }, { "塞雷娅", 0 }
    };
    assert(choose_preparation(siracusa_healing_gap, 3, r10_healer_shop, catalog).action == PreparationAction::Refresh);
    siracusa_healing_gap.first_healer_replacement_offers = { "哈洛德", "褐果" };
    const auto buy_healer_instead_of_refresh = choose_preparation(siracusa_healing_gap, 3, r10_healer_shop, catalog);
    assert(buy_healer_instead_of_refresh.action == PreparationAction::Buy && buy_healer_instead_of_refresh.name == "哈洛德");
    assert(choose_preparation(siracusa_healing_gap, 2, r10_healer_shop, catalog).name == "褐果");
    {
        auto unformed = siracusa_healing_gap;
        unformed.primary_locked_after_activation = false;
        unformed.round = 6;
        unformed.early_board_scores = { { "哈洛德", 250 } };
        const std::vector<ShopOffer> visible_healer { { "哈洛德", 3, 0 } };
        const auto direct = choose_preparation(unformed, 3, visible_healer, catalog);
        assert(direct.action == PreparationAction::Buy && direct.name == "哈洛德");
        assert(direct.reason.find("first healer") != std::string::npos);
        const auto funding = choose_funding_purchase(unformed, 2, visible_healer, catalog);
        assert(funding && funding->deficit == 1 && funding->offer.name == "哈洛德");
        unformed.early_board_scores.clear();
        assert(choose_preparation(unformed, 3, visible_healer, catalog).name == "哈洛德");
        unformed.full_field_offer_improvements["哈洛德"] = 0;
        assert(!choose_funding_purchase(unformed, 2, visible_healer, catalog));
        assert(choose_preparation(unformed, 3, visible_healer, catalog).action != PreparationAction::Buy);
    }
    siracusa_healing_gap.owned["褐果"] = { 1, false, false };
    assert(choose_preparation(siracusa_healing_gap, 2, r10_healer_shop, catalog).action != PreparationAction::Buy);
    siracusa_healing_gap.owned.erase("褐果");
    siracusa_healing_gap.full_field_offer_improvements["哈洛德"] = 0;
    assert(choose_preparation(siracusa_healing_gap, 3, r10_healer_shop, catalog).name == "褐果");
    siracusa_healing_gap.bench_occupied = 10;
    assert(choose_preparation(siracusa_healing_gap, 3, r10_healer_shop, catalog).action == PreparationAction::Review);
    siracusa_healing_gap.owned["深巡"] = { 1, false, false };
    const auto healer_capacity_trade =
        choose_bench_capacity_trade(siracusa_healing_gap, 3, r10_healer_shop, { { "斥罪", 1 } }, {});
    assert(healer_capacity_trade && healer_capacity_trade->purchase.name == "褐果" &&
           healer_capacity_trade->spare_initial == "深巡");
    {
        ReplacementMember outgoing { "维伊", PlacementRole::Ranged, {}, 120, 700, 290, true };
        outgoing.grid_cell = BoardCell { 5, 2 };
        outgoing.route_membership_registered = true;
        outgoing.boss_basic_output_known = true;
        outgoing.boss_basic_attack_weight = 220;
        outgoing.boss_basic_range = { { 1, 0 } };
        ReplacementMember incoming { "远牙", PlacementRole::Ranged, {}, 120 };
        incoming.boss_basic_output_known = true;
        incoming.boss_basic_attack_weight = 390;
        incoming.boss_basic_range = { { 2, 0 } };
        const std::vector<BoardCell> boss_opening { { 7, 2 } };
        const std::vector<BoardCell> boss_route { { 3, 2 } };
        const ReplacementBossTargets stationary { boss_opening, {} };
        const ReplacementBossTargets moving { boss_opening, boss_route };
        outgoing.facing = 'W';
        const auto moving_attack = replacement_boss_attack(incoming, *outgoing.grid_cell, moving, outgoing.facing);
        assert(moving_attack.weight == 195 && moving_attack.facing == 'W');
        assert(!choose_replacement("乌萨斯", { outgoing }, { incoming }).found);
        const auto boss_exchange =
            choose_replacement("乌萨斯", { outgoing }, { incoming }, {}, {}, {}, {}, {}, stationary);
        assert(boss_exchange.found && boss_exchange.boss_attack_weight_gain == 390);
        assert(boss_exchange.boss_attack_facing == 'E');
        const auto mirrored_target =
            choose_replacement("乌萨斯", { outgoing }, { incoming }, {}, {}, {}, {}, {}, { boss_route, {} });
        assert(mirrored_target.boss_attack_facing == 'W');
        const std::vector<BoardCell> on_receiver { *outgoing.grid_cell };
        const auto all_facings = replacement_boss_attack(incoming, *outgoing.grid_cell, { on_receiver, {} }, 'W');
        assert(all_facings.weight == 390 && all_facings.facing == '\0');
        auto six_member_outgoing = outgoing;
        six_member_outgoing.pacts = { "乌萨斯" };
        std::vector<ReplacementMember> six_member_field { six_member_outgoing };
        for (const auto& member : { "烈夏", "折桠", "乌啾", "凛冬", "赫拉格" }) {
            six_member_field.push_back({ member, PlacementRole::Ranged, { "乌萨斯" } });
        }
        assert(!choose_replacement("乌萨斯", six_member_field, { incoming }, {}, {}, {}, {}, {}, stationary).found);
        outgoing.boss_basic_output_known = false;
        assert(!choose_replacement("乌萨斯", { outgoing }, { incoming }, {}, {}, {}, {}, {}, stationary).found);

        // N12 m03 R14: a generic lineup gain paid for an estimated loss
        // of 342 at the receiver when Ethan replaced Archetto.
        auto archetto = outgoing;
        archetto.name = "空弦";
        archetto.boss_basic_output_known = true;
        archetto.boss_basic_attack_weight = 513;
        archetto.boss_basic_range = { { 2, 0 } };
        auto ethan = incoming;
        ethan.name = "伊桑";
        ethan.boss_basic_attack_weight = 171;
        const auto generic_gain = [](const std::vector<ReplacementMember>& lineup) {
            return lineup.front().name == "伊桑" ? 800 : 0;
        };
        assert(choose_replacement("乌萨斯", { archetto }, { ethan }, {}, generic_gain).found);
        assert(!choose_replacement("乌萨斯", { archetto }, { ethan }, {}, generic_gain, {}, {}, {}, stationary).found);
        ethan.strategy_core = true;
        const auto restore =
            choose_replacement("乌萨斯", { archetto }, { ethan }, {}, generic_gain, {}, {}, {}, stationary);
        assert(restore.restores_strategy_core && restore.boss_attack_weight_gain == -342);

        ReplacementMember sole_boss_healer { "褐果", PlacementRole::Healer, { "萨尔贡" } };
        sole_boss_healer.grid_cell = BoardCell { 4, 4 };
        sole_boss_healer.route_membership_registered = true;
        sole_boss_healer.boss_basic_output_known = true;
        ReplacementMember nonattacking_pallas { "帕拉斯", PlacementRole::Frontline, {} };
        nonattacking_pallas.boss_basic_output_known = true;
        nonattacking_pallas.boss_basic_attack_weight = 600;
        nonattacking_pallas.boss_basic_range = { { 1, 0 } };
        const auto favour_pallas = [](const std::vector<ReplacementMember>& lineup) {
            return lineup.front().name == "帕拉斯" ? 1000 : 0;
        };
        assert(!choose_replacement(
                    "莱塔尼亚",
                    { sole_boss_healer },
                    { nonattacking_pallas },
                    {},
                    favour_pallas,
                    {},
                    {},
                    {},
                    stationary)
                    .found);

        auto boss_shop_policy = siracusa_healing_gap;
        boss_shop_policy.round = 14;
        boss_shop_policy.boss_preparation = true;
        boss_shop_policy.shop_level = 6;
        boss_shop_policy.full_field_offer_improvements = { { "远牙", boss_exchange.improvement } };
        boss_shop_policy.first_healer_replacement_offers.clear();
        boss_shop_policy.boss_damage_replacement_offers = { "远牙" };
        const std::vector<ShopOffer> boss_shop { { "远牙", 3, 0 } };
        const auto damage_trade = choose_bench_capacity_trade(boss_shop_policy, 3, boss_shop, { { "斥罪", 1 } }, {});
        assert(damage_trade && damage_trade->purchase.name == "远牙");
        boss_shop_policy.bench_occupied = 9;
        assert(choose_preparation(boss_shop_policy, 3, boss_shop, catalog).name == "远牙");
        boss_shop_policy.boss_preparation = false;
        assert(choose_preparation(boss_shop_policy, 3, boss_shop, catalog).action != PreparationAction::Buy);
    }
    {
        // D5 Boss preparation had five coins and a visible 3-coin third copy
        // on a blocked purchase slot. Only a positive verified attack gain
        // makes the off-route promotion a reason to free a bench slot.
        ReplacementMember gravel { "砾", PlacementRole::Frontline, { "卡西米尔", "不屈" } };
        gravel.grid_cell = BoardCell { 8, 1 };
        gravel.route_membership_registered = true;
        gravel.boss_basic_output_known = true;
        const auto initial = season_combat_stats("砾", false);
        const auto elite = season_combat_stats("砾", true);
        assert(initial && elite);
        gravel.boss_basic_attack_weight = season_basic_attack_weight(*initial, "band_amedic", false);
        gravel.boss_basic_range.assign(initial->basic_range.begin(), initial->basic_range.end());
        auto promoted = gravel;
        promoted.boss_basic_attack_weight = season_basic_attack_weight(*elite, "band_amedic", true);
        promoted.boss_basic_range.assign(elite->basic_range.begin(), elite->basic_range.end());
        const std::vector<BoardCell> adjacent_boss { { 9, 1 } };
        const std::vector<BoardCell> remote_boss { { 10, 3 } };
        const int gain = replacement_boss_promotion_attack_gain(gravel, promoted, { adjacent_boss, {} });
        assert(gain > 0);
        assert(replacement_boss_promotion_attack_gain(gravel, promoted, { remote_boss, {} }) == 0);
        gravel.route_membership_registered = false;
        assert(replacement_boss_promotion_attack_gain(gravel, promoted, { adjacent_boss, {} }) == 0);

        auto policy = siracusa_healing_gap;
        policy.round = 14;
        policy.shop_level = 5;
        policy.boss_preparation = true;
        policy.owned["砾"] = { 2, false, true };
        policy.boss_promotion_attack_gains["砾"] = gain;
        policy.full_field_offer_improvements["砾"] = 0;
        const std::vector<ShopOffer> boss_shop { { "砾", 3, 3 }, { "铸铁", 3, 4 } };
        const std::map<std::string, int> placed { { "砾", 1 } };
        const auto promotion_trade = choose_bench_capacity_trade(policy, 5, boss_shop, placed, {});
        assert(promotion_trade && promotion_trade->purchase.name == "砾" && promotion_trade->spare_initial == "深巡");
        assert(!choose_bench_capacity_trade(policy, 5, boss_shop, placed, { "深巡" }));
        assert(!choose_bench_capacity_trade(policy, 2, boss_shop, placed, {}));
        policy.bench_occupied = 9;
        const auto purchase = choose_preparation(policy, 5, boss_shop, catalog);
        assert(purchase.action == PreparationAction::Buy && purchase.name == "砾");
        policy.owned["砾"].copies = 1;
        assert(choose_preparation(policy, 5, boss_shop, catalog).action != PreparationAction::Buy);
        policy.owned["砾"].copies = 2;
        policy.boss_preparation = false;
        assert(choose_preparation(policy, 5, boss_shop, catalog).action != PreparationAction::Buy);
    }
    {
        // N12 m06 R14. Only the eastern copy's receiver gives Fartooth
        // immediate range into the registered stationary boss footprint.
        const auto terrain = terrain_layout_model("m06", true);
        assert(terrain);
        const auto cells = estimate_stationary_boss_edge_footprint(terrain->buildable, { 10, 3 }, true);
        const ReplacementBossTargets target { cells, {}, true };
        const auto set_attack = [](ReplacementMember& unit, bool elite) {
            const auto stats = season_combat_stats(unit.name, elite);
            assert(stats);
            unit.boss_basic_output_known = true;
            unit.boss_basic_range.assign(stats->basic_range.begin(), stats->basic_range.end());
            unit.boss_basic_attack_weight = season_basic_attack_weight(*stats, {}, elite);
        };
        ReplacementMember west { "野鬃",
                                 PlacementRole::Frontline,
                                 { "卡西米尔", "突袭" },
                                 590,
                                 549,
                                 438,
                                 replacement_outgoing_identity_trackable(double_elite, 2) };
        west.reliable_blocker = false;
        west.route_membership_registered = true;
        west.grid_cell = { 4, 4 };
        west.facing = 'E';
        set_attack(west, true);
        auto east = west;
        east.x = 633;
        east.grid_cell = { 5, 4 };
        ReplacementMember fartooth { "远牙", PlacementRole::Ranged, { "卡西米尔" }, 480 };
        set_attack(fartooth, false);
        assert(replacement_boss_attack(fartooth, *west.grid_cell, target, 'E').weight == 0);
        const auto exchange = choose_replacement("卡西米尔", { west, east }, { fartooth }, {}, {}, {}, {}, {}, target);
        assert(exchange.found && exchange.outgoing == "野鬃" && exchange.x == east.x);
        assert(exchange.boss_attack_weight_gain > 0 && exchange.boss_attack_facing == 'E');
        const auto receiver = replacement_growth_geometry({ west, east }, exchange);
        assert(receiver && receiver->receiver.col == 5 && receiver->neighbors.front().col == 4);

        auto policy = siracusa_healing_gap;
        policy.primary_pact = "卡西米尔";
        policy.round = 14;
        policy.shop_level = 6;
        policy.boss_preparation = true;
        policy.bench_occupied = 8;
        policy.owned["远牙"] = { 1, false, false };
        policy.promotion_copies["远牙"] = 3;
        policy.full_field_offer_improvements["远牙"] = exchange.improvement;
        const std::vector<ShopOffer> one_offer { { "远牙", 3, 0 } };
        const std::vector<ShopOffer> pair_offers { { "远牙", 3, 0 }, { "远牙", 3, 1 } };
        assert(choose_preparation(policy, 6, one_offer, catalog).action != PreparationAction::Buy);
        assert(choose_preparation(policy, 5, pair_offers, catalog).action != PreparationAction::Buy);
        assert(choose_preparation(policy, 6, pair_offers, catalog).name == "远牙");
        policy.bench_occupied = 9;
        assert(choose_preparation(policy, 6, pair_offers, catalog).action != PreparationAction::Buy);
        policy.owned["远牙"].copies = 2;
        assert(choose_preparation(policy, 3, one_offer, catalog).name == "远牙");
    }
    assert(!choose_bench_capacity_trade(siracusa_healing_gap, 3, r10_healer_shop, { { "斥罪", 1 } }, { "深巡" }));
    PreparationPolicy helper_line;
    PreparationPolicy awaiting_faction_deployment;
    awaiting_faction_deployment.primary_pact = "炎";
    awaiting_faction_deployment.basic_mode = true;
    awaiting_faction_deployment.dynamic_decision_mode = true;
    awaiting_faction_deployment.early_board_ready = true;
    awaiting_faction_deployment.round = 11;
    awaiting_faction_deployment.shop_level = 5;
    awaiting_faction_deployment.deployed_population = 8;
    awaiting_faction_deployment.bench_occupied = 6;
    awaiting_faction_deployment.owned = { { "拜松", { 1, false, true } },
                                          { "仇白", { 1, false, true } },
                                          { "余", { 1, false, false } } };
    awaiting_faction_deployment.full_field_offer_improvements["望"] = 2000;
    const auto upgrade_while_member_benched =
        choose_preparation(awaiting_faction_deployment, 11, { { "望", 5, 0 } }, catalog);
    assert(upgrade_while_member_benched.action == PreparationAction::Buy && upgrade_while_member_benched.name == "望");
    const auto refresh_while_member_benched = choose_preparation(awaiting_faction_deployment, 11, {}, catalog);
    assert(refresh_while_member_benched.action == PreparationAction::Refresh);
    helper_line.primary_pact = "谢拉格";
    helper_line.owned = { { "角峰", { 1, false, true } }, { "初雪", { 1, false, true } } };
    assert(primary_growth_support_value("空弦", helper_line, catalog) == 0);
    assert(primary_growth_support_value("魔王", helper_line, catalog) > 0);
    const auto harmony_start = choose_preparation(helper_line, 4, { { "魔王", 4, 0 } }, catalog);
    assert(harmony_start.action == PreparationAction::Buy && harmony_start.name == "魔王");
    helper_line.disabled_pacts = { "调和" };
    assert(primary_growth_support_value("魔王", helper_line, catalog) == 0);
    helper_line.disabled_pacts.clear();
    helper_line.owned["耶拉"] = { 1, false, true };
    assert(primary_growth_support_value("空弦", helper_line, catalog) > 0);
    const auto external_growth = choose_preparation(helper_line, 3, { { "空弦", 3, 0 } }, catalog);
    assert(external_growth.action == PreparationAction::Buy && external_growth.name == "空弦");
    helper_line.disabled_pacts = { "谢拉格" };
    assert(primary_growth_support_value("空弦", helper_line, catalog) == 0);
    helper_line.disabled_pacts.clear();
    helper_line.owned["雪猎"] = { 1, false, true };
    helper_line.owned["空弦"] = { 1, false, true };
    assert(primary_growth_support_value("夏栎", helper_line, catalog) == 0);
    std::vector<RosterUnit> helper_roster;
    for (const auto& [name, owned] : helper_line.owned) {
        helper_roster.push_back({ name, owned.deployed, {}, owned.elite });
    }
    const auto helper_formation =
        evaluate_formation(helper_roster, catalog, pact_requirements(), enabled_formation_pacts({ "谢拉格" }, {}));
    assert(
        helper_formation.complete &&
        std::find(helper_formation.active_pacts.begin(), helper_formation.active_pacts.end(), "精准") !=
            helper_formation.active_pacts.end());
    for (const auto& pact : helper_formation.active_pacts) {
        helper_line.observed_pact_layers[pact] = 20;
    }
    helper_line.observed_pact_layers["谢拉格"] = 100;
    assert(primary_growth_support_value("夏栎", helper_line, catalog) > 0);
    assert(primary_growth_support_value("星源", helper_line, catalog) > 0);
    helper_line.observed_pact_layers["精准"] = 100;
    assert(primary_growth_support_value("星源", helper_line, catalog) == 0);
    helper_line.observed_pact_layers.erase("精准");
    assert(primary_growth_support_value("夏栎", helper_line, catalog) == 0);
    PreparationPolicy kazimierz_redeploy;
    kazimierz_redeploy.primary_pact = "卡西米尔";
    kazimierz_redeploy.owned = { { "砾", { 1, false, true } },
                                 { "瑕光", { 1, false, true } },
                                 { "野鬃", { 1, false, true } },
                                 { "焰尾", { 1, false, true } } };
    assert(primary_growth_support_value("远牙", kazimierz_redeploy, catalog) > 0);
    assert(!is_primary_growth_engine("远牙", "卡西米尔"));
    kazimierz_redeploy.boss_preparation = true;
    assert(primary_growth_support_value("远牙", kazimierz_redeploy, catalog) == 0);
    kazimierz_redeploy.boss_preparation = false;
    kazimierz_redeploy.owned.at("砾").deployed = false;
    kazimierz_redeploy.owned.at("瑕光").deployed = false;
    kazimierz_redeploy.owned["历阵锐枪芬"] = { 1, false, true };
    assert(primary_growth_support_value("远牙", kazimierz_redeploy, catalog) == 0);
    auto late_development = dynamic_policy;
    late_development.round = 9;
    late_development.shop_level = 4;
    const auto late_signal = choose_dynamic_primary_pact(late_development, { { "幽灵鲨", 2, 0 } }, catalog);
    assert(late_signal.valid);
    auto locked_dynamic = dynamic_policy;
    locked_dynamic.dynamic_primary_pact = true;
    locked_dynamic.primary_locked_after_activation = true;
    locked_dynamic.allow_refresh = false;
    const auto locked_preparation =
        choose_preparation(locked_dynamic, 4, { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } }, catalog);
    assert(locked_preparation.action == PreparationAction::Buy && locked_preparation.selected_pact == "阿戈尔");
    PreparationPolicy active_transition;
    active_transition.primary_pact = "萨尔贡";
    active_transition.dynamic_primary_pact = true;
    active_transition.primary_locked_after_activation = true;
    active_transition.enabled_core_pacts = { "萨尔贡", "维多利亚" };
    active_transition.shop_level = 5;
    active_transition.owned = { { "艾丝黛尔", { 1, false, true } },
                                { "泡泡", { 1, false, true } },
                                { "莎草", { 1, false, true } },
                                { "慕斯", { 1, false, false } },
                                { "涤火杰西卡", { 1, false, false } } };
    active_transition.observed_pact_layers = { { "萨尔贡", 6 } };
    const std::vector<ShopOffer> funded_transition { { "水灯心", 4, 0 }, { "烛煌", 4, 1 } };
    const auto active_pivot = choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 8);
    assert(active_pivot.valid && active_pivot.primary_pact == "维多利亚");
    assert(choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 2).primary_pact == "萨尔贡");

    // N12 m04 R8 opened at 24 life. Ursus kept 12 layers from 5 at
    // the previous preparation, while its combat HUD had reached 64.
    PreparationPolicy clean_ursus;
    clean_ursus.primary_pact = "乌萨斯";
    clean_ursus.primary_locked_after_activation = true;
    clean_ursus.selected_strategy_id = "band_fang";
    clean_ursus.enabled_core_pacts = { "乌萨斯", "伊比利亚", "卡西米尔", "维多利亚" };
    clean_ursus.round = 8;
    clean_ursus.shop_level = 3;
    clean_ursus.growth_scenario_horizon_round = 14;
    clean_ursus.deployed_population = 8;
    clean_ursus.bench_occupied = 6;
    clean_ursus.current_life = 24;
    clean_ursus.last_round_life_loss = 0;
    clean_ursus.observed_pact_layers = { { "乌萨斯", 12 }, { "伊比利亚", 14 }, { "精准", 4 } };
    clean_ursus.owned = { { "慕斯", { 1, false, false } }, { "折桠", { 1, true, true } },
                          { "旅骨", { 1, false, true } },  { "星源", { 1, false, true } },
                          { "杰克", { 1, false, false } }, { "流明", { 1, false, true } },
                          { "深靛", { 2, false, true } },  { "灰喉", { 1, false, true } },
                          { "烈夏", { 2, false, true } },  { "瑰盐", { 1, false, false } },
                          { "真理", { 2, false, true } } };
    const std::vector<ShopOffer> clean_ursus_quotes { { "历阵锐枪芬", 3, 0 },
                                                      { "蓝毒", 3, 1 },
                                                      { "锡人", 3, 2 },
                                                      { "野鬃", 2, 3 } };
    assert(choose_dynamic_primary_pact(clean_ursus, clean_ursus_quotes, catalog, 11).primary_pact == "伊比利亚");
    clean_ursus.primary_with_retained_clean_growth = "乌萨斯";
    const auto held_ursus = choose_dynamic_primary_pact(clean_ursus, clean_ursus_quotes, catalog, 11);
    assert(held_ursus.primary_pact == "乌萨斯" && held_ursus.ranking.front().pact == "伊比利亚");
    clean_ursus.last_round_life_loss = 6;
    assert(choose_dynamic_primary_pact(clean_ursus, clean_ursus_quotes, catalog, 11).primary_pact == "伊比利亚");
    clean_ursus.last_round_life_loss = 0;
    clean_ursus.primary_locked_after_activation = false;
    assert(choose_dynamic_primary_pact(clean_ursus, clean_ursus_quotes, catalog, 11).primary_pact == "伊比利亚");
    clean_ursus.primary_locked_after_activation = true;
    clean_ursus.disabled_pacts = { "乌萨斯" };
    assert(choose_dynamic_primary_pact(clean_ursus, clean_ursus_quotes, catalog, 11).primary_pact == "伊比利亚");

    // Live regulation 7, round 11. The funded Kazimierz package was entirely
    // off the field when Sargon already had three deployed members and 29 layers.
    auto late_sargon = active_transition;
    late_sargon.enabled_core_pacts = { "萨尔贡", "卡西米尔" };
    late_sargon.owned.erase("慕斯");
    late_sargon.owned.erase("涤火杰西卡");
    late_sargon.owned["历阵锐枪芬"] = { 1, false, false };
    late_sargon.observed_pact_layers["萨尔贡"] = 29;
    late_sargon.deployed_population = 8;
    late_sargon.bench_occupied = 4;
    late_sargon.growth_scenario_horizon_round = 14;
    const std::vector<ShopOffer> kazimierz_quotes { { "玛恩纳", 3, 0 }, { "砾", 3, 2 }, { "瑕光", 3, 3 } };
    late_sargon.round = 8;
    assert(choose_dynamic_primary_pact(late_sargon, kazimierz_quotes, catalog, 6).primary_pact == "卡西米尔");
    late_sargon.round = 10;
    assert(choose_dynamic_primary_pact(late_sargon, kazimierz_quotes, catalog, 6).primary_pact == "萨尔贡");
    late_sargon.round = 11;
    const auto retained_sargon = choose_dynamic_primary_pact(late_sargon, kazimierz_quotes, catalog, 6);
    assert(retained_sargon.primary_pact == "萨尔贡");
    assert(retained_sargon.ranking.front().pact == "卡西米尔");
    late_sargon.disabled_pacts = { "萨尔贡" };
    assert(choose_dynamic_primary_pact(late_sargon, kazimierz_quotes, catalog, 6).primary_pact == "卡西米尔");

    // N12 round 9: buying Ebenholz and Eyjafjalla did not activate
    // Leithanien, and the next shop scan switched straight back to Sargon.
    PreparationPolicy active_sargon;
    active_sargon.primary_pact = "萨尔贡";
    active_sargon.primary_locked_after_activation = true;
    active_sargon.enabled_core_pacts = { "萨尔贡", "莱塔尼亚", "伊比利亚" };
    active_sargon.round = 9;
    active_sargon.shop_level = 4;
    active_sargon.deployed_population = 8;
    active_sargon.bench_occupied = 7;
    active_sargon.growth_scenario_horizon_round = 14;
    active_sargon.observed_pact_layers = { { "萨尔贡", 8 }, { "莱塔尼亚", 0 } };
    active_sargon.owned = { { "伊桑", { 1, false, true } },  { "卡涅利安", { 1, false, true } },
                            { "吉星", { 1, false, true } },  { "地灵", { 2, false, true } },
                            { "复奏", { 1, false, false } }, { "摆渡人", { 1, false, false } },
                            { "杰克", { 1, false, false } }, { "森蚺", { 1, false, false } },
                            { "泡泡", { 2, false, true } },  { "瑰盐", { 1, false, true } },
                            { "至简", { 1, false, true } },  { "艾丝黛尔", { 1, true, true } },
                            { "铸铁", { 1, false, false } } };
    const std::vector<ShopOffer> leithanien_quotes = { { "赫德雷", 3, 0 },
                                                       { "艾雅法拉", 3, 1 },
                                                       { "承曦格雷伊", 3, 2 },
                                                       { "流明", 3, 3 },
                                                       { "黑键", 3, 4 } };
    const auto stable_sargon = choose_dynamic_primary_pact(active_sargon, leithanien_quotes, catalog, 8);
    assert(stable_sargon.ranking.front().pact == "莱塔尼亚");
    assert(stable_sargon.primary_pact == "萨尔贡");
    active_sargon.disabled_pacts = { "萨尔贡" };
    assert(choose_dynamic_primary_pact(active_sargon, leithanien_quotes, catalog, 8).primary_pact == "莱塔尼亚");

    // N12 R10: one new purchase could fill the Ursus bench roster, but
    // two field exchanges were still needed while Syracuse had six layers.
    auto developing_syracusa = late_sargon;
    developing_syracusa.primary_pact = "叙拉古";
    developing_syracusa.selected_strategy_id = "band_copy";
    developing_syracusa.enabled_core_pacts = { "叙拉古", "乌萨斯" };
    developing_syracusa.disabled_pacts.clear();
    developing_syracusa.round = 10;
    developing_syracusa.observed_pact_layers = { { "叙拉古", 6 } };
    developing_syracusa.owned = { { "复奏", { 1, false, true } },
                                  { "忍冬", { 1, false, true } },
                                  { "拉普兰德", { 1, false, true } },
                                  { "折桠", { 1, false, true } },
                                  { "真理", { 1, false, false } } };
    const std::vector<ShopOffer> tempting_ursus { { "维伊", 3, 3 }, { "冻河", 4, 2 } };
    const auto midgame_retention = choose_dynamic_primary_pact(developing_syracusa, tempting_ursus, catalog, 12);
    assert(midgame_retention.ranking.front().pact == "乌萨斯");
    assert(midgame_retention.ranking.front().funded_growth_package_cost == 3);
    assert(midgame_retention.primary_pact == "叙拉古");
    developing_syracusa.round = 9;
    assert(choose_dynamic_primary_pact(developing_syracusa, tempting_ursus, catalog, 12).primary_pact == "乌萨斯");

    // N12 m12 R5 had two distinct Ursus units on the board. The two
    // Leithanien quotes could not deliver activation even before upgrading.
    PreparationPolicy early_m12;
    early_m12.primary_pact = "卡西米尔";
    early_m12.selected_strategy_id = "band_fang";
    early_m12.enabled_core_pacts = { "卡西米尔", "乌萨斯", "莱塔尼亚", "叙拉古" };
    early_m12.round = 5;
    early_m12.shop_level = 2;
    early_m12.deployed_population = 7;
    early_m12.bench_occupied = 0;
    early_m12.owned = { { "野鬃", { 1, false, true } }, { "拉普兰德", { 1, false, true } },
                        { "杰克", { 1, false, true } }, { "折桠", { 1, false, true } },
                        { "夏栎", { 1, false, true } }, { "真理", { 1, false, true } },
                        { "渡桥", { 1, false, true } } };
    std::vector<ShopOffer> incomplete_hand {
        { "折光", 3, 0 },
        { "蛇屠箱", 3, 1 },
        { "复奏", 3, 2 },
        { "宴", 3, 3 },
    };
    const auto with_foundation = choose_dynamic_primary_pact(early_m12, incomplete_hand, catalog, 10);
    assert(with_foundation.primary_pact == "乌萨斯");
    assert(with_foundation.reason.find("fielded growth pair") != std::string::npos);
    early_m12.primary_pact = "莱塔尼亚";
    assert(choose_dynamic_primary_pact(early_m12, incomplete_hand, catalog, 10).primary_pact == "乌萨斯");
    incomplete_hand.push_back({ "车尔尼", 3, 5 });
    const auto with_funded_activation = choose_dynamic_primary_pact(early_m12, incomplete_hand, catalog, 10);
    assert(with_funded_activation.primary_pact == "莱塔尼亚");
    assert(with_funded_activation.ranking.front().funded_growth_package_cost == 9);
    assert(choose_dynamic_primary_pact(early_m12, incomplete_hand, catalog, 7).primary_pact == "乌萨斯");

    // In regulation 5 R9, purchasing 乌啾 used the last bench slot.
    // The quote was affordable, but three battles started before the
    // selected challenger ever activated. Preserve the current route here.
    PreparationPolicy no_exchange_space;
    no_exchange_space.primary_pact = "莱塔尼亚";
    no_exchange_space.enabled_core_pacts = { "莱塔尼亚", "乌萨斯" };
    no_exchange_space.primary_locked_after_activation = true;
    no_exchange_space.deployed_population = 8;
    no_exchange_space.bench_occupied = 9;
    no_exchange_space.round = 9;
    no_exchange_space.shop_level = 4;
    no_exchange_space.observed_pact_layers = { { "莱塔尼亚", 11 }, { "乌萨斯", 0 } };
    no_exchange_space.owned = { { "卡涅利安", { 2, false, true } }, { "地灵", { 2, false, true } },
                                { "复奏", { 2, false, true } },     { "折桠", { 2, false, true } },
                                { "烈夏", { 1, false, true } },     { "车尔尼", { 2, false, false } } };
    const std::vector<ShopOffer> ursus_quotes { { "乌啾", 3, 1 }, { "维伊", 3, 2 } };
    const auto full_after_purchase = choose_dynamic_primary_pact(no_exchange_space, ursus_quotes, catalog, 4);
    assert(full_after_purchase.primary_pact == "莱塔尼亚");
    const auto challenger = std::ranges::find(full_after_purchase.ranking, "乌萨斯", &DynamicPactSignal::pact);
    assert(challenger != full_after_purchase.ranking.end() && challenger->funded_growth_package_cost == 3);
    no_exchange_space.bench_occupied = 8;
    assert(choose_dynamic_primary_pact(no_exchange_space, ursus_quotes, catalog, 4).primary_pact == "乌萨斯");
    no_exchange_space.deployed_population = 7;
    no_exchange_space.bench_occupied = 9;
    assert(choose_dynamic_primary_pact(no_exchange_space, ursus_quotes, catalog, 4).primary_pact == "乌萨斯");
    active_transition.bench_occupied = 10;
    assert(choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 8).primary_pact == "萨尔贡");
    active_transition.bench_occupied = 2;
    active_transition.observed_pact_layers["萨尔贡"] = 200;
    assert(choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 8).primary_pact == "萨尔贡");
    active_transition.observed_pact_layers.clear();
    assert(choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 8).primary_pact == "萨尔贡");
    active_transition.observed_pact_layers["萨尔贡"] = 6;
    active_transition.disabled_pacts = { "维多利亚" };
    assert(choose_dynamic_primary_pact(active_transition, funded_transition, catalog, 8).primary_pact == "萨尔贡");
    auto early_dynamic = dynamic_policy;
    early_dynamic.shop_level = 1;
    const auto early_choice =
        choose_dynamic_primary_pact(early_dynamic, { { "幽灵鲨", 2, 0 }, { "慕斯", 2, 1 }, { "烛煌", 2, 2 } }, catalog);
    assert(early_choice.valid && early_choice.primary_pact == "维多利亚");
    const auto early_signal =
        std::find_if(early_choice.ranking.begin(), early_choice.ranking.end(), [](const auto& signal) {
            return signal.pact == "维多利亚";
        });
    assert(early_signal != early_choice.ranking.end() && !early_signal->book_window_met);
    const auto no_pool = choose_dynamic_primary_pact(dynamic_policy, {}, catalog);
    assert(!no_pool.valid && no_pool.primary_pact.empty());
    // Live R7: both routes have three members, but Aegir already has its
    // native consumption engine. Another Iberia output must not keep the
    // controller investing in both routes and remove Andreana next round.
    PreparationPolicy live_dual_route;
    live_dual_route.primary_pact = "伊比利亚";
    live_dual_route.primary_locked_after_activation = true;
    live_dual_route.round = 7;
    live_dual_route.shop_level = 4;
    live_dual_route.enabled_core_pacts = { "伊比利亚", "阿戈尔" };
    live_dual_route.observed_pact_layers = { { "伊比利亚", 6 }, { "阿戈尔", 17 } };
    live_dual_route.owned = { { "幽灵鲨", { 1, false, true } }, { "斯卡蒂", { 1, false, true } },
                              { "安哲拉", { 1, false, true } }, { "深靛", { 1, false, true } },
                              { "旅骨", { 1, false, true } },   { "蓝毒", { 1, false, true } },
                              { "瑰盐", { 1, false, true } } };
    const auto converge_native = choose_dynamic_primary_pact(live_dual_route, {}, catalog, 0);
    assert(converge_native.primary_pact == "阿戈尔");
    live_dual_route.dynamic_primary_pact = true;
    const auto converged_purchase =
        choose_preparation(live_dual_route, 5, { { "乌尔比安", 5, 0 }, { "蓝毒", 3, 1 } }, catalog);
    assert(converged_purchase.selected_pact == "阿戈尔" && converged_purchase.name == "乌尔比安");
    const std::vector<ReplacementMember> native_growth_board {
        { "幽灵鲨", PlacementRole::Frontline, { "阿戈尔" }, 500, 875, 235, false },
        { "斯卡蒂", PlacementRole::Frontline, { "阿戈尔" }, 900, 720, 438, false },
        { "安哲拉", PlacementRole::Ranged, { "阿戈尔", "助力" }, 700, 719, 234, true },
        { "深靛", PlacementRole::Ranged, { "伊比利亚" }, 500, 820, 449, false },
        { "旅骨", PlacementRole::Ranged, { "伊比利亚", "精准" }, 700, 901, 371, false },
        { "蓝毒", PlacementRole::Ranged, { "伊比利亚" }, 900, 910, 448, false }
    };
    assert(!choose_replacement(
                converge_native.primary_pact,
                native_growth_board,
                { { "铃兰", PlacementRole::Ranged, { "叙拉古" }, 9000 } })
                .found);
    // Do not pivot away from a genuinely more developed alternative solely
    // because three Aegir names happen to exist.
    live_dual_route.observed_pact_layers["伊比利亚"] = 150;
    assert(choose_dynamic_primary_pact(live_dual_route, {}, catalog, 0).primary_pact == "伊比利亚");
    live_dual_route.observed_pact_layers["伊比利亚"] = 6;
    live_dual_route.owned["安哲拉"].deployed = false;
    assert(choose_dynamic_primary_pact(live_dual_route, {}, catalog, 0).primary_pact == "伊比利亚");
    live_dual_route.owned["安哲拉"].deployed = true;
    live_dual_route.disabled_pacts = { "阿戈尔" };
    assert(choose_dynamic_primary_pact(live_dual_route, {}, catalog, 0).primary_pact == "伊比利亚");
    auto sargon_shop = dynamic_decision;
    sargon_shop.primary_pact = "萨尔贡";
    sargon_shop.dynamic_primary_pact = false;
    sargon_shop.primary_locked_after_activation = true;
    sargon_shop.shop_level = 5;
    sargon_shop.owned = { { "艾丝黛尔", { 1, false, true } },
                          { "泡泡", { 1, false, true } },
                          { "莎草", { 1, false, true } } };
    // The guard/executor flag must not erase the dynamic engine/carry score.
    // A real late-game engine beats another cheap copy of an early member.
    auto sargon_buy = choose_preparation(sargon_shop, 4, { { "莎草", 2, 0 }, { "佩佩", 4, 1 } }, catalog);
    assert(sargon_buy.action == PreparationAction::Buy && sargon_buy.name == "佩佩");
    sargon_shop.owned["泡泡"].copies = 2;
    sargon_buy = choose_preparation(sargon_shop, 4, { { "泡泡", 2, 0 }, { "佩佩", 4, 1 } }, catalog);
    // A missing terminal takes priority over promoting a transition tank.
    assert(sargon_buy.name == "佩佩");
    sargon_shop.owned["鸿雪"] = { 1, false, true };
    sargon_buy = choose_preparation(sargon_shop, 4, { { "泡泡", 2, 0 }, { "佩佩", 4, 1 } }, catalog);
    assert(sargon_buy.name == "泡泡");
    auto sargon_growth = sargon_shop;
    sargon_growth.owned.erase("鸿雪");
    sargon_growth.carries = { "异客" };
    sargon_growth.round = 6;
    sargon_growth.growth_scenario_horizon_round = 14;
    sargon_growth.deployed_population = 5;
    sargon_growth.early_board_ready = true;
    sargon_growth.last_round_life_loss = 0;
    sargon_growth.observed_pact_layers = { { "萨尔贡", 43 } };
    const std::vector<ShopOffer> growth_or_output { { "泡泡", 3, 0 }, { "异客", 4, 1 } };
    const auto grow_first = choose_preparation(sargon_growth, 4, growth_or_output, catalog);
    assert(grow_first.name == "泡泡" && grow_first.growth_score > 0);
    const auto affordable_output = choose_preparation(sargon_growth, 4, { { "异客", 4, 1 } }, catalog);
    assert(affordable_output.name == "异客" && affordable_output.growth_score == 0);
    sargon_growth.boss_preparation = true;
    assert(choose_preparation(sargon_growth, 4, growth_or_output, catalog).name == "异客");
    sargon_growth.boss_preparation = false;
    sargon_growth.observed_pact_layers["萨尔贡"] = 780;
    assert(choose_preparation(sargon_growth, 4, growth_or_output, catalog).name == "异客");
    sargon_growth.observed_pact_layers["萨尔贡"] = 43;
    sargon_growth.last_round_life_loss = 10;
    assert(choose_preparation(sargon_growth, 4, growth_or_output, catalog).name == "异客");
    {
        // N12 m06 R8: 11 gold, 11 to book V, no current actionable offer.
        // The active Sargon field had only Estelle, worth at most two layers.
        auto slow_growth = sargon_shop;
        slow_growth.shop_level = 4;
        slow_growth.round = 8;
        slow_growth.current_life = 23;
        slow_growth.last_round_life_loss = 0;
        slow_growth.earlier_round_life_loss = 0;
        slow_growth.deployed_population = 8;
        slow_growth.bench_occupied = 3;
        slow_growth.early_board_ready = true;
        slow_growth.growth_primary_active_verified = true;
        slow_growth.growth_scenario_horizon_round = 14;
        slow_growth.economy_scenario_horizon_round = 14;
        slow_growth.allow_refresh = true;
        slow_growth.ordinary_refreshes_this_round = 0;
        slow_growth.selected_strategy_id = "band_fang";
        slow_growth.owned = { { "艾丝黛尔", { 1, false, true } },
                              { "至简", { 2, false, true } },
                              { "莎草", { 1, false, true } },
                              { "褐果", { 1, false, false } } };
        const std::vector<ShopOffer> no_current_growth { { "陨星", 2, 4 },
                                                         { "褐果", 2, 3 },
                                                         { "W", 3, 2 },
                                                         { "褐果", 2, 1 },
                                                         { "折桠", 2, 0 } };
        assert(!should_upgrade_dynamic_shop(slow_growth, 11, 11, no_current_growth, catalog, &upgrade_hold));
        assert(upgrade_hold && upgrade_hold->reason.find("森蚺") != std::string::npos);
        assert(choose_preparation(slow_growth, 11, no_current_growth, catalog).action == PreparationAction::Refresh);
        assert(choose_preparation(slow_growth, 10, { { "森蚺", 3, 2 } }, catalog).name == "森蚺");
        assert(should_upgrade_dynamic_shop(slow_growth, 15, 11, no_current_growth, catalog));
        slow_growth.ordinary_refreshes_this_round = 1;
        assert(should_upgrade_dynamic_shop(slow_growth, 13, 11, no_current_growth, catalog));
        slow_growth.ordinary_refreshes_this_round = 0;
        slow_growth.owned["艾丝黛尔"].elite = true;
        assert(should_upgrade_dynamic_shop(slow_growth, 11, 11, no_current_growth, catalog));
    }
    auto harmony_shop = dynamic_decision;
    harmony_shop.primary_pact = "维多利亚";
    harmony_shop.dynamic_primary_pact = false;
    harmony_shop.shop_level = 6;
    harmony_shop.derive_support_pacts = true;
    harmony_shop.owned = { { "慕斯", { 1, false, true } }, { "Miss.Christine", { 1, false, true } } };
    const auto harmony_buy = choose_preparation(harmony_shop, 4, { { "魔王", 4, 0 } }, catalog);
    assert(harmony_buy.action == PreparationAction::Buy && harmony_buy.name == "魔王");
    harmony_shop.disabled_pacts = { "调和" };
    harmony_shop.support_pacts = { "调和" };
    assert(choose_preparation(harmony_shop, 4, { { "魔王", 4, 0 } }, catalog).action == PreparationAction::Review);
    const std::vector<BoardCell> medic_range { { 0, 1 }, { 1, 1 }, { 2, 1 },  { 3, 1 },  { 0, 0 },  { 1, 0 },
                                               { 2, 0 }, { 3, 0 }, { 0, -1 }, { 1, -1 }, { 2, -1 }, { 3, -1 } };
    const std::vector<BoardCell> chain_range { { -1, 1 }, { 0, 1 }, { 1, 1 },   { 2, 1 },  { -1, 0 }, { 0, 0 },
                                               { 1, 0 },  { 2, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 }, { 2, -1 } };
    DeploymentUnit test_medic { "medic", { 2, 1 }, 'N', 1, false, false, true, true, medic_range };
    assert(range_covers(test_medic, { 2, 0 }) && !range_covers(test_medic, { 2, 3 }));
    DeploymentUnit test_chain { "chain", { 1, 1 }, 'S', 1, false, false, true, true, chain_range };
    assert(range_covers(test_chain, { 2, 0 }) && range_covers(test_chain, { 2, 3 }));
    test_chain.cell = { 0, 1 };
    assert(!range_covers(test_chain, { 2, 0 }) && !range_covers(test_chain, { 2, 3 }));
    std::vector<BoardCell> legal_cells;
    for (int column = 0; column < 10; ++column) {
        for (int row = 0; row < 4; ++row) {
            legal_cells.emplace_back(column, row);
        }
    }
    std::vector<DeploymentLane> route_cases { { "upper", {}, 4, 2 }, { "lower", {}, 4, 2 } };
    for (int column = 9; column >= 0; --column) {
        route_cases[0].path.emplace_back(column, 0);
        route_cases[1].path.emplace_back(column, 3);
    }
    std::vector<DeploymentUnit> layout_case {
        { "upper-guard", { 4, 0 }, 'E', 3, true, false, false, false, {} },
        { "lower-guard", { 4, 3 }, 'E', 3, true, false, false, false, {} },
        { "upper-damage", { 3, 0 }, 'E', 0, false, true, false, true, medic_range },
        { "lower-damage", { 3, 3 }, 'E', 0, false, true, false, true, medic_range },
        { "healer", { 3, 1 }, 'S', 1, false, false, true, true, chain_range }
    };
    const auto valid_layout = review_deployment(layout_case, route_cases, legal_cells);
    assert(valid_layout.complete && valid_layout.static_constraints_met);
    std::vector<GridPlacementMember> exposure_members { { 4, 0, PlacementRole::Frontline, "guard", 'E' } };
    std::vector<std::vector<BoardCell>> exposure_routes { route_cases[0].path };
    assert(support_precedes_frontline({ 5, 0 }, exposure_members, exposure_routes));
    assert(!support_precedes_frontline({ 3, 0 }, exposure_members, exposure_routes));
    assert(!support_precedes_frontline({ 5, 1 }, exposure_members, exposure_routes));
    assert(!support_precedes_frontline({ 5, 0 }, {}, exposure_routes));
    auto unhealable_layout = layout_case;
    unhealable_layout[0].accepts_direct_healing = false;
    const auto ordinary_healing = review_deployment(unhealable_layout, route_cases, legal_cells);
    assert(ordinary_healing.complete && !ordinary_healing.static_constraints_met);
    assert(ordinary_healing.lanes[0].healers.empty() && !ordinary_healing.lanes[1].healers.empty());
    unhealable_layout[4].provides_regeneration = true;
    const auto regeneration = review_deployment(unhealable_layout, route_cases, legal_cells);
    assert(regeneration.static_constraints_met && regeneration.lanes[0].healers.size() == 1);
    auto bad_layout = layout_case;
    bad_layout[0].cell = { 4, 1 }; // A guard below the upper route cannot block it.
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    bad_layout = layout_case;
    bad_layout[0].frontline = false;
    bad_layout[0].healer = true;
    bad_layout[0].range_known = true;
    bad_layout[0].local_range = medic_range;
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    bad_layout = layout_case;
    bad_layout[4].cell = { 1, 1 };
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    bad_layout = layout_case;
    bad_layout[2].facing = 'W';
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    bad_layout = layout_case;
    bad_layout[0].cell = { 2, 0 };
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    bad_layout = layout_case;
    bad_layout[4].range_known = false;
    assert(!review_deployment(bad_layout, route_cases, legal_cells).complete);
    bad_layout = layout_case;
    bad_layout[2].cell = { 5, 0 };
    bad_layout[2].block_count = 1;
    assert(!review_deployment(bad_layout, route_cases, legal_cells).static_constraints_met);
    assert(review_deployment(bad_layout, route_cases, legal_cells).exposed_support_units == 1);
    for (auto& unit : bad_layout) {
        unit.placement_cells = legal_cells;
    }
    const auto protected_caster = propose_deployment(bad_layout, route_cases, legal_cells, 4000, [](const auto& units) {
        return units[2].cell == BoardCell(5, 0) ? 1'000'000 : 0;
    });
    assert(protected_caster.input_complete && protected_caster.improved);
    assert(review_deployment(protected_caster.units, route_cases, legal_cells).exposed_support_units == 0);
    const ResultEvidence normal_result { true,  true, true,  true, 13,   true,    14, true, "enemy_9037_aceel",
                                         false, true, false, true, true, "amiya", 3 };
    const auto valid_result = assess_result(normal_result, 13, "amiya");
    assert(valid_result.valid_victory && valid_result.strategy_win_eligible && !valid_result.hidden_boss_victory);
    auto hidden_result = normal_result;
    hidden_result.boss_id = "enemy_9037_aceel_2";
    hidden_result.hidden_boss_marker = true;
    assert(assess_result(hidden_result, 13, "amiya").hidden_boss_victory);
    auto contradictory_result = normal_result;
    contradictory_result.contradictory = true;
    assert(!assess_result(contradictory_result, 13, "amiya").valid_victory);
    auto no_badge = normal_result;
    no_badge.strategy_report_badge = false;
    assert(!assess_result(no_badge, 13, "amiya").medal_eligible);
    auto interrupted_evidence = normal_result;
    interrupted_evidence.result_completed = false;
    assert(!assess_result(interrupted_evidence, 13, "amiya").valid_victory);
    assert(equipment_profiles().size() == 70);
    const auto toy_profile =
        *std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [](const auto& item) {
            return item.name == "见钱眼开玩偶";
        });
    const auto blade_profile =
        *std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [](const auto& item) {
            return item.name == "阿戈尔重刃";
        });
    EquipmentContext toy_buy;
    toy_buy.funds = 2;
    toy_buy.round = 13;
    toy_buy.boss_round = 14;
    toy_buy.target_deployed = true;
    toy_buy.shop_level = 3;
    assert(equipment_next_round_cash_gain("见钱眼开玩偶", "装备时销毁，下回合额外获得2资金") == 2);
    assert(equipment_next_round_cash_gain("见钱眼开玩偶", "装备时销毁，下回合额外获得4资金") == 4);
    assert(!equipment_next_round_cash_gain("见钱眼开玩偶", "下回合额外获得2资金"));
    assert(!equipment_next_round_cash_gain("见钱眼开玩偶", "装备时销毁，下回合额外获得2资金或下回合额外获得4资金"));
    assert(equipment_next_round_cash_gain("精打细算玩偶", "装备时销毁，之后每回合开始时额外获得1资金") == 1);
    assert(equipment_next_round_cash_gain("精打细算玩偶", "装备时销毁，之后每回合开始时额外获得2资金") == 2);
    assert(!equipment_next_round_cash_gain("精打细算玩偶", "装备时销毁，下回合额外获得2资金"));
    assert(profitable_next_round_cash_offer(toy_buy, toy_profile));
    assert(choose_equipment(toy_buy, { toy_profile }).buy);
    // Live D5 R5 retained two funds for Indigo after upgrading. The one-fund
    // toy could be added from a stored Pact Coin without giving up Indigo.
    auto dual_purchase = toy_buy;
    dual_purchase.round = 5;
    assert(next_round_cash_funding_deficit(dual_purchase, toy_profile, 2) == 1);
    assert(!next_round_cash_funding_deficit(dual_purchase, toy_profile, 3));
    assert(!next_round_cash_funding_deficit(dual_purchase, toy_profile, 1));
    assert(!next_round_cash_funding_deficit(dual_purchase, blade_profile, 2));
    dual_purchase.target_deployed = false;
    assert(!next_round_cash_funding_deficit(dual_purchase, toy_profile, 2));
    dual_purchase.target_deployed = true;
    dual_purchase.round = dual_purchase.boss_round;
    assert(!next_round_cash_funding_deficit(dual_purchase, toy_profile, 2));
    auto expensive_toy = toy_profile;
    expensive_toy.price = 2;
    assert(!choose_equipment(toy_buy, { expensive_toy }).buy);
    toy_buy.round = 14;
    assert(!choose_equipment(toy_buy, { toy_profile }).buy);
    // A second toy bought in round five is evaluated from its distinct
    // equip window in round six, after the preceding receipt is settled.
    auto held_toy = toy_buy;
    held_toy.funds = 1;
    held_toy.round = 6;
    held_toy.boss_round = 7;
    assert(choose_equipment(held_toy, { toy_profile }).buy);
    held_toy.boss_round = held_toy.round;
    assert(!choose_equipment(held_toy, { toy_profile }).buy);
    const auto recurring_toy =
        *std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [](const auto& item) {
            return item.name == "精打细算玩偶";
        });
    auto recurring_budget = toy_buy;
    recurring_budget.funds = 3;
    recurring_budget.round = 11;
    assert(!profitable_next_round_cash_offer(recurring_budget, recurring_toy));
    recurring_budget.round = 10;
    assert(profitable_next_round_cash_offer(recurring_budget, recurring_toy));
    // N12 round four had eight funds, a seven-fund upgrade and a three-fund toy.
    auto live_upgrade = recurring_budget;
    live_upgrade.funds = 8;
    live_upgrade.round = 4;
    live_upgrade.shop_level = 2;
    assert(reserve_recurring_cash_before_upgrade(live_upgrade, 7, recurring_toy));
    assert(!reserve_recurring_cash_before_upgrade(live_upgrade, 5, recurring_toy));
    assert(!reserve_recurring_cash_before_upgrade(live_upgrade, 0, recurring_toy));
    assert(!reserve_recurring_cash_before_upgrade(live_upgrade, 8, toy_profile));
    live_upgrade.round = 11;
    assert(!reserve_recurring_cash_before_upgrade(live_upgrade, 7, recurring_toy));
    live_upgrade.round = 4;
    live_upgrade.target_deployed = false;
    assert(!reserve_recurring_cash_before_upgrade(live_upgrade, 7, recurring_toy));
    toy_buy.round = 8;
    toy_buy.target_is_carry = true;
    toy_buy.primary_active = true;
    assert(choose_equipment(toy_buy, { toy_profile, blade_profile }).name == "阿戈尔重刃");
    EquipmentRecipient equipment_tank;
    equipment_tank.name = "泡泡";
    equipment_tank.slots_known = true;
    equipment_tank.frontline = true;
    equipment_tank.attacks = true;
    equipment_tank.skill_growth_engine = true;
    equipment_tank.active_own_pact = true;
    EquipmentRecipient equipment_sniper;
    equipment_sniper.name = "空弦";
    equipment_sniper.slots_known = true;
    equipment_sniper.attacks = true;
    equipment_sniper.carry = true;
    equipment_sniper.max_range_distance = 3;
    EquipmentRecipient equipment_medic;
    equipment_medic.name = "夜莺";
    equipment_medic.slots_known = true;
    equipment_medic.healer = true;
    EquipmentAssignmentContext assignment_context;
    assignment_context.field_has_healer = true;
    const std::vector<EquipmentRecipient> equipment_team { equipment_sniper, equipment_tank, equipment_medic };
    assert(choose_equipment_assignment(assignment_context, { "乌萨斯呼吸器" }, equipment_team).recipient == "泡泡");
    assert(choose_equipment_assignment(assignment_context, { "护盾无人机" }, equipment_team).recipient == "夜莺");
    assert(choose_equipment_assignment(assignment_context, { "精准狙击镜" }, equipment_team).recipient == "空弦");
    assert(equipment_base_block_delta("乌萨斯呼吸器") == 1);
    assert(equipment_base_block_delta("进阶乌萨斯呼吸器") == 1);
    assert(equipment_base_block_delta("不退者力场") == 2);
    assert(equipment_base_block_delta("不退者卫护系统") == 2);
    assert(equipment_base_block_delta("进阶雪祀之衣") == -1);
    assert(equipment_base_block_delta("精准狙击镜") == 0);
    auto rear_carrier = equipment_tank;
    rear_carrier.name = "赫拉格";
    rear_carrier.carry = true;
    auto lane_contact = equipment_tank;
    lane_contact.frontline_contact = true;
    assert(
        choose_equipment_assignment(assignment_context, { "乌萨斯呼吸器" }, { rear_carrier, lane_contact }).recipient ==
        "泡泡");
    lane_contact.equipped = { "乌萨斯呼吸器" };
    assert(
        choose_equipment_assignment(assignment_context, { "乌萨斯呼吸器" }, { rear_carrier, lane_contact }).recipient ==
        "赫拉格");
    assert(!choose_equipment_assignment(assignment_context, { "不退者卫护系统" }, { equipment_sniper }).found);
    auto monstr = equipment_medic;
    monstr.name = "Mon3tr";
    monstr.carry = true;
    auto elemental_team = assignment_context;
    elemental_team.elemental_source_known = true;
    assert(!choose_equipment_assignment(elemental_team, { "瓶装烈性反应" }, { monstr }).found);
    assert(
        choose_equipment_assignment(elemental_team, { "瓶装烈性反应" }, { monstr, equipment_tank }).recipient ==
        "泡泡");
    assert(!choose_equipment_assignment(assignment_context, { "瓶装烈性反应" }, { equipment_tank }).found);

    // Verified N12 boss preparation: Viy had two empty slots and Winter
    // already had the respirator. Compare the body that can receive the suit.
    auto viy = equipment_sniper;
    viy.name = "维伊";
    viy.elite = true;
    viy.carry = is_primary_output_candidate(viy.name, "乌萨斯");
    auto winter = equipment_tank;
    winter.name = "怒潮凛冬";
    winter.carry = is_primary_output_candidate(winter.name, "乌萨斯");
    winter.equipped = { "乌萨斯呼吸器" };
    assert(choose_equipment_assignment(assignment_context, { "叙拉古正装" }, { winter, viy }).recipient == "维伊");
    viy.slots_known = false;
    assert(choose_equipment_assignment(assignment_context, { "叙拉古正装" }, { winter, viy }).recipient == "怒潮凛冬");

    // N12 R12: a level-V shop quoted 11 to upgrade and 2 for combat gear.
    // A known free slot is required before committing the competing budget.
    const EquipmentContext emergency_shop { .funds = 11, .round = 12, .boss_round = 14, .shop_level = 5 };
    const auto& gear_profiles = equipment_profiles();
    auto suit = *std::ranges::find(gear_profiles, "叙拉古正装", &EquipmentProfile::name);
    suit.price = 2;
    auto shui = equipment_sniper;
    shui.name = "水灯心";
    const auto reservation = choose_combat_equipment_before_upgrade(
        emergency_shop,
        11,
        assignment_context,
        { suit, toy_profile },
        { shui },
        {});
    assert(reservation.found && reservation.equipment == "叙拉古正装" && reservation.recipient == "水灯心");
    assert(
        !choose_combat_equipment_before_upgrade(emergency_shop, 9, assignment_context, { suit }, { shui }, {}).found);
    assert(
        !choose_combat_equipment_before_upgrade(emergency_shop, 0, assignment_context, { suit }, { shui }, {}).found);
    assert(
        !choose_combat_equipment_before_upgrade(emergency_shop, 11, assignment_context, { toy_profile }, { shui }, {})
             .found);
    assert(!choose_combat_equipment_before_upgrade(emergency_shop, 11, assignment_context, { suit, suit }, { shui }, {})
                .found);
    assert(!choose_combat_equipment_before_upgrade(
                emergency_shop,
                11,
                assignment_context,
                { suit },
                { shui },
                { { suit.name, shui.name } })
                .found);
    shui.slots_known = false;
    assert(
        !choose_combat_equipment_before_upgrade(emergency_shop, 11, assignment_context, { suit }, { shui }, {}).found);

    EquipmentRecipient drum_caster {
        .name = "黑键", .slots_known = true, .attacks = true, .carry = true, .drum_engagement_cells = 2
    };
    EquipmentRecipient drum_medic {
        .name = "纯烬艾雅法拉", .slots_known = true, .healer = true, .drum_engagement_cells = 3
    };
    auto idle_drum_caster = drum_caster;
    idle_drum_caster.drum_engagement_cells = 0;
    assert(!choose_equipment_assignment(assignment_context, { "莱塔尼亚小鼓" }, { idle_drum_caster }).found);
    assert(
        choose_equipment_assignment(assignment_context, { "莱塔尼亚小鼓" }, { idle_drum_caster, drum_medic }).recipient ==
        "纯烬艾雅法拉");
    assert(choose_equipment_assignment(assignment_context, { "莱塔尼亚小鼓" }, { drum_caster }).recipient == "黑键");
    assert(!choose_equipment_assignment(assignment_context, { "可靠怀表" }, { drum_caster }).found);
    drum_caster.equipped = { "莱塔尼亚小鼓" };
    assert(!choose_equipment_assignment(assignment_context, { "莱塔尼亚小鼓" }, { drum_caster }).found);
    auto kjerag_equipment = assignment_context;
    kjerag_equipment.kjerag_freeze_growth_active = true;
    EquipmentRecipient kjera { .name = "耶拉", .slots_known = true, .attacks = true, .max_range_distance = 3 };
    EquipmentRecipient gnosis { .name = "灵知", .slots_known = true, .attacks = true, .freeze_skill_engine = true };
    auto pramanix = gnosis;
    pramanix.name = "圣聆初雪";
    pramanix.carry = true;
    assert(choose_equipment_assignment(kjerag_equipment, { "谢拉格不融冰" }, { pramanix, kjera }).recipient == "耶拉");
    assert(choose_equipment_assignment(kjerag_equipment, { "可靠怀表" }, { pramanix, gnosis }).recipient == "圣聆初雪");
    pramanix.equipped = { "维式重锤", "谢拉格不融冰" };
    assert(choose_equipment_assignment(kjerag_equipment, { "可靠怀表" }, { pramanix, gnosis }).recipient == "灵知");
    auto egir_output_gear = equipment_sniper;
    egir_output_gear.name = "克莱门莎";
    egir_output_gear.carry = true;
    auto egir_donor_gear = egir_output_gear;
    egir_donor_gear.name = "乌尔比安";
    egir_donor_gear.carry = false;
    assert(
        choose_equipment_assignment(assignment_context, { "阿戈尔重刃" }, { egir_donor_gear, egir_output_gear })
            .recipient == "克莱门莎");
    assert(!choose_equipment_assignment(assignment_context, { "阿戈尔重刃" }, { egir_donor_gear }).found);
    assert(choose_equipment_assignment(assignment_context, { "萨尔贡浓茶" }, equipment_team).recipient == "泡泡");
    assert(!choose_equipment_assignment(assignment_context, { "虹彩活血饮料" }, equipment_team).found);
    assert(!choose_equipment_assignment(assignment_context, { "盟约之币", "信标", "源石溶剂" }, equipment_team).found);
    // m04 R10: the two range-eligible recipients were both in the projected chain.
    auto andreana = equipment_sniper;
    andreana.name = "安哲拉";
    andreana.equipped = { "雪祀之衣" };
    andreana.carry = false;
    andreana.sniper_engagement_attack_weight = 313;
    andreana.active_primary_pact = true;
    andreana.active_own_pact = true;
    andreana.sniper_three_tile_reach = true;
    auto gladiia = andreana;
    gladiia.name = "歌蕾蒂娅";
    gladiia.equipped.clear();
    gladiia.sniper_engagement_attack_weight = 0;
    assert(
        choose_equipment_assignment(assignment_context, { "精准狙击镜" }, { andreana, gladiia }).recipient == "安哲拉");
    andreana.marked_for_egir_consumption = true;
    gladiia.marked_for_egir_consumption = true;
    assert(
        choose_equipment_assignment(assignment_context, { "精准狙击镜" }, { andreana, gladiia }).recipient == "安哲拉");
    gladiia.marked_for_egir_consumption = false;
    assert(
        choose_equipment_assignment(assignment_context, { "精准狙击镜" }, { andreana, gladiia }).recipient == "安哲拉");
    gladiia.equipped = andreana.equipped;
    gladiia.sniper_engagement_attack_weight = andreana.sniper_engagement_attack_weight;
    assert(
        choose_equipment_assignment(assignment_context, { "精准狙击镜" }, { andreana, gladiia }).recipient ==
        "歌蕾蒂娅");
    assert(choose_equipment_assignment(assignment_context, { "卫戍推荐信" }, { andreana }).found);
    auto unknown_slots = equipment_sniper;
    unknown_slots.slots_known = false;
    assert(!choose_equipment_assignment(assignment_context, { "维式重锤" }, { unknown_slots }).found);
    auto full_slots = equipment_sniper;
    full_slots.equipped = { "维式重锤", "精准狙击镜" };
    assert(!choose_equipment_assignment(assignment_context, { "加速维式重锤" }, { full_slots }).found);
    assert(equipment_capacity("“暴躁铁皮”", false) == 4);
    assert(equipment_capacity("“暴躁铁皮”", true) == 6);
    assert(equipment_capacity("空弦", true) == 2);
    assert(equipment_capacity("unknown", false) == 0);
    auto mech_equipment = full_slots;
    mech_equipment.name = "“暴躁铁皮”";
    mech_equipment.frontline = true;
    assert(choose_equipment_assignment(assignment_context, { "加速维式重锤" }, { mech_equipment }).found);
    mech_equipment.equipped = { "维式重锤", "精准狙击镜", "M3茧甲", "炎国短刀" };
    assert(!choose_equipment_assignment(assignment_context, { "加速维式重锤" }, { mech_equipment }).found);
    mech_equipment.elite = true;
    assert(choose_equipment_assignment(assignment_context, { "加速维式重锤" }, { mech_equipment }).found);
    mech_equipment.equipped.push_back("乌萨斯呼吸器");
    mech_equipment.equipped.push_back("萨尔贡浓茶");
    assert(!choose_equipment_assignment(assignment_context, { "加速维式重锤" }, { mech_equipment }).found);
    auto same_item = equipment_sniper;
    same_item.equipped = { "维式重锤" };
    assert(!choose_equipment_assignment(assignment_context, { "维式重锤" }, { same_item }).found);
    assert(!choose_equipment_assignment(assignment_context, { "多功能补剂" }, { equipment_sniper }).found);
    assert(!choose_equipment_assignment(assignment_context, { "驱逐者警棍" }, equipment_team).found);
    auto redeploy_tank = equipment_tank;
    redeploy_tank.deliberate_redeploy = true;
    assert(!choose_equipment_assignment(assignment_context, { "M3茧甲" }, { redeploy_tank }).found);
    EquipmentRecipient gravel_equipment;
    gravel_equipment.name = "砾";
    gravel_equipment.slots_known = true;
    gravel_equipment.attacks = true;
    gravel_equipment.active_own_pact = true;
    gravel_equipment.deliberate_redeploy = is_redeployment_growth_engine("砾", { "不屈" }, false);
    assert(choose_equipment_assignment(assignment_context, { "源石溶剂" }, { gravel_equipment }).recipient == "砾");
    assert(choose_equipment_assignment(assignment_context, { "不屈弹射器" }, { gravel_equipment }).recipient == "砾");
    auto wrong_redeploy = gravel_equipment;
    wrong_redeploy.name = "远牙";
    wrong_redeploy.deliberate_redeploy = is_redeployment_growth_engine("远牙", { "卡西米尔", "精准" }, false);
    assert(!choose_equipment_assignment(assignment_context, { "源石溶剂", "不屈弹射器" }, { wrong_redeploy }).found);
    wrong_redeploy = gravel_equipment;
    wrong_redeploy.deliberate_redeploy = is_redeployment_growth_engine("砾", {}, false);
    assert(!choose_equipment_assignment(assignment_context, { "源石溶剂", "不屈弹射器" }, { wrong_redeploy }).found);
    auto boss_gear_context = assignment_context;
    boss_gear_context.growth_battle_available = false;
    assert(!choose_equipment_assignment(boss_gear_context, { "源石溶剂", "不屈弹射器" }, { gravel_equipment }).found);
    assert(EquipmentCatalogue.size() == equipment_profiles().size());
    const auto equipment_fact = [](const std::string& name) -> const EquipmentProfile& {
        const auto found =
            std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [&](const auto& item) {
                return item.name == name;
            });
        assert(found != equipment_profiles().end());
        return *found;
    };
    assert(equipment_fact("精打细算玩偶").consumable);
    assert(equipment_fact("定期存折").consumable);
    assert(equipment_fact("寻呼模块").consumable);
    assert(equipment_fact("博士投影").consumable);
    assert(equipment_fact("信标").consumable);
    {
        const std::vector<std::string> scope { "精准狙击镜" };
        EquipmentRecipient earthspirit {
            .name = "地灵", .slots_known = true, .attacks = true, .carry = true, .max_range_distance = 3,
        };
        EquipmentRecipient ebenholz {
            .name = "黑键",
            .slots_known = true,
            .attacks = true,
            .carry = true,
            .max_range_distance = 4,
            .sniper_three_tile_reach = true,
            .sniper_engagement_attack_weight = 378,
        };
        assert(choose_equipment_assignment(assignment_context, scope, { earthspirit, ebenholz }).recipient == "黑键");
        ebenholz.equipped = { "雪祀之衣", "占位装备" };
        assert(choose_equipment_assignment(assignment_context, scope, { earthspirit, ebenholz }).recipient == "地灵");
    }
    {
        const auto& letter = equipment_fact("卫戍推荐信");
        EquipmentContext shop {
            .funds = 4, .round = 9, .boss_round = 14, .target_deployed = true, .primary_active = true,
        };
        assert(prefer_growth_letter_before_refresh(shop, letter, 0, std::nullopt));
        assert(!prefer_growth_letter_before_refresh(shop, letter, 3, 22));
        assert(!prefer_growth_letter_before_refresh(shop, letter, 0, 998));
        shop.round = 12;
        assert(!prefer_growth_letter_before_refresh(shop, letter, 0, 22));
        shop.round = 9;
        shop.funds = 1;
        assert(!prefer_growth_letter_before_refresh(shop, letter, 0, 22));
        shop.funds = 4;
        shop.primary_active = false;
        assert(!prefer_growth_letter_before_refresh(shop, letter, 0, 22));
    }
    assert(!equipment_fact("萨尔贡浓茶").consumable);
    assert(equipment_fact("萨尔贡浓茶").role == EquipmentRole::SkillRecovery);
    assert(equipment_fact("乌萨斯呼吸器").role == EquipmentRole::Defense);
    assert(equipment_fact("多功能补剂").role == EquipmentRole::Growth);
    assert(equipment_fact("多功能补剂").normal_effect.find("临时层数") != std::string::npos);
    {
        // Live N12 R6: the only active membership on the proposed recipient
        // was incidental, while the primary still needed a third member.
        const std::vector<std::string> letter { "卫戍推荐信" };
        assert(equipment_fact(letter.front()).normal_effect.find("已激活") != std::string::npos);
        EquipmentRecipient carnelian { .name = "卡涅利安",
                                       .slots_known = true,
                                       .attacks = true,
                                       .carry = true,
                                       .active_own_pact = true };
        assert(!choose_equipment_assignment({}, letter, { carnelian }).found);
        assert(choose_equipment_assignment({}, { "伊比利亚骨刺刀" }, { carnelian }).found);
        carnelian.active_planned_support_pact = true;
        assert(choose_equipment_assignment({}, letter, { carnelian }).recipient == carnelian.name);

        EquipmentRecipient czerny { .name = "车尔尼",
                                    .slots_known = true,
                                    .equipped = { "坚守盾牌" },
                                    .frontline = true,
                                    .active_own_pact = true,
                                    .active_primary_pact = true };
        const auto growth = choose_equipment_assignment({}, letter, { carnelian, czerny });
        assert(growth.found && growth.recipient == czerny.name);
        czerny.slots_known = false;
        assert(choose_equipment_assignment({}, letter, { carnelian, czerny }).recipient == carnelian.name);
    }
    assert(equipment_cash_gain("盟约之币", "装备时销毁，并获得1资金") == 1);
    const auto& identity_tag = equipment_fact("随身身份牌");
    assert(identity_tag_growth_quote(identity_tag.normal_effect) == 3);
    assert(identity_tag_growth_quote(identity_tag.advanced_effect) == 6);
    assert(!identity_tag_growth_quote("装备时销毁，并使携带者所属盟约层数+30（无需激活盟约）"));
    assert(!identity_tag_growth_quote("装备时销毁，并使携带者所属盟约层数+3"));
    assert(!identity_tag_growth_quote(identity_tag.normal_effect + identity_tag.advanced_effect));
    assert(safe_identity_tag_recipient("烈夏", "乌萨斯", false, { "维式重锤" }));
    assert(!safe_identity_tag_recipient("烈夏", "炎", false, {}));
    assert(!safe_identity_tag_recipient("烈夏", "乌萨斯", false, { "维式重锤", "坚守盾牌" }));
    assert(!safe_identity_tag_recipient("烈夏", "乌萨斯", false, { "变形同构体" }));
    EquipmentRecipient greythroat;
    greythroat.name = "灰喉";
    greythroat.slots_known = true;
    EquipmentRecipient leto;
    leto.name = "烈夏";
    leto.slots_known = true;
    const auto tag_fallback =
        choose_identity_tag_target("乌萨斯", {}, {}, { { "精准", 2 }, { "不屈", 1 } }, { greythroat }, true);
    assert(tag_fallback && tag_fallback->recipient == "灰喉" && tag_fallback->pact == "精准");
    const auto tag_primary = choose_identity_tag_target(
        "乌萨斯",
        { "精准" },
        {},
        { { "精准", 2 }, { "乌萨斯", 0 } },
        { greythroat, leto },
        true);
    assert(tag_primary && tag_primary->recipient == "烈夏" && tag_primary->pact == "乌萨斯");
    assert(!choose_identity_tag_target("乌萨斯", {}, {}, { { "精准", 2 } }, { greythroat }, false));
    assert(!choose_identity_tag_target("乌萨斯", {}, { "精准" }, { { "精准", 2 } }, { greythroat }, true));
    assert(!choose_identity_tag_target("乌萨斯", {}, {}, { { "精准", 998 } }, { greythroat }, true));
    EquipmentRecipient opening_tag_indigo;
    opening_tag_indigo.name = "深靛";
    opening_tag_indigo.slots_known = true;
    const std::map<std::string, int> opening_layers { { "乌萨斯", 0 }, { "伊比利亚", 0 }, { "不屈", 1 } };
    assert(!choose_identity_tag_target("乌萨斯", {}, {}, opening_layers, { opening_tag_indigo }, true));
    EquipmentRecipient opening_tag_ferryman;
    opening_tag_ferryman.name = "摆渡人";
    opening_tag_ferryman.slots_known = true;
    const auto tag_after_deploy = choose_identity_tag_target(
        "乌萨斯",
        {},
        {},
        opening_layers,
        { opening_tag_indigo, opening_tag_ferryman },
        true);
    assert(tag_after_deploy && tag_after_deploy->recipient == "摆渡人" && tag_after_deploy->pact == "不屈");
    // N12 m06 R3: Lappland revealed Siracusa's layer counter after the
    // deployment. An already equipped shield still leaves an open slot.
    EquipmentRecipient lappland_tag;
    lappland_tag.name = "拉普兰德";
    lappland_tag.slots_known = true;
    lappland_tag.equipped = { "坚守盾牌" };
    assert(!choose_identity_tag_target("乌萨斯", {}, {}, { { "乌萨斯", 0 } }, { lappland_tag }, true));
    const auto newly_visible_tag =
        choose_identity_tag_target("乌萨斯", {}, {}, { { "乌萨斯", 0 }, { "叙拉古", 2 } }, { lappland_tag }, true);
    assert(newly_visible_tag && newly_visible_tag->recipient == "拉普兰德" && newly_visible_tag->pact == "叙拉古");
    const std::string mech_recipient = "“暴躁铁皮”";
    const std::vector<TextObservation> empty_mech_panel { { mech_recipient, .99, 15, 190 } };
    const auto empty_mech_items = equipment_panel_items(empty_mech_panel, mech_recipient);
    assert(empty_mech_items && empty_mech_items->empty());
    assert(!equipment_panel_items({}, mech_recipient));
    assert(!equipment_panel_items(empty_mech_panel, "泡泡"));
    auto shield_mech_panel = empty_mech_panel;
    shield_mech_panel.push_back({ "坚守盾牌", .99, 107, 520 });
    const auto shield_mech_items = equipment_panel_items(shield_mech_panel, mech_recipient);
    assert(shield_mech_items && *shield_mech_items == std::vector<std::string>({ "坚守盾牌" }));
    shield_mech_panel.push_back({ "维式重锤", .99, 110, 430 });
    shield_mech_panel.push_back({ "阿戈尔重刃", .99, 940, 650 });
    assert(equipment_panel_items(shield_mech_panel, mech_recipient) == shield_mech_items);
    shield_mech_panel[0].score = .3;
    assert(!equipment_panel_items(shield_mech_panel, mech_recipient));
    const std::vector<TextObservation> olga_equipment_panel {
        { "奥尔佳", .896491, 15, 183 },
        { "获得一件乌萨斯呼吸器", .97, 27, 429 },
    };
    const std::vector<TextObservation> olga_title { { "奥尔佳", .965938, 14, 181 } };
    assert(!equipment_panel_items(olga_equipment_panel, "奥尔佳"));
    const auto olga_items = equipment_panel_items(olga_equipment_panel, "奥尔佳", olga_title);
    assert(olga_items && olga_items->empty());
    assert(!equipment_panel_items(olga_equipment_panel, "烈夏", olga_title));
    assert(!equipment_panel_items({}, "奥尔佳", olga_title));
    auto olga_with_equipment = olga_equipment_panel;
    olga_with_equipment.push_back({ "乌萨斯呼吸器", .99, 106, 520 });
    assert(
        equipment_panel_items(olga_with_equipment, "奥尔佳", olga_title) ==
        std::vector<std::string> { "乌萨斯呼吸器" });
    assert(equipment_cash_gain("盟约之币", "装备时销毁，并获得2资金") == 2);
    assert(equipment_title_matches("盟约之币", "进阶盟约之币"));
    assert(!equipment_title_matches("盟约之币", "未进阶盟约之币"));
    assert(!equipment_title_matches("盟约之币", "盟约之币兑换"));
    assert(!equipment_cash_gain("盟约之币", "获得1资金"));
    assert(!equipment_cash_gain("驮兽储蓄罐", "装备时销毁，并获得1资金"));
    assert(!equipment_cash_gain("盟约之币", "装备时销毁，获得1资金或获得2资金"));
    const auto tier_six = std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [](const auto& item) {
        return item.name == "变形同构体";
    });
    assert(tier_six != equipment_profiles().end() && tier_six->tier == 6);
    const EquipmentContext equipment_context { 3, 7, 14, true, true, true, true, true };
    assert(safe_pact_recruitment_recipient("幽灵鲨", "阿戈尔", true, {}));
    assert(safe_pact_recruitment_recipient("歌蕾蒂娅", "阿戈尔", true, {}));
    assert(safe_pact_recruitment_recipient("斯卡蒂", "阿戈尔", true, {}));
    assert(safe_pact_recruitment_recipient("深巡", "阿戈尔", true, {}));
    assert(safe_pact_recruitment_recipient("伺夜", "叙拉古", true, {}));
    assert(safe_pact_recruitment_recipient("忍冬", "叙拉古", true, {}));
    assert(!safe_pact_recruitment_recipient("伺夜", "精准", true, {}));
    assert(!safe_pact_recruitment_recipient("复奏", "叙拉古", true, {}));
    assert(!safe_pact_recruitment_recipient("伺夜", "叙拉古", true, { "阿戈尔重刃" }));
    assert(!safe_pact_recruitment_recipient("幽灵鲨", "阿戈尔", false, {}));
    assert(!safe_pact_recruitment_recipient("幽灵鲨", "阿戈尔", true, { "维式重锤" }));
    assert(!safe_pact_recruitment_recipient("幽灵鲨", "", true, {}));
    assert(!safe_pact_recruitment_recipient("幽灵鲨", "炎", true, {}));
    assert(pact_recruitment_offer_eligible("幽灵鲨", "阿戈尔", 1));
    assert(pact_recruitment_offer_eligible("斯卡蒂", "阿戈尔", 3));
    assert(!pact_recruitment_offer_eligible("斯卡蒂", "阿戈尔", 2));
    assert(!pact_recruitment_offer_eligible("克莱门莎", "阿戈尔", 5));
    assert(pact_recruitment_offer_eligible("克莱门莎", "阿戈尔", 6));
    assert(pact_recruitment_offer_eligible("深巡", "坚守", 3));
    assert(!pact_recruitment_offer_eligible("艾丝黛尔", "阿戈尔", 6));
    assert(!pact_recruitment_offer_eligible("不存在的干员", "阿戈尔", 6));
    assert(!pact_recruitment_offer_eligible("幽灵鲨", "阿戈尔", 0));
    auto free_reward_context = equipment_context;
    free_reward_context.funds = 0;
    free_reward_context.free_supply = true;
    const std::vector<EquipmentProfile> free_rewards { { "动能单手弩", 0, EquipmentRole::Damage, false, false, 24, 4 },
                                                       { "盟约之币", 0, EquipmentRole::Economy, true, false, 22, 1 } };
    assert(choose_equipment(free_reward_context, free_rewards).buy);
    const auto supply_fixture = json::open(std::filesystem::current_path() / "spa-supply-duplicate-fixture.json");
    assert(supply_fixture);
    std::vector<TextObservation> supply_texts;
    for (const auto& item : supply_fixture->at("texts").as_array()) {
        supply_texts.push_back(
            { item.at("text").as_string(),
              item.at("score").as_double(),
              item.at("x").as_integer(),
              item.at("y").as_integer() });
    }
    assert(observe_page(supply_texts, identities).page == Page::EquipmentSupply);
    const auto real_supply_cards = observe_tactical_offers(supply_texts);
    // Joint-risk R9 capture: identical titles occupy separate rows/columns.
    std::vector<TextObservation> joint_supply_texts {
        { "当前轮到你决策", .967, 829, 31 }, { "维式重锤", .999, 284, 137 },   { "维式重锤", .999, 625, 137 },
        { "乌萨斯呼吸器", .999, 969, 138 },  { "坚守盾牌", .999, 282, 435 },   { "坚守盾牌", .999, 625, 435 },
        { "炎国短刀", .999, 968, 435 },      { "攻击力+15%", .999, 184, 209 }, { "防御力+20%", .999, 182, 506 }
    };
    assert(supply_own_turn(joint_supply_texts) == true);
    const auto joint_supply_cards = observe_reward_card_offers(joint_supply_texts);
    assert(joint_supply_cards.size() == 6);
    assert(joint_supply_cards[0].title == "维式重锤" && joint_supply_cards[0].slot == 0);
    assert(joint_supply_cards[3].title == "坚守盾牌" && joint_supply_cards[3].slot == 3);
    assert(joint_supply_cards[4].title == "坚守盾牌" && joint_supply_cards[4].slot == 4);
    assert(joint_supply_cards[5].title == "炎国短刀" && joint_supply_cards[5].slot == 5);
    assert(joint_supply_cards[3].description == "防御力+20%");
    const auto joint_tactical_cards = observe_reward_card_offers(
        {
            { "当前轮到你决策", .98, 944, 31 },
            { "财富", .99, 286, 138 },
            { "获得1资金", .99, 185, 213 },
            { "耶拉的盟誓", .99, 968, 438 },
            { "【谢拉格】【奇迹】层数+15", .99, 868, 510 },
        });
    assert(joint_tactical_cards.size() == 6);
    assert(choose_tactical_adjustment(joint_tactical_cards, "谢拉格", { "谢拉格" }, 6) == 5);
    joint_supply_texts[0] = { "正在决策…", .999, 868, 45 };
    assert(supply_own_turn(joint_supply_texts) == false);
    joint_supply_texts.push_back({ "当前轮到你决策", .999, 829, 31 });
    assert(!supply_own_turn(joint_supply_texts));
    assert(!supply_own_turn(supply_texts));
    assert(observe_reward_card_offers(supply_texts).size() == 3);
    assert(supply_preparation_restored(true, Page::Preparation, 4, 11));
    assert(!supply_preparation_restored(false, Page::Preparation, 4, 11));
    assert(supply_preparation_restored(false, Page::Preparation, 4, 4));
    assert(!supply_preparation_restored(true, Page::EquipmentSupply, 4, 4));
    assert(!supply_preparation_restored(true, Page::Preparation, 4, std::nullopt));
    assert(
        real_supply_cards.size() == 3 && real_supply_cards[0].title == "汲取者之心" &&
        real_supply_cards[1].title == "变形同构体" && real_supply_cards[2].title == "变形同构体");
    std::vector<EquipmentProfile> duplicate_supply_offers;
    for (const auto& card : real_supply_cards) {
        const auto found =
            std::find_if(equipment_profiles().begin(), equipment_profiles().end(), [&](const auto& item) {
                return item.name == card.title;
            });
        assert(found != equipment_profiles().end());
        auto item = *found;
        item.price = 0;
        duplicate_supply_offers.push_back(std::move(item));
    }
    const auto real_supply_choice = choose_equipment(free_reward_context, duplicate_supply_offers);
    assert(real_supply_choice.buy && real_supply_choice.name == "汲取者之心");
    assert(equipment_supply_slot(284) == 0 && equipment_supply_slot(628) == 1 && equipment_supply_slot(969) == 2);
    assert(!equipment_supply_slot(100) && !equipment_supply_slot(1150));
    auto unusable_free_context = free_reward_context;
    unusable_free_context.target_deployed = false;
    unusable_free_context.healer_covers = false;
    unusable_free_context.shop_level = 1;
    const auto free_tradeoff =
        choose_equipment(unusable_free_context, { { "源石溶剂", 0, EquipmentRole::Tradeoff, false, true, 36, 6 } });
    assert(free_tradeoff.buy && free_tradeoff.score < 0);
    const auto repeated_free = choose_equipment(
        unusable_free_context,
        { duplicate_supply_offers[1], duplicate_supply_offers[1], duplicate_supply_offers[1] });
    assert(repeated_free.buy && repeated_free.name == "变形同构体");
    free_reward_context.free_supply = false;
    assert(!choose_equipment(free_reward_context, free_rewards).buy);
    const auto equipment = choose_equipment(
        equipment_context,
        { { "源石溶剂", 1, EquipmentRole::Tradeoff, false, true, 36 },
          { "随身身份牌", 1, EquipmentRole::Growth, true, false, 42 },
          { "坚守盾牌", 1, EquipmentRole::Defense, false, false, 30 } });
    assert(equipment.buy && equipment.name == "随身身份牌");
    auto unsafe = equipment_context;
    unsafe.healer_covers = false;
    assert(choose_equipment(unsafe, { { "源石溶剂", 1, EquipmentRole::Tradeoff, false, true, 36 } }).buy == false);
    auto inactive = equipment_context;
    inactive.primary_active = false;
    assert(choose_equipment(inactive, { { "随身身份牌", 1, EquipmentRole::Growth, true, false, 42 } }).buy);
    auto no_window = equipment_context;
    no_window.round = 14;
    assert(choose_equipment(no_window, { { "维式重锤", 1, EquipmentRole::Damage, false, false, 30 } }).buy);
    assert(!choose_equipment(no_window, { { "定期存折", 2, EquipmentRole::Economy, true, false, 20 } }).buy);
    // The reviewed round-9 shop offered this two-gold passbook before
    // the old runner paid to refresh down to one gold.
    auto passbook_window = equipment_context;
    passbook_window.round = 9;
    passbook_window.boss_round = 14;
    passbook_window.shop_level = 5;
    passbook_window.funds = 2;
    const std::vector<EquipmentProfile> passbook_offer {
        { "定期存折", 2, EquipmentRole::Economy, true, false, 20, 3 }
    };
    assert(choose_equipment(passbook_window, passbook_offer).buy);
    passbook_window.round = 12;
    assert(!choose_equipment(passbook_window, passbook_offer).buy);
    auto bank_before_boss = equipment_context;
    bank_before_boss.round = 13;
    bank_before_boss.funds = 1;
    assert(choose_equipment(bank_before_boss, { { "盟约之币", 1, EquipmentRole::Economy, true, false, 22 } }).buy);
    bank_before_boss.round = 14;
    assert(!choose_equipment(bank_before_boss, { { "盟约之币", 1, EquipmentRole::Economy, true, false, 22 } }).buy);
    assert(
        choose_equipment(
            equipment_context,
            { { "价格低", 1, EquipmentRole::Damage, false, false, 30 },
              { "价格高", 2, EquipmentRole::Damage, false, false, 30 } })
            .name == "价格低");
    assert(skill_profiles().size() == 6);
    assert(!choose_skill({ "卡达", "同步索敌", 30, 0, 0, true, false, true }, true, 2).issue);
    const auto hold = choose_skill({ "乌啾", "捉迷藏", 25, 0, 0, true, true, true }, true, 1);
    assert(!hold.issue);
    const auto click = choose_skill({ "卡达", "同步索敌", 30, 0, 0, true, false, true }, true, 2);
    assert(!click.issue && !click.automatic_trigger_expected);
    SkillState automatic_ready { "卡达", "同步索敌", 30, 0, 0, true, false, true, true, true };
    const auto automatic = choose_skill(automatic_ready, true, 2);
    assert(!automatic.issue && automatic.automatic_trigger_expected);
    automatic_ready.automatic_condition_met = false;
    assert(!choose_skill(automatic_ready, true, 2).automatic_trigger_expected);
    const auto automatic_non_growth =
        choose_skill({ "乌啾", "捉迷藏", 25, 0, 0, true, true, true, true, true }, true, 1);
    assert(!automatic_non_growth.issue && automatic_non_growth.automatic_trigger_expected);
    const auto heal = choose_skill({ "乌啾", "捉迷藏", 25, 0, 0, true, false, true }, false, 1);
    assert(!heal.issue);
    const auto cooldown = choose_skill({ "卡达", "同步索敌", 30, 1, 0, true, false, true }, true, 3);
    assert(!cooldown.issue);
    const auto cap = choose_skill({ "卡达", "同步索敌", 30, 0, 2, true, false, true }, true, 3);
    assert(!cap.issue);
    assert(growth_profiles().size() == 74);
    for (const auto& [name, profile] : growth_profiles()) {
        assert(name == profile.name && catalog.contains(name));
        for (const auto& pact : profile.pacts) {
            assert(std::any_of(requirements.begin(), requirements.end(), [&](const auto& item) {
                return item.name == pact;
            }));
        }
        if (profile.kind == GrowthKind::FixedPhase || profile.kind == GrowthKind::CappedConditional) {
            assert(profile.normal_gain > 0 && profile.elite_gain >= profile.normal_gain);
        }
        if (profile.kind == GrowthKind::CappedConditional) {
            assert(profile.normal_cap >= profile.normal_gain && profile.elite_cap >= profile.elite_gain);
        }
    }

    assert(is_primary_growth_engine("圣聆初雪", "谢拉格"));
    assert(is_primary_growth_engine("初雪", "谢拉格"));
    assert(!is_primary_growth_engine("凛御银灰", "谢拉格"));
    // Conversion hands are valid live route signals even though they are
    // accounted separately from fixed/capped projections.
    assert(is_primary_growth_engine("折桠", "乌萨斯"));
    assert(!is_primary_growth_engine("雪猎", "谢拉格"));
    assert(is_primary_growth_engine("佩佩", "萨尔贡"));
    assert(!is_primary_growth_engine("佩佩", "炎"));
    assert(is_primary_growth_engine("复奏", "莱塔尼亚"));
    assert(is_primary_growth_engine("涤火杰西卡", "维多利亚"));
    assert(is_primary_growth_engine("流明", "伊比利亚"));
    assert(is_primary_growth_engine("流明", "聚合"));
    assert(!is_primary_growth_engine("流明", "谢拉格"));
    assert(is_primary_growth_engine("夜莺", "聚合"));
    assert(is_primary_growth_engine("夜莺", "协防干员"));
    assert(!is_primary_growth_engine("夜莺", "伊比利亚"));
    assert(fielded_preparation_end_growth("折光", "莱塔尼亚", false) == 4);
    assert(fielded_preparation_end_growth("折光", "莱塔尼亚", true) == 8);
    assert(fielded_preparation_end_growth("地灵", "莱塔尼亚", false) == 0);
    assert(fielded_preparation_end_growth("复奏", "莱塔尼亚", true) == 0);
    assert(fielded_preparation_end_growth("折光", "伊比利亚", false) == 0);
    const ReplacementMember fog { "折光", PlacementRole::Ranged, { "莱塔尼亚" }, 1120 };
    auto second_fog = fog;
    second_fog.repeated_body_value = 240 + 4 * 4 * 100;
    const std::vector<ReplacementMember> one_fog { fog };
    const std::vector<ReplacementMember> two_fogs { fog, second_fog };
    assert(replacement_primary_members(two_fogs, "莱塔尼亚") == 1);
    assert(replacement_lineup_value(two_fogs, "莱塔尼亚") > replacement_lineup_value(one_fog, "莱塔尼亚"));
    const auto nightingale_unknown = project_primary_growth("聚合", 11, 14, true, { { "夜莺", true } });
    assert(nightingale_unknown.unmodeled_sources == 1);
    assert(nightingale_unknown.population_phase_additions_if_unchanged == 0);
    assert(
        project_primary_growth("协防干员", 11, 14, true, { { "夜莺", false, true, 10 } })
            .population_phase_additions_if_unchanged == 27);
    assert(
        project_primary_growth("聚合", 11, 14, true, { { "夜莺", true, true, 10 } })
            .population_phase_additions_if_unchanged == 54);
    assert(
        project_primary_growth("聚合", 11, 14, false, { { "夜莺", true, true, 10 } })
            .population_phase_additions_if_unchanged == 0);
    const auto lumen_unknown = project_primary_growth("伊比利亚", 11, 14, true, { { "流明", false } });
    assert(lumen_unknown.engine_names == std::vector<std::string> { "流明" });
    assert(lumen_unknown.population_phase_additions_if_unchanged == 0 && lumen_unknown.unmodeled_sources == 1);
    assert(
        project_primary_growth("伊比利亚", 11, 14, true, { { "流明", false, true, 8 } })
            .population_phase_additions_if_unchanged == 24);
    assert(
        project_primary_growth("聚合", 11, 14, true, { { "流明", true, true, 8 } })
            .population_phase_additions_if_unchanged == 48);
    assert(
        project_primary_growth("伊比利亚", 11, 14, true, { { "流明", true, false, 8 } })
            .population_phase_additions_if_unchanged == 0);
    assert(
        project_primary_growth("伊比利亚", 14, 14, true, { { "流明", true, true, 8 } })
            .population_phase_additions_if_unchanged == 0);
    assert(is_primary_growth_engine("罗比菈塔", "助力"));
    assert(!is_primary_growth_engine("罗比菈塔", "维多利亚"));
    assert(growth_profiles().at("罗比菈塔").phase == GrowthPhase::PreparationEnd);
    assert(growth_profiles().at("涤火杰西卡").normal_gain == 2);
    assert(is_front_growth_target("塞雷娅", "罗比菈塔", "坚守"));
    // A printed per-member gain is a real engine signal, but without the
    // observed eligible population it must not invent a fixed layer yield.
    // R9 Victoria field: each tier counts once. Vina enters from the bench as tier V.
    const std::map<std::string, std::vector<std::string>> victoria_pacts { { "慕斯", { "维多利亚" } },
                                                                           { "Miss.Christine", { "维多利亚" } },
                                                                           { "凯瑟琳", { "维多利亚" } },
                                                                           { "哈洛德", { "维多利亚" } },
                                                                           { "水灯心", { "维多利亚" } },
                                                                           { "涤火杰西卡", { "维多利亚" } },
                                                                           { "维娜·维多利亚", { "维多利亚", "奇迹" } },
                                                                           { "空弦", {} } };
    std::vector<RosterUnit> vina_lineup { { "慕斯", true },   { "Miss.Christine", true }, { "凯瑟琳", true },
                                             { "哈洛德", true }, { "水灯心", true },         { "涤火杰西卡", true },
                                             { "空弦", true },   { "维娜·维多利亚", false } };
    assert(victoria_tier_population(vina_lineup, victoria_pacts) == 4);
    vina_lineup.back().deployed = true;
    vina_lineup[vina_lineup.size() - 2].deployed = false;
    const auto five_victoria_tiers = victoria_tier_population(vina_lineup, victoria_pacts);
    assert(five_victoria_tiers == 5 && is_primary_growth_engine("维娜·维多利亚", "维多利亚"));
    assert(
        project_primary_growth("维多利亚", 9, 9, true, { { "维娜·维多利亚", false, true, five_victoria_tiers } })
            .population_phase_additions_if_unchanged == 10);
    assert(
        project_primary_growth("奇迹", 9, 9, true, { { "维娜·维多利亚", true, true, five_victoria_tiers } })
            .population_phase_additions_if_unchanged == 20);
    assert(
        project_primary_growth("维多利亚", 9, 14, true, { { "维娜·维多利亚", false, false, five_victoria_tiers } })
            .population_phase_additions_if_unchanged == 0);
    vina_lineup.push_back({ "未识别干员", true });
    assert(!victoria_tier_population(vina_lineup, victoria_pacts));
    assert(is_primary_growth_engine("焰尾", "卡西米尔"));
    assert(
        project_primary_growth("卡西米尔", 10, 14, true, { { "焰尾", false, true, 9 } })
            .population_phase_additions_if_unchanged == 45);
    assert(
        project_primary_growth("卡西米尔", 10, 14, true, { { "焰尾", true, true, 9 } })
            .population_phase_additions_if_unchanged == 90);
    assert(
        project_primary_growth("卡西米尔", 10, 14, true, { { "焰尾", true, false, 9 } })
            .population_phase_additions_if_unchanged == 0);
    const auto sonia_unknown = project_primary_growth("卡西米尔", 10, 14, true, { { "焰尾", false } });
    assert(sonia_unknown.unmodeled_sources == 1 && sonia_unknown.population_phase_additions_if_unchanged == 0);

    const auto population_unknown = project_primary_growth("维多利亚", 7, 14, true, { { "涤火杰西卡", false } });
    assert(
        population_unknown.unmodeled_sources == 1 && population_unknown.fixed_phase_additions == 0 &&
        population_unknown.conditional_preparation_cap_additions == 0);
    const auto equipped_population =
        project_primary_growth("维多利亚", 7, 14, true, { { "涤火杰西卡", false, true, 3 } });
    assert(
        equipped_population.population_phase_additions_if_unchanged == 48 &&
        equipped_population.fixed_phase_additions == 0 && equipped_population.unmodeled_sources == 0);
    assert(
        project_primary_growth("维多利亚", 7, 14, true, { { "涤火杰西卡", true, true, 3 } })
            .population_phase_additions_if_unchanged == 96);
    assert(
        project_primary_growth("维多利亚", 7, 14, true, { { "涤火杰西卡", false, true, 0 } })
            .population_phase_additions_if_unchanged == 0);
    assert(
        project_primary_growth("维多利亚", 7, 14, false, { { "涤火杰西卡", true, true, 3 } })
            .population_phase_additions_if_unchanged == 0);
    assert(
        project_primary_growth("维多利亚", 7, 14, true, { { "涤火杰西卡", true, false, 3 } })
            .population_phase_additions_if_unchanged == 0);
    assert(
        project_primary_growth("坚守", 7, 14, true, { { "罗比菈塔", false, true, row_populations->at("罗比菈塔") } })
            .population_phase_additions_if_unchanged == 80);
    assert(!project_primary_growth("坚守", 7, 14, true, { { "罗比菈塔", false, true, -1 } }).valid);
    assert(is_redeployment_growth_engine("砾", { "卡西米尔" }, false));
    assert(is_redeployment_growth_engine("砾", { "不屈" }, true));
    assert(is_redeployment_growth_engine("瑕光", { "卡西米尔" }, false));
    assert(!is_redeployment_growth_engine("幽灵鲨", { "阿戈尔" }, false));
    assert(!is_redeployment_growth_engine("远牙", { "卡西米尔", "精准" }, true));
    assert(!is_redeployment_growth_engine("砾", { "炎" }, false));
    assert(is_primary_growth_engine("风絮", "炎"));
    assert(is_primary_growth_engine("夕", "炎"));
    assert(is_primary_growth_engine("安洁莉娜", "叙拉古"));
    const auto purchased_growth = project_primary_growth("炎", 13, 14, true, { { "风絮", false }, { "夕", true } });
    assert(purchased_growth.fixed_phase_additions == 0 && purchased_growth.conditional_cap_additions == 0);
    assert(purchased_growth.conditional_preparation_cap_additions == (16 + 48) * 2);
    assert(
        project_primary_growth("叙拉古", 13, 14, true, { { "安洁莉娜", false } })
            .conditional_preparation_cap_additions == 16);
    assert(
        project_primary_growth("奇迹", 13, 14, true, { { "安洁莉娜", false } }).conditional_preparation_cap_additions ==
        8);
    assert(
        project_primary_growth("奇迹", 13, 14, true, { { "安洁莉娜", true } }).conditional_preparation_cap_additions ==
        16);
    assert(project_primary_growth("远见", 13, 14, true, { { "空弦", false } }).fixed_phase_additions == 3);
    assert(project_primary_growth("远见", 13, 14, true, { { "渡桥", false } }).fixed_phase_additions == 4);
    assert(project_primary_growth("远见", 13, 14, true, { { "寒檀", false } }).fixed_phase_additions == 9);
    assert(project_primary_growth("远见", 14, 14, true, { { "空弦", false } }).fixed_phase_additions == 0);
    assert(project_primary_growth("远见", 13, 14, true, { { "空弦", false, false } }).fixed_phase_additions == 0);
    assert(is_primary_growth_engine("旅骨", "伊比利亚"));
    assert(is_primary_growth_engine("旅骨", "精准"));
    assert(is_primary_growth_engine("棘刺", "伊比利亚"));
    assert(is_primary_output_candidate("蓝毒", "伊比利亚"));
    assert(is_front_growth_target("旅骨", "初雪", "谢拉格"));
    const auto sale_growth = project_primary_growth("伊比利亚", 13, 14, true, { { "棘刺", true } });
    assert(sale_growth.sale_price_sources == 1 && sale_growth.fixed_phase_additions == 0);
    assert(sale_growth.conditional_cap_additions == 0 && sale_growth.conditional_preparation_cap_additions == 48);
    const auto front_sale_growth = project_primary_growth("伊比利亚", 7, 14, true, { { "旅骨", false } });
    assert(front_sale_growth.sale_price_sources == 1 && front_sale_growth.unmodeled_sources == 1);
    assert(
        front_sale_growth.fixed_phase_additions == 0 && front_sale_growth.conditional_preparation_cap_additions == 0);
    assert(
        project_primary_growth("伊比利亚", 13, 14, false, { { "棘刺", true } }).conditional_preparation_cap_additions ==
        0);
    assert(project_primary_growth("伊比利亚", 13, 14, true, { { "棘刺", true, false } }).sale_price_sources == 0);
    const auto bench_refresh_growth = project_primary_growth("莱塔尼亚", 8, 14, true, { { "复奏", false, false } });
    assert(
        bench_refresh_growth.conditional_cap_additions == 0 &&
        bench_refresh_growth.conditional_preparation_cap_additions == 14);
    assert(
        project_primary_growth("莱塔尼亚", 8, 14, false, { { "复奏", true, false } })
            .conditional_preparation_cap_additions == 0);
    assert(project_primary_growth("莱塔尼亚", 8, 14, true, { { "折光", false, false } }).fixed_phase_additions == 0);
    assert(project_primary_growth("莱塔尼亚", 8, 14, true, { { "星源", false, false } }).unmodeled_sources == 1);
    const auto pepe_growth = project_primary_growth("萨尔贡", 8, 14, true, { { "佩佩", false } });
    assert(pepe_growth.conditional_cap_additions == 54 && pepe_growth.unmodeled_sources == 1);
    assert(project_primary_growth("萨尔贡", 8, 14, false, { { "佩佩", true } }).conditional_cap_additions == 0);
    const auto harmony_roles = assess_primary_roles("萨尔贡", { "魔王" }, catalog);
    assert(harmony_roles.growth_engine_owned == 1 && harmony_roles.output_owned == 0);
    const auto fixed_growth = project_primary_growth("维多利亚", 7, 14, true, { { "慕斯", true } });
    assert(fixed_growth.valid && fixed_growth.preparation_ends == 8 && fixed_growth.fixed_phase_additions == 16);
    const auto freezing_growth = project_primary_growth("谢拉格", 7, 14, true, { { "圣聆初雪", true } });
    assert(freezing_growth.fixed_phase_additions == 0 && freezing_growth.conditional_cap_additions == 336);
    assert(project_primary_growth("谢拉格", 7, 14, false, { { "圣聆初雪", true } }).conditional_cap_additions == 0);
    const auto conversion_growth =
        project_primary_growth("乌萨斯", 7, 14, true, { { "折桠", true }, { "烈夏", true } });
    assert(
        conversion_growth.fixed_phase_additions == 0 && conversion_growth.conversion_sources == 1 &&
        conversion_growth.temporary_sources == 1);
    assert(conversion_growth.ursus_cycle.opening_temporary_layers == 8);
    assert(conversion_growth.ursus_cycle.conversion_capacity == 4);
    assert(conversion_growth.ursus_converted_opening_layers_if_unchanged == 28);
    const auto combined_conversion = project_primary_growth(
        "乌萨斯",
        13,
        14,
        true,
        { { "折桠", false }, { "烈夏", true }, { "乌啾", true, true, 4 } });
    assert(combined_conversion.ursus_cycle.conversion_capacity == 10);
    assert(combined_conversion.ursus_converted_opening_layers_if_unchanged == 8);
    const std::vector<GrowthSource> ursus_conversion_field {
        { "烈夏", true },
        { "折桠", false },
        { "乌啾", true, true, 6 },
        { "塔露拉", false },
    };
    const auto six_distinct = assess_ursus_layer_cycle(ursus_conversion_field, 6);
    assert(six_distinct.minimum_temporary_layers_per_qualifying_defeat == 6);
    assert(six_distinct.conversion_capacity == 14 && six_distinct.converted_from_opening == 8);
    assert(six_distinct.converted_with_one_qualifying_defeat == 14);
    const auto six_bodies_five_distinct = assess_ursus_layer_cycle(ursus_conversion_field, 5);
    assert(six_bodies_five_distinct.conversion_capacity == 14);
    assert(six_bodies_five_distinct.minimum_temporary_layers_per_qualifying_defeat == 4);
    assert(six_bodies_five_distinct.converted_with_one_qualifying_defeat == 12);
    assert(assess_ursus_layer_cycle(ursus_conversion_field).converted_with_one_qualifying_defeat == 12);
    auto elite_talulah = ursus_conversion_field;
    elite_talulah.back().elite = true;
    assert(assess_ursus_layer_cycle(elite_talulah, 5).minimum_temporary_layers_per_qualifying_defeat == 6);
    assert(assess_ursus_layer_cycle(elite_talulah, 6).minimum_temporary_layers_per_qualifying_defeat == 8);
    elite_talulah.back().deployed = false;
    assert(assess_ursus_layer_cycle(elite_talulah, 5).minimum_temporary_layers_per_qualifying_defeat == 2);
    assert(assess_ursus_layer_cycle(elite_talulah, 6).minimum_temporary_layers_per_qualifying_defeat == 4);
    const auto one_defeat_forecast = project_primary_growth("乌萨斯", 13, 14, true, ursus_conversion_field, 6);
    assert(one_defeat_forecast.ursus_converted_opening_layers_if_unchanged == 8);
    assert(one_defeat_forecast.ursus_cycle.converted_with_one_qualifying_defeat == 14);
    // N12 round 11 leaked, but its HUD fell from 185 in battle to 95 on
    // the next preparation. Six Ursi and elite Papyrus can still make use
    // of more temporary layers than either opening-only lineup predicts.
    const int observed_surplus = observed_ursus_expiring_layers(62, 185, 95);
    assert(observed_surplus == 90);
    const auto papyrus_only = assess_ursus_layer_cycle({ { "乌啾", true, true, 6 } }, 6);
    const auto papyrus_and_akafuyu = assess_ursus_layer_cycle({ { "乌啾", true, true, 6 }, { "折桠", false } }, 6);
    assert(ursus_conversion_scenario(papyrus_only, observed_surplus, false) == 12);
    assert(ursus_conversion_scenario(papyrus_and_akafuyu, observed_surplus, false) == 14);
    assert(ursus_conversion_scenario(papyrus_and_akafuyu, 0, false) == 0);
    assert(ursus_conversion_scenario(six_distinct, 3, false) == 8);
    assert(ursus_conversion_scenario(six_distinct, 3, true) == 14);
    assert(observed_ursus_expiring_layers(62, 185, 50) == 0);
    assert(observed_ursus_expiring_layers(62, 95, 95) == 0);
    assert(observed_ursus_expiring_layers(62, 1000, 95) == 0);
    const std::vector<GrowthSource> unknown_conversion { { "烈夏", false }, { "乌啾", true } };
    const auto unknown_ursus = project_primary_growth("乌萨斯", 13, 14, true, unknown_conversion);
    assert(
        unknown_ursus.ursus_cycle.conversion_population_unknown &&
        unknown_ursus.ursus_converted_opening_layers_if_unchanged == 0);
    assert(
        project_primary_growth("乌萨斯", 13, 14, false, unknown_conversion).ursus_cycle.opening_temporary_layers == 0);
    assert(
        project_primary_growth("乌萨斯", 14, 14, true, { { "烈夏", false }, { "折桠", false } })
            .ursus_converted_opening_layers_if_unchanged == 0);
    assert(assess_ursus_layer_cycle({ { "烈夏", true }, { "折桠", true, false } }).converted_from_opening == 0);
    assert(!project_primary_growth("谢拉格", 15, 14, true, {}).valid);
    assert(!project_primary_growth("谢拉格", 7, 14, true, { { "圣聆初雪", false }, { "圣聆初雪", true } }).valid);
    auto search_layout = layout_case;
    for (auto& unit : search_layout) {
        unit.placement_cells = legal_cells;
    }
    search_layout[0].cell = { 2, 0 };
    search_layout[1].cell = { 2, 3 };
    const auto proposal = propose_deployment(search_layout, route_cases, legal_cells);
    assert(proposal.input_complete && proposal.found && proposal.evaluations > 1);
    assert(proposal.improved && proposal.score_improvement > 0);
    auto no_healer_layout = search_layout;
    std::erase_if(no_healer_layout, [](const auto& unit) { return unit.healer; });
    const auto partial_layout_proposal = propose_deployment(no_healer_layout, route_cases, legal_cells);
    assert(
        partial_layout_proposal.input_complete && partial_layout_proposal.improved && !partial_layout_proposal.found &&
        partial_layout_proposal.score_improvement > 0);
    auto fixed_layout = search_layout;
    for (auto& unit : fixed_layout) {
        unit.movable = false;
    }
    const auto fixed_proposal = propose_deployment(fixed_layout, route_cases, legal_cells);
    assert(fixed_proposal.input_complete && !fixed_proposal.improved);
    auto unsupported_guard = layout_case.front();
    unsupported_guard.cell = { 4, 1 };
    unsupported_guard.placement_cells = { { 4, 1 }, { 4, 0 } };
    const auto early_blocker = propose_deployment({ unsupported_guard }, { route_cases.front() }, legal_cells);
    assert(early_blocker.input_complete && early_blocker.improved && !early_blocker.found);
    assert(early_blocker.unblocked_lanes_improvement == 1 && early_blocker.units.front().cell == BoardCell(4, 0));
    // Missing both healer and ranged support is no reason to leave the
    // enemy road open, even for a very large spatial preference elsewhere.
    const auto keep_road =
        propose_deployment(early_blocker.units, { route_cases.front() }, legal_cells, 4000, [](const auto& units) {
            return units.front().cell == BoardCell(4, 1) ? 1'000'000 : 0;
        });
    assert(keep_road.input_complete && !keep_road.improved && keep_road.units.front().cell == BoardCell(4, 0));
    assert(review_deployment(proposal.units, route_cases, legal_cells).static_constraints_met);
    const auto combat_first =
        propose_deployment(search_layout, route_cases, legal_cells, 20'000, [](const auto& units) {
            return units.front().cell == BoardCell { 2, 0 } ? 100'000 : 0;
        });
    assert(combat_first.input_complete && combat_first.found && combat_first.score_improvement > 0);
    auto trait_only_layout = proposal.units;
    const auto spare_cell = std::find_if(legal_cells.begin(), legal_cells.end(), [&](const auto& cell) {
        return std::none_of(trait_only_layout.begin(), trait_only_layout.end(), [&](const auto& unit) {
            return unit.cell == cell;
        });
    });
    assert(spare_cell != legal_cells.end());
    DeploymentUnit helper_turn;
    helper_turn.id = "helper-turn";
    helper_turn.cell = *spare_cell;
    helper_turn.placement_cells = { *spare_cell };
    trait_only_layout.push_back(helper_turn);
    const auto trait_only =
        propose_deployment(trait_only_layout, route_cases, legal_cells, 4000, [](const auto& units) {
            return units.back().facing == 'N' ? 600 : 0;
        });
    assert(
        trait_only.found && trait_only.improved && trait_only.score_improvement == 0 &&
        trait_only.preference_improvement == 600);
    const auto trait_sequence = sequence_deployment(trait_only_layout, trait_only.units);
    assert(deployment_change_worth_input(trait_only, trait_sequence));
    const auto engagement_only = [](const auto& units) {
        return units.back().facing == 'E' ? 3000 : 0;
    };
    const auto rest_pair = [](const auto& units) {
        return units.back().facing == 'N' ? 1200 : 0;
    };
    const auto preparation_pair =
        propose_deployment(trait_only_layout, route_cases, legal_cells, 4000, engagement_only, {}, {}, rest_pair);
    assert(preparation_pair.found && preparation_pair.improved && preparation_pair.units.back().facing == 'N');
    assert(preparation_pair.preparation_growth_preference_improvement == 1200);
    assert(deployment_change_worth_input(
        preparation_pair,
        sequence_deployment(trait_only_layout, preparation_pair.units)));
    const auto pressured_pair = [&](const auto& units, const auto& growth) {
        return propose_deployment(
            units,
            route_cases,
            legal_cells,
            4000,
            engagement_only,
            {},
            {},
            growth,
            1,
            {},
            true,
            {},
            {},
            true);
    };
    const auto growth_tie = pressured_pair(trait_only_layout, rest_pair);
    assert(growth_tie.units.back().facing == 'N' && growth_tie.preparation_growth_preference_improvement == 1200);

    const std::vector<BoardCell> contact_cells { { 4, 0 }, { 2, 0 } };
    const std::vector<DeploymentLane> contact_lane { { "contact", { { 6, 0 }, { 5, 0 }, { 4, 0 }, { 3, 0 } }, 0 } };
    DeploymentUnit fixed_contact { .id = "first-block",
                                   .cell = { 4, 0 },
                                   .block_count = 3,
                                   .frontline = true,
                                   .placement_cells = { { 4, 0 } },
                                   .movable = false };
    DeploymentUnit contested_attacker { .id = "growth-and-damage",
                                        .cell = { 2, 0 },
                                        .damage_output = true,
                                        .range_known = true,
                                        .local_range = { { 2, 0 } },
                                        .placement_cells = { { 2, 0 } },
                                        .basic_attack_weight = 900 };
    const auto keep_damage = propose_deployment(
        { fixed_contact, contested_attacker },
        contact_lane,
        contact_cells,
        40,
        {},
        {},
        {},
        rest_pair,
        1,
        {},
        true,
        {},
        {},
        true);
    assert(keep_damage.input_complete && keep_damage.units.back().facing == 'E');
    const auto boss_instead = propose_deployment(
        trait_only_layout,
        route_cases,
        legal_cells,
        4000,
        engagement_only,
        { { 3, 1 } },
        {},
        rest_pair);
    assert(boss_instead.preparation_growth_preference_improvement == 0);
    {
        const std::vector<DeploymentLane> lanes { { "boss-map-lane", { { 3, 0 }, { 2, 0 }, { 1, 0 } } } };
        DeploymentUnit first { .id = "first",
                               .cell = { 4, 1 },
                               .damage_output = true,
                               .range_known = true,
                               .local_range = { { 2, 0 } },
                               .placement_cells = { { 4, 1 } },
                               .movable = false,
                               .basic_attack_weight = 240 };
        auto second = first;
        second.id = "second";
        second.cell = { 4, 2 };
        second.placement_cells = { { 4, 2 }, { 4, 4 } };
        second.movable = true;
        const std::vector<DeploymentUnit> formation { first, second };
        const std::vector<BoardCell> legal { { 2, 0 }, { 4, 1 }, { 4, 2 }, { 4, 4 } };
        const std::vector<BoardCell> boss { { 6, 1 }, { 6, 2 }, { 6, 4 } };
        const auto plan = [&](const auto& target, bool splash) {
            return propose_deployment(
                formation,
                lanes,
                legal,
                128,
                {},
                target,
                {},
                {},
                1,
                {},
                false,
                {},
                {},
                false,
                splash);
        };
        const auto unaffected = plan(boss, false);
        assert(unaffected.input_complete && unaffected.units.back().cell == second.cell);
        const auto dispersed = plan(boss, true);
        assert(dispersed.input_complete && dispersed.units.back().cell == BoardCell(4, 4));
        assert(dispersed.boss_coverage_improvement == 0 && dispersed.boss_sustained_attack_improvement > 0);
        assert(dispersed.boss_splash_exposure_after * 2 == dispersed.boss_splash_exposure_before);
        assert(deployment_change_worth_input(dispersed, sequence_deployment(formation, dispersed.units)));
        const std::vector<BoardCell> limited_boss { { 6, 1 }, { 6, 2 } };
        const auto keep_contact = plan(limited_boss, true);
        assert(keep_contact.input_complete && keep_contact.units.back().cell == second.cell);
    }
    {
        const std::vector<BoardCell> cells { { 2, 0 }, { 1, 2 }, { 2, 2 }, { 4, 2 } };
        const std::vector<DeploymentLane> lanes { { "boss-map-lane", { { 3, 0 }, { 2, 0 }, { 1, 0 } }, 0, 1 } };
        DeploymentUnit blocker { .id = "blocker", .cell = { 2, 0 }, .block_count = 3, .frontline = true };
        blocker.placement_cells = { blocker.cell };
        blocker.movable = false;
        DeploymentUnit blaze { .id = "烛煌",
                               .cell = { 4, 2 },
                               .facing = 'W',
                               .damage_output = true,
                               .range_known = true };
        const auto stats = season_combat_stats(blaze.id, true);
        const auto skill = conditional_skill_attack_window(blaze.id, true, 30);
        assert(stats && skill.possible);
        blaze.local_range.assign(stats->basic_range.begin(), stats->basic_range.end());
        blaze.placement_cells = { blaze.cell };
        blaze.boss_skill_attack_range.assign(skill.attack_range.begin(), skill.attack_range.end());
        blaze.boss_skill_attack_uptime_percent = static_cast<int>(skill.active_seconds * 100 / 30);
        DeploymentUnit shu { .id = "黍", .cell = { 1, 2 }, .block_count = 3, .frontline = true };
        shu.placement_cells = { { 1, 2 }, { 2, 2 } };
        const auto heal = season_default_skill(shu.id, true);
        assert(heal && !heal->declared_range.empty());
        shu.boss_skill_healing_range.assign(heal->declared_range.begin(), heal->declared_range.end());
        const std::vector<DeploymentUnit> formation { blocker, blaze, shu };
        const std::vector<BoardCell> boss { { 8, 2 } };
        const auto plan = propose_deployment(formation, lanes, cells, 1000, {}, boss);
        assert(plan.units[1].facing == 'E' && plan.units[2].cell == BoardCell(2, 2));
        assert(plan.boss_estimated_attack_improvement > 0 && plan.boss_supported_attack_improvement > 0);
        assert(stationary_boss_attackers(plan.units, boss) == 0);
        assert(deployment_change_worth_input(plan, sequence_deployment(formation, plan.units)));
    }
    const auto retain_route = propose_deployment(
        early_blocker.units,
        { route_cases.front() },
        legal_cells,
        4000,
        {},
        {},
        {},
        [](const auto& units) { return units.front().cell == BoardCell(4, 1) ? 1'000'000 : 0; });
    assert(!retain_route.improved && retain_route.units.front().cell == BoardCell(4, 0));
    DeploymentUnit strong_blocker = unsupported_guard;
    strong_blocker.id = "折桠";
    strong_blocker.cell = { 4, 0 };
    strong_blocker.block_count = 3;
    strong_blocker.placement_cells = { { 3, 0 }, { 4, 0 } };
    DeploymentUnit weak_blocker = strong_blocker;
    weak_blocker.id = "secondary";
    weak_blocker.cell = { 3, 0 };
    weak_blocker.block_count = 1;
    const auto frontline_first = propose_deployment(
        { strong_blocker, weak_blocker },
        { route_cases.front() },
        legal_cells,
        1000,
        [](const auto& units) { return units.front().cell == BoardCell(3, 0) ? 1'000'000 : 0; });
    assert(frontline_first.input_complete && frontline_first.units.front().cell == BoardCell(4, 0));
    DeploymentSequence marginal_move;
    marginal_move.complete = true;
    marginal_move.steps = { { DeploymentStepKind::Move, "ranged", "", { 3, 1 }, { 4, 2 }, 'S' } };
    assert(deployment_preference_input_cost(marginal_move) == 250);
    auto marginal_proposal = trait_only;
    marginal_proposal.preference_improvement = 200;
    assert(!deployment_change_worth_input(marginal_proposal, marginal_move));
    marginal_proposal.preference_improvement = 100;
    assert(!deployment_change_worth_input(marginal_proposal, marginal_move));
    marginal_proposal.preference_improvement = 600;
    assert(deployment_change_worth_input(marginal_proposal, marginal_move));
    marginal_move.steps.front().kind = DeploymentStepKind::Swap;
    marginal_move.steps.front().displaced = "healer";
    marginal_move.steps.push_back({ DeploymentStepKind::Face, "healer", "", { 3, 1 }, { 3, 1 }, 'S' });
    assert(deployment_preference_input_cost(marginal_move) == 350);
    marginal_proposal.preference_improvement = 0;
    marginal_proposal.gate_guard_lanes_improvement = 1;
    assert(deployment_input_steps_with_facing_repairs(marginal_move) == 2);
    assert(deployment_change_worth_input(marginal_proposal, marginal_move));
    assert(!deployment_change_worth_input(marginal_proposal, marginal_move, 1));
    marginal_proposal.gate_guard_lanes_improvement = 0;
    // N12 m09 R9 lost eight lives in the preceding wave. One supported
    // reserve requiring three inputs must be eligible within the solo budget.
    auto urgent_reserve_move = marginal_move;
    urgent_reserve_move.steps.push_back({ DeploymentStepKind::Face, "guard", "", { 4, 1 }, { 4, 1 }, 'E' });
    marginal_proposal.preference_improvement = 100;
    marginal_proposal.supported_reserve_lanes_improvement = 1;
    assert(!deployment_change_worth_input(marginal_proposal, urgent_reserve_move));
    assert(!deployment_change_worth_input(marginal_proposal, urgent_reserve_move, 2));
    assert(deployment_change_worth_input(marginal_proposal, urgent_reserve_move, 3));
    marginal_proposal.supported_reserve_lanes_improvement = 0;
    assert(!deployment_change_worth_input(marginal_proposal, urgent_reserve_move, 3));
    marginal_proposal.preference_improvement = -5000;
    marginal_proposal.score_improvement = 1000;
    assert(deployment_change_worth_input(marginal_proposal, marginal_move));
    marginal_proposal.score_improvement = 0;
    marginal_proposal.unblocked_lanes_improvement = 1;
    assert(deployment_change_worth_input(marginal_proposal, marginal_move));
    marginal_move.complete = false;
    assert(!deployment_change_worth_input(marginal_proposal, marginal_move));
    assert(!propose_deployment(layout_case, route_cases, legal_cells).input_complete);
    const auto limited = propose_deployment(search_layout, route_cases, legal_cells, 1);
    assert(limited.input_complete && !limited.found && limited.budget_exhausted);
    for (auto& unit : search_layout) {
        unit.placement_cells = { unit.cell };
    }
    const auto immobile = propose_deployment(search_layout, route_cases, legal_cells);
    assert(immobile.input_complete && !immobile.found);
    auto moving = layout_case;
    for (auto& unit : moving) {
        unit.placement_cells = legal_cells;
    }
    auto destinations = moving;
    destinations[0].cell = moving[1].cell;
    destinations[1].cell = moving[2].cell;
    destinations[2].cell = moving[0].cell;
    destinations[3].facing = 'N';
    const auto sequence = sequence_deployment(moving, destinations);
    assert(sequence.complete && !sequence.steps.empty());
    // The Egir executor can resume after an intermediate swap without
    // having read the displaced actor's direction. Move before facing it.
    auto with_unknown_facings = moving;
    with_unknown_facings[0].facing_known = false;
    with_unknown_facings[3].facing_known = false;
    const auto unknown_sequence = sequence_deployment(with_unknown_facings, destinations);
    assert(unknown_sequence.complete && unknown_sequence.steps.front().kind == DeploymentStepKind::Swap);
    for (const auto& step : unknown_sequence.steps) {
        if (step.kind == DeploymentStepKind::Face) {
            const auto final = std::ranges::find(destinations, step.unit, &DeploymentUnit::id);
            assert(final != destinations.end() && step.from == final->cell && step.to == final->cell);
        }
    }
    assert(std::ranges::any_of(unknown_sequence.steps, [&](const auto& step) {
        return step.kind == DeploymentStepKind::Face && step.unit == destinations[3].id && step.facing == 'N';
    }));
    auto protected_moving = moving;
    protected_moving.front().movable = false;
    assert(!sequence_deployment(protected_moving, destinations).complete);
    auto protected_facing = protected_moving;
    protected_facing.front().facing = 'N';
    assert(!sequence_deployment(protected_moving, protected_facing).complete);
    auto simulated = moving;
    for (const auto& step : sequence.steps) {
        auto unit =
            std::find_if(simulated.begin(), simulated.end(), [&](const auto& item) { return item.id == step.unit; });
        assert(unit != simulated.end() && unit->cell == step.from);
        if (step.kind == DeploymentStepKind::Swap) {
            auto other = std::find_if(simulated.begin(), simulated.end(), [&](const auto& item) {
                return item.id == step.displaced;
            });
            assert(other != simulated.end() && other->cell == step.to);
            other->cell = step.from;
        }
        unit->cell = step.to;
        unit->facing = step.facing;
        for (const auto& item : simulated) {
            assert(
                std::find(item.placement_cells.begin(), item.placement_cells.end(), item.cell) !=
                item.placement_cells.end());
            assert(std::count_if(simulated.begin(), simulated.end(), [&](const auto& other) {
                       return other.cell == item.cell;
                   }) == 1);
        }
    }
    for (size_t index = 0; index < simulated.size(); ++index) {
        assert(
            simulated[index].cell == destinations[index].cell && simulated[index].facing == destinations[index].facing);
    }
    assert(!sequence_deployment(moving, destinations, 1).complete);
    auto incomplete_moving = moving;
    incomplete_moving[0].placement_cells.clear();
    assert(!sequence_deployment(incomplete_moving, destinations).complete);
    std::vector<DeploymentUnit> buffer_case {
        { "A", { 0, 0 }, 'E', 0, false, false, false, false, {}, { { 0, 0 }, { 1, 0 } } },
        { "B", { 1, 0 }, 'E', 0, false, false, false, false, {}, { { 1, 0 }, { 2, 0 } } }
    };
    auto buffer_goals = buffer_case;
    buffer_goals[0].cell = { 1, 0 };
    buffer_goals[1].cell = { 2, 0 };
    const auto buffer_sequence = sequence_deployment(buffer_case, buffer_goals);
    assert(buffer_sequence.complete && buffer_sequence.steps[0].unit == "B");
    buffer_case[1].placement_cells = { { 1, 0 } };
    assert(!sequence_deployment(buffer_case, buffer_goals).complete);
    assert(!terrain_layout_model("unknown-map"));
    assert(!terrain_allows_deployment("m05", { 8, 1 }, true));
    assert(terrain_allows_deployment("m05", { 8, 1 }, true, true));
    assert(terrain_allows_deployment("m06", { 7, 1 }, true));
    assert(!terrain_allows_deployment("m05", { -1, 1 }, false, true));
    for (const auto& terrain : BossBoardTerrains) {
        const auto model = terrain_layout_model(std::string(terrain.id), true);
        assert(model && !model->lanes.empty());
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 11; ++col) {
                if (terrain.rows[row][col] == 'R') {
                    assert(!terrain_allows_deployment(std::string(terrain.id), { col, row }, true, true));
                    assert(terrain_allows_deployment(std::string(terrain.id), { col, row }, false, true));
                }
            }
        }
    }
    for (const auto& terrain : BoardTerrains) {
        const auto model = terrain_layout_model(std::string(terrain.id));
        assert(model && !model->lanes.empty() && !model->ground_route.empty());
        for (const auto& cell : model->ground_route) {
            const char tile = terrain.rows[cell.second][cell.first];
            assert(tile == 'G' || tile == 'M');
            assert(std::find(model->buildable.begin(), model->buildable.end(), cell) != model->buildable.end());
        }
        for (const auto& lane : model->lanes) {
            assert(terrain.rows[lane.path.front().second][lane.path.front().first] == 'S');
            assert(terrain.rows[lane.path.back().second][lane.path.back().first] == 'E');
            for (std::size_t index = 1; index < lane.path.size(); ++index) {
                assert(
                    std::abs(lane.path[index].first - lane.path[index - 1].first) +
                        std::abs(lane.path[index].second - lane.path[index - 1].second) ==
                    1);
                const char tile = terrain.rows[lane.path[index].second][lane.path[index].first];
                assert(tile != 'F' && tile != 'R' && tile != 'X' && tile != ' ');
            }
        }
    }
    const auto mire_terrain = terrain_layout_model("m06");
    const auto crate_terrain = terrain_layout_model("m04");
    assert(crate_terrain);
    for (const auto& cell : { BoardCell(3, 1), BoardCell(4, 1), BoardCell(8, 1) }) {
        assert(
            std::find(crate_terrain->buildable.begin(), crate_terrain->buildable.end(), cell) ==
            crate_terrain->buildable.end());
        assert(
            std::find(crate_terrain->ground_route.begin(), crate_terrain->ground_route.end(), cell) ==
            crate_terrain->ground_route.end());
    }
    assert(
        std::find(mire_terrain->ground_route.begin(), mire_terrain->ground_route.end(), BoardCell { 7, 1 }) !=
        mire_terrain->ground_route.end());
    const auto guards = evaluate_formation(
        { { "角峰", true, {} }, { "摆渡人", true, {} }, { "车尔尼", true, {} } },
        catalog,
        requirements,
        { "坚守" });
    assert(guards.complete && guards.advanced_pacts == std::vector<std::string> { "坚守" });
    const auto two_solo_copies =
        evaluate_formation({ { "艾丝黛尔", true, {} }, { "艾丝黛尔", true, {} } }, catalog, requirements, { "独行" });
    assert(two_solo_copies.complete && two_solo_copies.active_pacts.empty());
    const auto harmony = evaluate_formation(
        { { "慕斯", true, {} }, { "Miss.Christine", true, {} }, { "魔王", true, {} } },
        catalog,
        requirements,
        { "维多利亚", "调和" });
    assert(harmony.complete && harmony.distinct_members.at("维多利亚") == 2);
    assert(harmony.activation_members.at("维多利亚") == 3 && harmony.advanced_pacts.empty());
    assert(
        std::find(harmony.active_pacts.begin(), harmony.active_pacts.end(), "维多利亚") != harmony.active_pacts.end());
    const auto high_book_auto = choose_formation_candidates(
        "auto",
        { "浊心斯卡蒂", "乌尔比安", "克莱门莎", "慕斯", "水灯心", "涤火杰西卡" },
        catalog,
        requirements);
    // Both factions have a valid activation set. A newly modeled engine may
    // change their ranking; preserve the functional contract, not an opening
    // faction preference that permanently pins this shared card pool.
    assert(high_book_auto.valid && high_book_auto.operators.size() == 3);
    assert(assess_primary_roles(high_book_auto.core_pact, high_book_auto.operators, catalog).complete());
    std::vector<RosterUnit> chosen_high_book;
    for (const auto& name : high_book_auto.operators) {
        chosen_high_book.push_back({ name, true, {} });
    }
    const auto high_book_formation =
        evaluate_formation(chosen_high_book, catalog, requirements, { high_book_auto.core_pact });
    assert(
        std::find(
            high_book_formation.active_pacts.begin(),
            high_book_formation.active_pacts.end(),
            high_book_auto.core_pact) != high_book_formation.active_pacts.end());
    // An opening Argo preference must yield to the live 3/3 card density when
    // Argo has no activation set but Victoria does.
    const auto live_pivot =
        choose_formation_candidates("auto", { "乌尔比安", "慕斯", "水灯心", "涤火杰西卡" }, catalog, requirements);
    assert(live_pivot.valid && live_pivot.core_pact == "维多利亚");
    const auto hard_argo =
        choose_formation_candidates("阿戈尔", { "乌尔比安", "慕斯", "水灯心", "涤火杰西卡" }, catalog, requirements);
    assert(!hard_argo.valid);
    const auto all_elites = evaluate_formation(
        { { "角峰", true, {}, true }, { "慕斯", true, {}, true }, { "灰喉", false, {}, true } },
        catalog,
        requirements,
        { "绝技" });
    assert(all_elites.complete && all_elites.activation_members.at("绝技") == 2 && all_elites.active_pacts.size() == 1);
    const auto available_pacts = enabled_formation_pacts({ "维多利亚", "炎" }, { "炎", "奇迹" });
    assert(std::find(available_pacts.begin(), available_pacts.end(), "调和") != available_pacts.end());
    assert(std::find(available_pacts.begin(), available_pacts.end(), "炎") == available_pacts.end());
    assert(std::find(available_pacts.begin(), available_pacts.end(), "奇迹") == available_pacts.end());
    assert(std::find(available_pacts.begin(), available_pacts.end(), "阿戈尔") == available_pacts.end());
    const std::vector<RosterUnit> supported_core { { "慕斯", true, {}, false },
                                                   { "Miss.Christine", true, {}, false },
                                                   { "魔王", true, {}, false },
                                                   { "渡桥", false, {}, false },
                                                   { "空弦", false, {}, false } };
    const auto supported_activation = evaluate_formation(supported_core, catalog, requirements, available_pacts);
    assert(supported_activation.complete && supported_activation.activation_members.at("维多利亚") == 3);
    assert(
        std::find(supported_activation.active_pacts.begin(), supported_activation.active_pacts.end(), "远见") !=
        supported_activation.active_pacts.end());
    const auto no_harmony_activation =
        evaluate_formation(supported_core, catalog, requirements, enabled_formation_pacts({ "维多利亚" }, { "调和" }));
    assert(no_harmony_activation.activation_members.at("维多利亚") == 2);
    assert(
        std::find(no_harmony_activation.active_pacts.begin(), no_harmony_activation.active_pacts.end(), "维多利亚") ==
        no_harmony_activation.active_pacts.end());
    assert(!evaluate_formation({ { "角峰", true, {} } }, catalog, requirements, { "绝技" }).complete);
    auto formation = evaluate_formation(roster, catalog, requirements, enabled);
    assert(formation.complete && formation.active_pacts.size() == 2 && formation.amiya_bonus_percent == 0);
    assert(formation.distinct_members.at("迅捷") == 1);
    roster.push_back({ "慕斯", true, {} });
    assert(evaluate_formation(roster, catalog, requirements, enabled).distinct_members.at("维多利亚") == 2);
    roster.back() = { "陨星", true, {} };
    formation = evaluate_formation(roster, catalog, requirements, enabled);
    assert(formation.active_pacts.size() == 3 && formation.amiya_bonus_percent == 20);
    roster[1] = { "凯瑟琳", true, {} };
    formation = evaluate_formation(roster, catalog, requirements, enabled);
    assert(roster.size() == 8 && formation.active_pacts.size() == 4 && formation.amiya_bonus_percent == 30);
    auto with_vision = enabled;
    with_vision.push_back("远见");
    roster.push_back({ "寒檀", false, {} });
    formation = evaluate_formation(roster, catalog, requirements, with_vision);
    assert(formation.active_pacts.size() == 5 && formation.amiya_bonus_percent == 40);
    assert(formation.distinct_members.at("远见") == 2);
    roster.push_back({ "unknown-custom-unit", true, {} });
    assert(!evaluate_formation(roster, catalog, requirements, enabled).amiya_bonus_percent);
    assert(!evaluate_formation(roster, catalog, requirements, {}).amiya_bonus_percent);
    auto incomplete_activation = evaluate_formation(
        { { "角峰", true, {} }, { "unknown-custom-unit", true, {} } },
        catalog,
        requirements,
        { "坚守" });
    assert(!incomplete_activation.complete && incomplete_activation.active_pacts.empty());
    PromotionWindow promotion { 2, 8, 2, 4, true, false };
    auto promotion_plan = plan_promotion(promotion);
    assert(
        promotion_plan && promotion_plan->order == PromotionOrder::UpgradeThenBuyThird &&
        promotion_plan->reward_tier == 4);
    promotion.immediate_promotion_required = true;
    assert(plan_promotion(promotion)->order == PromotionOrder::BuyThird);
    promotion.immediate_promotion_required = false;
    promotion.upgrade_preserves_target_verified = false;
    assert(plan_promotion(promotion)->order == PromotionOrder::BuyThird);
    promotion.upgrade_preserves_target_verified = true;
    promotion.funds = 5;
    assert(plan_promotion(promotion)->reward_tier == 3);
    promotion.funds = 8;
    promotion.shop_level = 5;
    assert(plan_promotion(promotion)->order == PromotionOrder::BuyThird && plan_promotion(promotion)->reward_tier == 6);
    promotion.shop_level = 0;
    assert(!plan_promotion(promotion));
    promotion.shop_level = 2;
    promotion.funds = 1;
    assert(!plan_promotion(promotion));
    assert(promotion_copies_required("普通干员") == 3);
    assert(promotion_copies_required("星极") == 2);
    assert(promotion_copies_required_from_trait("未来干员", "只需两名本干员即可合成精锐") == 2);
    assert(promotion_copies_required_from_trait("未来干员", "需要四张同名干员") == 4);
    assert(promotion_copies_required_from_trait("未来干员", "获得时使盟约层数+2") == 3);
    assert(battle_time_limit_seconds(1, false) == 45);
    assert(battle_time_limit_seconds(5, false) == 55);
    assert(battle_time_limit_seconds(6, false) == 70);
    assert(battle_time_limit_seconds(8, false) == 85);
    assert(battle_time_limit_seconds(10, false) == 95);
    assert(battle_time_limit_seconds(13, false) == 115);
    assert(battle_time_limit_seconds(20, true) == 120);
    assert(battle_time_limit_seconds(0, false) == 0);

    const std::vector<PromotionOption> promotion_options {
        { "普通输出", 3, 0, true },
        { "主输出", 4, 1, true },
        { "被禁用", 4, 2, true },
        { "未核验", 5, 3, false },
    };
    const auto selected_promotion = choose_promotion_option(promotion_options, { "主输出", "叠层手" }, { "被禁用" }, 4);
    assert(
        selected_promotion.found && selected_promotion.option.name == "主输出" && selected_promotion.option.tier == 4);
    const auto no_promotion = choose_promotion_option(promotion_options, {}, { "主输出", "被禁用" }, 5);
    assert(!no_promotion.found);

    assert(can_search_full_bench_shop(12, 1, false, 1, 0, FullBenchShopSearch::InitialProbe));
    assert(!can_search_full_bench_shop(12, 1, false, 1, 1, FullBenchShopSearch::InitialProbe));
    assert(can_search_full_bench_shop(12, 1, false, 1, 1, FullBenchShopSearch::BossPurchase));
    assert(can_search_full_bench_shop(9, 1, false, 1, 3, FullBenchShopSearch::BossPurchase));
    assert(!can_search_full_bench_shop(9, 1, false, 1, 4, FullBenchShopSearch::BossPurchase));
    assert(!can_search_full_bench_shop(3, 1, false, 1, 1, FullBenchShopSearch::BossPurchase));
    assert(can_search_full_bench_shop(4, 1, false, 1, 1, FullBenchShopSearch::BossPurchase));
    assert(!can_search_full_bench_shop(12, -1, false, 1, 1, FullBenchShopSearch::BossPurchase));
    assert(can_search_full_bench_shop(3, -1, true, 1, 1, FullBenchShopSearch::BossPurchase));
    // D6 R13 returned to a full bench with nine expiring gold after fitting two items.
    assert(can_search_full_bench_shop(9, 1, false, 1, 1, FullBenchShopSearch::VerifiedEquipmentOpportunity));
    assert(!can_search_full_bench_shop(9, 1, false, 1, 2, FullBenchShopSearch::VerifiedEquipmentOpportunity));
    assert(!can_search_full_bench_shop(3, 1, false, 1, 1, FullBenchShopSearch::VerifiedEquipmentOpportunity));
    auto economy = choose_economy_action({ 9, 8, 3, 4, 1, 4, 2500, false, false, false, false, true, false });
    assert(economy.action == EconomyAction::UpgradeShop && economy.spend == 4);
    economy = choose_economy_action({ 10, 3, 4, 0, 1, 0, 1500, false, true, false, false, true, false });
    assert(economy.action == EconomyAction::BuyCore);
    economy = choose_economy_action({ 11, 1, 4, 0, 1, 0, 1400, false, false, false, true, false, false });
    assert(economy.action == EconomyAction::BankViaOneCostTrade);
    economy = choose_economy_action({ 11, 1, 4, 0, 1, 0, 500, false, false, false, true, false, true });
    assert(economy.action == EconomyAction::ClearRemainder);
    economy = choose_economy_action({ 12, 2, 4, 0, 1, 2, 1500, false, false, false, false, true, false });
    assert(economy.action == EconomyAction::ClearRemainder);
    economy = choose_economy_action({ 12, 2, 4, 0, 1, 0, 1500, true, false, false, false, false, false });
    assert(economy.action == EconomyAction::PreserveByPact);
    EconomyContext free_refresh {};
    free_refresh.round = 3;
    free_refresh.funds = 0;
    free_refresh.shop_level = 2;
    free_refresh.refresh_cost = 1;
    free_refresh.purchase_deadline_ms = 1200;
    free_refresh.allow_refresh = true;
    free_refresh.free_refreshes = 1;
    economy = choose_economy_action(free_refresh);
    assert(economy.action == EconomyAction::Refresh && economy.spend == 0);
    const auto four_gold = round_balance_retention("band_cannot", 4);
    const auto five_gold = round_balance_retention("band_cannot", 5);
    const auto large_balance = round_balance_retention("band_cannot", 15);
    const auto ordinary_balance = round_balance_retention("band_amiya", 15);
    assert(four_gold && four_gold->carries && four_gold->retained == 4 && four_gold->interest == 0);
    assert(five_gold && five_gold->carries && five_gold->retained == 5 && five_gold->interest == 1);
    assert(large_balance && large_balance->retained == 15 && large_balance->interest == 1);
    assert(
        ordinary_balance && !ordinary_balance->carries && ordinary_balance->retained == 0 &&
        ordinary_balance->interest == 0);
    assert(!round_balance_retention("band_random", 5));
    assert(!round_balance_retention("", 5));
    assert(strategy_defers_opening_income("band_lmlee", 1));
    assert(strategy_defers_opening_income("band_lmlee", 2));
    assert(!strategy_defers_opening_income("band_lmlee", 0));
    assert(!strategy_defers_opening_income("band_lmlee", 3));
    assert(!strategy_defers_opening_income("band_cannot", 1));
    assert(!strategy_defers_opening_income("", 1));
    PreparationPolicy reserve;
    reserve.selected_strategy_id = "band_cannot";
    reserve.primary_pact = "炎";
    reserve.round = 7;
    reserve.economy_scenario_horizon_round = 14;
    reserve.dynamic_decision_mode = true;
    reserve.growth_primary_active_verified = true;
    reserve.deployed_population = 8;
    reserve.last_round_life_loss = 0;
    assert(choose_preparation(reserve, 5, {}, {}).action == PreparationAction::Review);
    reserve.free_refreshes = 1;
    assert(choose_preparation(reserve, 5, {}, {}).free_refresh);
    reserve.free_refreshes = 0;
    reserve.last_round_life_loss = 1;
    assert(choose_preparation(reserve, 5, {}, {}).action == PreparationAction::Refresh);

    // N12 R10: nine of twelve coins for book V left one recruit and no paid refresh budget.
    PreparationPolicy siracusa_refresh_hold;
    siracusa_refresh_hold.selected_strategy_id = "band_fang";
    siracusa_refresh_hold.primary_pact = "叙拉古";
    siracusa_refresh_hold.dynamic_decision_mode = true;
    siracusa_refresh_hold.primary_locked_after_activation = true;
    siracusa_refresh_hold.growth_primary_active_verified = true;
    siracusa_refresh_hold.deployed_population = 8;
    siracusa_refresh_hold.bench_occupied = 8;
    siracusa_refresh_hold.early_board_ready = true;
    siracusa_refresh_hold.current_life = 13;
    siracusa_refresh_hold.last_round_life_loss = 0;
    siracusa_refresh_hold.earlier_round_life_loss = 5;
    siracusa_refresh_hold.round = 10;
    siracusa_refresh_hold.economy_scenario_horizon_round = 14;
    siracusa_refresh_hold.growth_scenario_horizon_round = 14;
    siracusa_refresh_hold.shop_level = 4;
    siracusa_refresh_hold.free_refreshes = 1;
    siracusa_refresh_hold.ordinary_refreshes_this_round = 0;
    siracusa_refresh_hold.observed_pact_layers["叙拉古"] = 42;
    siracusa_refresh_hold.owned["复奏"] = { 1, false, true };
    siracusa_refresh_hold.owned["安洁莉娜"] = { 1, false, true };
    siracusa_refresh_hold.owned["伺夜"] = { 1, false, true };
    siracusa_refresh_hold.owned["忍冬"] = { 1, false, true };
    siracusa_refresh_hold.owned["奥斯塔"] = { 1, true, true };
    siracusa_refresh_hold.owned["拉普兰德"] = { 1, false, true };
    const std::vector<ShopOffer> refresh_hold_offers { { "杰克", 2, 0 },
                                                       { "水月", 3, 1 },
                                                       { "忍冬", 3, 2 },
                                                       { "伊桑", 3, 5 } };
    std::optional<ShopUpgradeHold> refresh_hold;
    assert(!should_upgrade_dynamic_shop(siracusa_refresh_hold, 12, 9, refresh_hold_offers, catalog, &refresh_hold));
    assert(
        refresh_hold && refresh_hold->projected_refresh_layers_current_book == 10 &&
        refresh_hold->projected_refresh_layers_after_upgrade == 4);
    siracusa_refresh_hold.free_refreshes = 0;
    siracusa_refresh_hold.ordinary_refreshes_this_round = 1;
    siracusa_refresh_hold.observed_paid_refresh_price = 2;
    assert(!should_upgrade_dynamic_shop(siracusa_refresh_hold, 12, 9, refresh_hold_offers, catalog, &refresh_hold));
    assert(
        refresh_hold && refresh_hold->projected_refresh_layers_current_book == 6 &&
        refresh_hold->projected_refresh_layers_after_upgrade == 0);
    siracusa_refresh_hold.ordinary_refreshes_this_round = 4;
    should_upgrade_dynamic_shop(siracusa_refresh_hold, 12, 9, refresh_hold_offers, catalog, &refresh_hold);
    assert(!refresh_hold || !refresh_hold->projected_refresh_layers_current_book);
    siracusa_refresh_hold.ordinary_refreshes_this_round = 1;
    siracusa_refresh_hold.observed_pact_layers["叙拉古"] = 999;
    should_upgrade_dynamic_shop(siracusa_refresh_hold, 12, 9, refresh_hold_offers, catalog, &refresh_hold);
    assert(!refresh_hold || !refresh_hold->projected_refresh_layers_current_book);

    PreparationPolicy refresh_growth;
    refresh_growth.selected_strategy_id = "band_dance";
    refresh_growth.primary_pact = "叙拉古";
    refresh_growth.dynamic_decision_mode = true;
    refresh_growth.growth_primary_active_verified = true;
    refresh_growth.deployed_population = 8;
    refresh_growth.round = 11;
    refresh_growth.owned["复奏"] = { 1, false, false };
    refresh_growth.owned["安洁莉娜"] = { 1, true, true };
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    refresh_growth.ordinary_refreshes_this_round = 0;
    const auto first = choose_preparation(refresh_growth, 1, {}, catalog);
    assert(first.action == PreparationAction::Refresh && first.price == 1 && first.expected_refresh_layers == 6);
    {
        // N12 R11: two Reprises work from either area, while one of the
        // two Angelinas is registered on the field.
        auto one_fielded = refresh_growth;
        one_fielded.owned["复奏"] = { 2, false, true };
        one_fielded.owned["安洁莉娜"] = { 2, false, true };
        assert(choose_preparation(one_fielded, 1, {}, catalog).expected_refresh_layers == 4);
        one_fielded.verified_field_copies["安洁莉娜"] = 1;
        assert(choose_preparation(one_fielded, 1, {}, catalog).expected_refresh_layers == 6);
        assert(set_owned_form_counts(one_fielded.owned["安洁莉娜"], { 1, 1 }));
        assert(choose_preparation(one_fielded, 1, {}, catalog).expected_refresh_layers == 6);
        one_fielded.verified_field_copies["安洁莉娜"] = 3;
        assert(choose_preparation(one_fielded, 1, {}, catalog).expected_refresh_layers == 4);
    }
    {
        auto ready = refresh_growth;
        ready.ordinary_refreshes_this_round = 4;
        assert(project_current_refresh_growth_at_ready(ready) == 16);
        ready.owned["安洁莉娜"].deployed = false;
        assert(project_current_refresh_growth_at_ready(ready) == 0);
        ready.owned["安洁莉娜"].deployed = true;
        ready.observed_pact_layers["叙拉古"] = 995;
        assert(project_current_refresh_growth_at_ready(ready) == 4);
        ready.ordinary_refreshes_this_round.reset();
        assert(project_current_refresh_growth_at_ready(ready) == 0);
    }
    {
        auto inactive = refresh_growth;
        inactive.growth_primary_active_verified = false;
        assert(project_first_refresh_layers_after_activation(inactive) == 2);
        inactive.ordinary_refreshes_this_round = 1;
        assert(project_first_refresh_layers_after_activation(inactive) == 0);
        inactive.ordinary_refreshes_this_round.reset();
        assert(project_first_refresh_layers_after_activation(inactive) == 0);

        const std::vector<ReplacementMember> before_first_refresh {
            { "奥斯塔", PlacementRole::Ranged, { "叙拉古" }, 200, 430, 380, true },
            { "拉普兰德", PlacementRole::Ranged, { "叙拉古" }, 200, 520, 380, true },
            { "野鬃", PlacementRole::Ranged, { "卡西米尔" }, 200, 610, 380, true },
        };
        const ReplacementMember reprise { "复奏", PlacementRole::Ranged, { "叙拉古", "莱塔尼亚" }, 600 };
        const ReplacementMember unrelated { "旅骨", PlacementRole::Ranged, {}, 1200 };
        const auto before_refresh = choose_replacement(
            "叙拉古",
            before_first_refresh,
            { unrelated, reprise },
            {},
            body_value,
            {},
            {},
            {},
            {},
            {},
            {},
            true);
        assert(before_refresh.found && before_refresh.incoming == "复奏" && before_refresh.outgoing == "野鬃");
        assert(!choose_replacement(
                    "叙拉古",
                    before_first_refresh,
                    { unrelated },
                    {},
                    body_value,
                    {},
                    {},
                    {},
                    {},
                    {},
                    {},
                    true)
                    .found);
    }
    refresh_growth.ordinary_refreshes_this_round = 3;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).expected_refresh_layers == 4);
    refresh_growth.ordinary_refreshes_this_round = 4;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    refresh_growth.ordinary_refreshes_this_round = 0;
    refresh_growth.owned["安洁莉娜"].deployed = false;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).expected_refresh_layers == 2);
    // The first refresh with two initial Reprise copies gives four layers,
    // including the copy on the bench. The later refresh gives none.
    refresh_growth.owned["复奏"] = { 2, false, true };
    const auto duplicate_growth = choose_preparation(refresh_growth, 2, {}, catalog);
    assert(duplicate_growth.action == PreparationAction::Refresh && duplicate_growth.expected_refresh_layers == 4);
    refresh_growth.owned["安洁莉娜"] = { 2, false, true };
    assert(choose_preparation(refresh_growth, 1, {}, catalog).expected_refresh_layers == 4);
    refresh_growth.owned["安洁莉娜"] = { 1, true, false };
    refresh_growth.free_refreshes = 1;
    const auto free_growth = choose_preparation(refresh_growth, 0, {}, catalog);
    assert(free_growth.free_refresh && free_growth.expected_refresh_layers == 4);
    refresh_growth.free_refreshes = 0;
    refresh_growth.ordinary_refreshes_this_round = 1;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    refresh_growth.ordinary_refreshes_this_round = 0;
    refresh_growth.owned["复奏"] = { 2, true, false };
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    assert(set_owned_form_counts(refresh_growth.owned.at("复奏"), { 1, 1 }));
    assert(choose_preparation(refresh_growth, 1, {}, catalog).expected_refresh_layers == 6);
    refresh_growth.observed_pact_layers["叙拉古"] = 998;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).expected_refresh_layers == 1);
    refresh_growth.observed_pact_layers["叙拉古"] = 999;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    refresh_growth.observed_pact_layers.clear();
    refresh_growth.selected_strategy_id = "band_cannot";
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);
    refresh_growth.selected_strategy_id = "band_dance";
    refresh_growth.growth_primary_active_verified = false;
    assert(choose_preparation(refresh_growth, 1, {}, catalog).action == PreparationAction::Review);

    const std::vector<StrategyCandidate> strategies {
        { "unclaimed", "Unclaimed", { "莱塔尼亚" }, { "精准" }, { "灵巧" }, { "奥术" }, 1, false },
        { "claimed", "Claimed", { "乌萨斯" }, {}, {}, {}, 50, true },
    };
    auto eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", {}, {}, {}, 3 });
    assert(!eligibility.eligible);
    eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", {}, {}, {}, 1, false, false, true });
    assert(eligibility.eligible);
    eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", { "精准" }, {}, {}, 1, false, false, true });
    assert(!eligibility.eligible);
    auto opening_only = strategies[0];
    opening_only.requires_active_primary_pact = false;
    eligibility = evaluate_strategy_eligibility(opening_only, { "奥术", {}, {}, {}, 3 });
    assert(eligibility.eligible);
    eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", {}, {}, { "莱塔尼亚" }, 3 });
    assert(eligibility.eligible && eligibility.unclaimed_priority);
    eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", { "灵巧" }, {}, { "莱塔尼亚" }, 3 });
    assert(!eligibility.eligible);
    eligibility = evaluate_strategy_eligibility(strategies[0], { "奥术", { "精准" }, {}, { "莱塔尼亚" }, 3 });
    assert(!eligibility.eligible);
    auto gated = strategies[0];
    gated.requires_core_roles = true;
    auto gated_context = StrategyEligibilityContext { "奥术", {}, {}, { "莱塔尼亚" }, 3, false, false };
    assert(!evaluate_strategy_eligibility(gated, gated_context).eligible);
    gated_context.core_layer_operator_verified = true;
    assert(evaluate_strategy_eligibility(gated, gated_context).eligible == false);
    gated_context.damage_carry_verified = true;
    assert(evaluate_strategy_eligibility(gated, gated_context).eligible);
    const auto setup = choose_setup_pacts("阿戈尔", { "灵巧", "突袭" }, { "阿戈尔", "炎" }, { "灵巧" }, { "炎" });
    assert(setup.valid && setup.core_pact == "阿戈尔" && setup.support_pacts.size() == 1);
    assert(!choose_setup_pacts("炎", {}, { "阿戈尔" }, {}, {}).valid);
    const auto chosen = choose_strategy_with_fallback(strategies, { "奥术", {}, {}, { "莱塔尼亚" }, 3 });
    assert(chosen.found && chosen.candidate.id == "unclaimed");
    auto strongly_supported_claimed = strategies;
    strongly_supported_claimed[1].observed_support = 50'000;
    const auto unclaimed_first =
        choose_strategy_with_fallback(strongly_supported_claimed, { "奥术", {}, {}, { "莱塔尼亚", "乌萨斯" }, 3 });
    assert(unclaimed_first.found && unclaimed_first.candidate.id == "unclaimed");
    const auto fallback = choose_strategy_with_fallback(strategies, { "", { "精准" }, {}, { "乌萨斯" }, 3 });
    assert(fallback.found && fallback.candidate.id == "claimed");

    // A roster that activates a new pact later must not inherit the first
    // nonempty modeled list as a permanent external assertion. Withdrawals
    // also remove eligibility without modifying the caller's evidence.
    const StrategyEligibilityContext live_assertions { "奥术", {}, {}, {}, 9 };
    const auto early_context = strategy_context_for_formation(live_assertions, true, { "迅捷" });
    assert(!evaluate_strategy_eligibility(strategies[0], early_context).eligible);
    const auto later_context = strategy_context_for_formation(live_assertions, true, { "莱塔尼亚", "精准" });
    assert(evaluate_strategy_eligibility(strategies[0], later_context).eligible);
    assert(live_assertions.active_pacts.empty());
    const auto withdrawn_context = strategy_context_for_formation(live_assertions, true, {});
    assert(!evaluate_strategy_eligibility(strategies[0], withdrawn_context).eligible);
    const auto incomplete_context = strategy_context_for_formation(live_assertions, false, { "莱塔尼亚" });
    assert(!evaluate_strategy_eligibility(strategies[0], incomplete_context).eligible);
    const auto asserted_context = strategy_context_for_formation(gated_context, true, { "迅捷" });
    assert(asserted_context.active_pacts == gated_context.active_pacts);

    assert(prefer_higher_tier_strategy_refresh("band_support", 4, 4, 0, true));
    assert(prefer_higher_tier_strategy_refresh("band_support", 5, 1, 2, true));
    assert(!prefer_higher_tier_strategy_refresh("band_support", 4, 4, 3, true));
    assert(!prefer_higher_tier_strategy_refresh("band_support", 6, 4, 0, true));
    assert(!prefer_higher_tier_strategy_refresh("band_support", 0, 4, 0, true));
    assert(!prefer_higher_tier_strategy_refresh("band_support", 4, 0, 0, true));
    assert(!prefer_higher_tier_strategy_refresh("band_support", 4, 4, 0, false));
    assert(!prefer_higher_tier_strategy_refresh("band_high", 4, 4, 0, true));
    for (int round = 1; round <= 20; ++round) {
        const bool common_grant = round == 4 || round == 7 || round == 10 || round == 13;
        assert(strategy_grants_preparation_equipment("band_jesica", round) == common_grant);
        assert(strategy_grants_preparation_equipment("band_kjerag2", round) == common_grant);
        assert(strategy_grants_preparation_equipment("band_damaztic", round) == (round % 5 == 0));
        assert(!strategy_grants_preparation_equipment("band_emperor", round));
    }
    assert(!strategy_grants_preparation_equipment("band_damaztic", 0));
    assert(!strategy_grants_preparation_equipment("band_damaztic", 25));
    assert(strategy_grants_preparation_equipment("band_smith", 14));
    assert(!strategy_grants_preparation_equipment("band_smith", 15));
    assert(strategy_grants_preparation_equipment("band_fang", 8));
    assert(!strategy_grants_preparation_equipment("band_fang", 7));

    // Opening selection must act on badge evidence, even when the completed
    // card has a much brighter portrait. Banned cards cannot win this preference.
    std::vector<OpeningStrategyCard> opening_cards {
        { 0, true, true, true, 150 },
        { 1, true, true, false, 40 },
        { 2, false, true, false, 200 },
    };
    assert(choose_opening_strategy_card(opening_cards) == 1);
    assert(choose_opening_strategy_card(opening_cards, false) == 0);
    opening_cards[1].available = false;
    assert(choose_opening_strategy_card(opening_cards) == 0);
    opening_cards.push_back({ 3, true, false, false, 20 });
    assert(choose_opening_strategy_card(opening_cards) == 3);
    opening_cards.push_back({ 4, true, true, false, 10 });
    assert(choose_opening_strategy_card(opening_cards) == 4);
    assert(choose_opening_strategy_card({}) == -1);
    assert(choose_opening_strategy_card({ { 2, true, true, false, 1 }, { 18, true, true, false, 7 } }) == 18);
    assert(choose_opening_strategy_card({ { 2, true, true, false, 1 }, { 18, false, true, false, 7 } }) == 2);
    assert(choose_opening_strategy_card({ { 0, false, true, false, 100 } }) == -1);
    const OpeningStrategyCard silver_finished { 0, true, true, true, 100 };
    const OpeningStrategyCard orange_only { 1, true, true, true, 50, true };
    const OpeningStrategyCard unmarked { 2, true, true, false, 1 };
    assert(choose_opening_strategy_card({ silver_finished, orange_only, unmarked }) == 2);
    assert(choose_opening_strategy_card({ silver_finished, orange_only }) == 1);
    assert(choose_opening_strategy_card({ silver_finished, orange_only }, false) == 0);
    assert(choose_opening_strategy_card({ unmarked, orange_only }, true, orange_only.index) == orange_only.index);
    auto occupied_request = orange_only;
    occupied_request.available = false;
    assert(
        choose_opening_strategy_card({ unmarked, occupied_request }, true, occupied_request.index) == unmarked.index);

    PreparationPolicy promotion_roster;
    promotion_roster.bench_occupied = 3;
    promotion_roster.owned["安哲拉"] = { 3, false, true };
    assert(reconcile_promotion_reward(promotion_roster, "安哲拉", "空弦"));
    assert(promotion_roster.owned.at("安哲拉").copies == 1);
    assert(promotion_roster.owned.at("安哲拉").elite);
    assert(promotion_roster.owned.at("安哲拉").deployed);
    assert(promotion_roster.owned.at("空弦").copies == 1);
    assert(!promotion_roster.owned.at("空弦").elite && !promotion_roster.owned.at("空弦").deployed);
    assert(promotion_roster.bench_occupied == 2);
    assert(reconcile_promotion_reward(promotion_roster, "", "旅骨"));
    assert(!promotion_roster.owned.at("旅骨").elite);
    assert(promotion_roster.owned.at("安哲拉").elite && promotion_roster.bench_occupied == 3);
    assert(!reconcile_promotion_reward(promotion_roster, "missing", "空弦"));
    assert(promotion_roster.owned.at("空弦").copies == 1);
    promotion_roster.owned["星极"] = { 2, false, true };
    assert(reconcile_promotion_reward(promotion_roster, "星极", "灰喉"));
    assert(promotion_roster.owned.at("星极").elite && promotion_roster.owned.at("星极").copies == 1);
    assert(promotion_roster.bench_occupied == 3);
    PreparationPolicy chained_roster;
    chained_roster.bench_occupied = 5;
    chained_roster.owned["幽灵鲨"] = { 3, false, true };
    chained_roster.owned["空弦"] = { 2, false, false };
    assert(promotion_reward_starts_chain(chained_roster, "空弦"));
    assert(reconcile_promotion_reward(chained_roster, "幽灵鲨", "空弦"));
    assert(chained_roster.owned.at("空弦").copies == 3 && !chained_roster.owned.at("空弦").elite);
    assert(reconcile_promotion_reward(chained_roster, "空弦", "棘刺"));
    assert(chained_roster.owned.at("幽灵鲨").elite && chained_roster.owned.at("幽灵鲨").deployed);
    assert(chained_roster.owned.at("空弦").elite && !chained_roster.owned.at("空弦").deployed);
    assert(chained_roster.owned.at("空弦").copies == 1 && chained_roster.bench_occupied == 3);
    assert(!chained_roster.owned.at("棘刺").elite && !promotion_reward_starts_chain(chained_roster, "空弦"));
    PreparationPolicy mixed_promotion;
    mixed_promotion.bench_occupied = 6;
    assert(set_owned_form_counts(mixed_promotion.owned["幽灵鲨"], { 3, 1 }));
    mixed_promotion.owned["幽灵鲨"].deployed = true;
    assert(set_owned_form_counts(mixed_promotion.owned["空弦"], { 2, 1 }));
    assert(promotion_reward_starts_chain(mixed_promotion, "空弦"));
    assert(reconcile_promotion_reward(mixed_promotion, "幽灵鲨", "空弦"));
    assert(owned_form_counts(mixed_promotion.owned.at("幽灵鲨"))->elite == 2);
    assert(owned_form_counts(mixed_promotion.owned.at("幽灵鲨"))->initial == 0);
    assert(owned_form_counts(mixed_promotion.owned.at("空弦"))->elite == 1);
    assert(owned_form_counts(mixed_promotion.owned.at("空弦"))->initial == 3);
    assert(reconcile_promotion_reward(mixed_promotion, "空弦", "棘刺"));
    assert(owned_form_counts(mixed_promotion.owned.at("空弦"))->elite == 2);
    assert(mixed_promotion.owned.at("空弦").copies == 2);
    mixed_promotion.owned["深巡"] = { 2, true, false };
    const auto source_before_failed_reward = owned_operator_snapshot("幽灵鲨", mixed_promotion.owned.at("幽灵鲨"));
    assert(!reconcile_promotion_reward(mixed_promotion, "幽灵鲨", "深巡"));
    assert(owned_operator_snapshot("幽灵鲨", mixed_promotion.owned.at("幽灵鲨")) == source_before_failed_reward);
}
