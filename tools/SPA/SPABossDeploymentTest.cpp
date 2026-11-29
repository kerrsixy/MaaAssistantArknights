#include "Task/MiniGame/SPA/SPABossPolicy.h"
#include "Task/MiniGame/SPA/SPACombatStats.h"
#include "Task/MiniGame/SPA/SPADeploymentPlanCache.h"
#include "Task/MiniGame/SPA/SPAEngagementPolicy.h"
#include "Task/MiniGame/SPA/SPATerrainModel.h"
#include <cassert>
#include <iostream>
#include <map>

#ifdef _WIN32
#include <crtdbg.h>
#include <cstdlib>
#endif

using namespace asst::spa;

namespace spa_boss_deployment_test
{
DeploymentUnit member(
    const std::string& name,
    BoardCell cell,
    char facing,
    bool elite,
    PlacementRole role,
    const TerrainLayoutModel& terrain)
{
    const auto stats = season_combat_stats(name, elite);
    assert(stats);
    DeploymentUnit unit;
    unit.id = name;
    unit.cell = cell;
    unit.facing = facing;
    unit.block_count = stats->block_count;
    unit.frontline = role == PlacementRole::Frontline;
    unit.healer = role == PlacementRole::Healer;
    unit.damage_output = !unit.healer;
    unit.range_known = true;
    unit.holds_position = default_skill_holds_position(name, elite);
    unit.local_range.assign(stats->basic_range.begin(), stats->basic_range.end());
    unit.placement_cells = unit.frontline ? terrain.ground_route : terrain.buildable;
    unit.accepts_direct_healing = name != "折桠";
    unit.provides_regeneration = name == "魔王";
    return unit;
}

void dump(const char* label, const DeploymentProposal& plan, const std::vector<BoardCell>& cells)
{
    std::cout << label << " complete=" << plan.input_complete << " improved=" << plan.improved
              << " attackers=" << stationary_boss_attackers(plan.units, cells) << " score=" << plan.score_improvement
              << " preference=" << plan.preference_improvement << '\n';
    for (const auto& unit : plan.units) {
        std::cout << unit.id << ' ' << unit.cell.first << ',' << unit.cell.second << ' ' << unit.facing << '\n';
    }
}

void verify_m10_moving_boss_opens_with_a_firing_group()
{
    const auto terrain = terrain_layout_model("m10", true);
    assert(terrain);
    std::vector<DeploymentUnit> units {
        member("地灵", { 7, 4 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("复奏", { 3, 3 }, 'E', true, PlacementRole::Ranged, *terrain),
        member("折光", { 5, 3 }, 'W', true, PlacementRole::Ranged, *terrain),
        member("旅骨", { 3, 2 }, 'S', false, PlacementRole::Ranged, *terrain),
        member("艾雅法拉", { 3, 4 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("褐果", { 5, 2 }, 'S', false, PlacementRole::Healer, *terrain),
        member("车尔尼", { 4, 4 }, 'E', true, PlacementRole::Frontline, *terrain),
        member("黑键", { 7, 3 }, 'E', true, PlacementRole::Ranged, *terrain),
    };
    constexpr std::array weights { 667, 834, 1115, 248, 1086, 106, 1204, 1419 };
    for (std::size_t i = 0; i < units.size(); ++i) {
        units[i].basic_attack_weight = weights[i];
        if (std::ranges::find(units[i].placement_cells, units[i].cell) == units[i].placement_cells.end()) {
            units[i].placement_cells.push_back(units[i].cell);
        }
    }
    const std::vector<BoardCell> opening { { 10, 2 } };
    const std::vector<BoardCell> route { { 9, 1 }, { 3, 4 }, { 9, 3 } };
    assert(stationary_boss_attackers(units, opening) == 1);
    const auto plan = propose_deployment(
        units,
        active_preparation_lanes(*terrain, 14),
        terrain->buildable,
        4000,
        {},
        opening,
        route,
        {},
        8);
    dump("m10 moving Boss", plan, opening);
    assert(plan.input_complete && plan.improved && stationary_boss_attackers(plan.units, opening) >= 5);
    const auto resumed = propose_deployment(
        plan.units,
        active_preparation_lanes(*terrain, 14),
        terrain->buildable,
        4000,
        {},
        opening,
        route,
        {},
        8);
    assert(resumed.input_complete);
    assert(
        stationary_boss_attack_weight(resumed.units, opening) * 4 >=
        stationary_boss_attack_weight(plan.units, opening) * 3);
}

void verify_m09_contact_support()
{
    const auto terrain = terrain_layout_model("m09");
    assert(terrain);
    const auto lanes = active_preparation_lanes(*terrain, 6);
    std::vector<DeploymentUnit> units {
        member("Miss.Christine", { 4, 4 }, 'N', false, PlacementRole::Ranged, *terrain),
        member("凯瑟琳", { 6, 2 }, 'E', false, PlacementRole::Frontline, *terrain),
        member("卡达", { 5, 3 }, 'W', false, PlacementRole::Ranged, *terrain),
        member("地灵", { 6, 3 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("慕斯", { 5, 2 }, 'E', false, PlacementRole::Frontline, *terrain),
        member("拉普兰德", { 3, 4 }, 'N', false, PlacementRole::Frontline, *terrain),
        member("波登可", { 4, 2 }, 'S', false, PlacementRole::Ranged, *terrain),
        member("锡人", { 5, 4 }, 'N', false, PlacementRole::Ranged, *terrain),
    };
    for (auto& unit : units) {
        unit.basic_attack_weight = season_basic_attack_weight(*season_combat_stats(unit.id, false), {}, false);
        if (std::ranges::find(unit.placement_cells, unit.cell) == unit.placement_cells.end()) {
            unit.placement_cells.push_back(unit.cell);
        }
    }
    const auto before = review_deployment(units, lanes, terrain->buildable);
    assert(before.complete && before.lanes.size() == 2);
    assert(before.lanes[1].covered_approach_cells == 2 && before.lanes[1].healers.empty());
    assert((before.lanes[1].damage_support == std::vector<std::string> { "地灵" }));
    const auto plan = propose_deployment(units, lanes, terrain->buildable, 1200, {}, {}, {}, {}, 3, {}, true);
    const auto after = review_deployment(plan.units, lanes, terrain->buildable);
    const auto input = sequence_deployment(units, plan.units);
    std::cout << "m09 weakest lane attack weight " << before.weakest_lane_attack_weight << " -> "
              << after.weakest_lane_attack_weight
              << ", input steps=" << deployment_input_steps_with_facing_repairs(input) << '\n';
    assert(after.complete && plan.weakest_lane_attack_weight_improvement > 0);
    assert(after.lanes[1].engagement_attack_weight > before.lanes[1].engagement_attack_weight);
    assert(after.lanes[1].covered_approach_cells == 2 && after.lanes[0].covered_approach_cells == 2);
    assert(input.complete && deployment_input_steps_with_facing_repairs(input) <= 3);
    assert(deployment_change_worth_input(plan, input));
}

void verify_m03_shared_entrance_keeps_the_healer_behind_both_paths()
{
    const auto terrain = terrain_layout_model("m03");
    assert(terrain);
    const auto lanes = active_preparation_lanes(*terrain, 11);
    assert(lanes.size() == 2 && lanes.front().alternate_paths.size() == 1);
    assert(std::ranges::find(lanes.front().path, BoardCell { 5, 3 }) != lanes.front().path.end());
    const auto& turn_at_sasa = lanes.front().alternate_paths.front();
    assert(std::ranges::find(turn_at_sasa, BoardCell { 6, 4 }) != turn_at_sasa.end());
    assert(std::ranges::find(turn_at_sasa, BoardCell { 5, 3 }) == turn_at_sasa.end());
    // Registered positions and directions before the N12 wave with 10 pending durability loss.
    std::vector<DeploymentUnit> units {
        member("历阵锐枪芬", { 7, 4 }, 'E', false, PlacementRole::Frontline, *terrain),
        member("摆渡人", { 8, 4 }, 'E', false, PlacementRole::Frontline, *terrain),
        member("水灯心", { 7, 3 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("渡桥", { 8, 2 }, 'S', false, PlacementRole::Ranged, *terrain),
        member("砾", { 5, 3 }, 'E', false, PlacementRole::Frontline, *terrain),
        member("莎草", { 6, 4 }, 'E', false, PlacementRole::Healer, *terrain),
        member("远牙", { 8, 3 }, 'S', false, PlacementRole::Ranged, *terrain),
        member("野鬃", { 5, 4 }, 'N', true, PlacementRole::Frontline, *terrain),
    };
    for (auto& unit : units) {
        const bool elite = unit.id == "野鬃";
        unit.basic_attack_weight = season_basic_attack_weight(*season_combat_stats(unit.id, elite), {}, elite);
    }
    auto single_path = lanes;
    single_path.front().alternate_paths.clear();
    const auto previous = review_deployment(units, single_path, terrain->buildable);
    assert(previous.complete && previous.lanes.front().ready && previous.exposed_support_units == 0);

    const auto before = review_deployment(units, lanes, terrain->buildable);
    assert(before.complete && !before.static_constraints_met && before.exposed_support_units == 1);
    const auto& upper = before.lanes.front();
    assert(upper.modeled_path_count == 2 && upper.coverage_limited_by_alternate_path);
    assert(upper.blocker == "野鬃" && !upper.ready);

    const auto proposed = propose_deployment(units, lanes, terrain->buildable, 1200, {}, {}, {}, {}, 3, {}, true);
    const auto after = review_deployment(proposed.units, lanes, terrain->buildable);
    const auto input = sequence_deployment(units, proposed.units);
    assert(proposed.improved && after.complete && after.exposed_support_units == 0);
    assert(!after.lanes.front().blocker.empty() && !after.lanes.back().blocker.empty());
    assert(input.complete && deployment_input_steps_with_facing_repairs(input) <= 3);
    assert(deployment_change_worth_input(proposed, input));
}
}

int main()
{
#ifdef _WIN32
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    using namespace spa_boss_deployment_test;
    verify_m03_shared_entrance_keeps_the_healer_behind_both_paths();
    verify_m09_contact_support();
    verify_m10_moving_boss_opens_with_a_firing_group();
    const auto fixed = boss_family_mobility("“萨米的意志”");
    const auto mobile = boss_family_mobility("假想敌：鳍");
    assert(fixed.known && fixed.stationary_route);
    assert(mobile.known && !mobile.stationary_route);
    assert(!boss_family_mobility("unknown").known);
    // Live D4 m01 advertised 矩兽. Round 14 had its preview but no readable HP bar.
    assert(scheduled_boss_preparation("independent", 14, 14, 4, "矩兽"));
    assert(!scheduled_boss_preparation("independent", 13, 14, 4, "矩兽"));
    assert(!scheduled_boss_preparation("independent", 15, 14, 4, "矩兽"));
    assert(!scheduled_boss_preparation("independent", 14, 14, 4, ""));
    assert(!scheduled_boss_preparation("independent", 14, 14, 0, "矩兽"));
    assert(scheduled_boss_preparation("joint", 14, 14, 2, "假想敌：铳"));
    assert(!scheduled_boss_preparation("joint", 13, 14, 2, "假想敌：铳"));
    assert(!scheduled_boss_preparation("joint", 14, 14, 2, ""));
    assert(!scheduled_boss_preparation("joint", 14, 14, 5, "假想敌：铳"));
    // N12 m09 round 2 had a 159x4 ordinary red terrain edge, large enough
    // to vote for a boss HP bar and invalidate a partly executed wave plan.
    assert(independent_wave_before_boss("independent", 2, 14, false));
    assert(independent_wave_before_boss("independent", 13, 14, false));
    assert(!independent_wave_before_boss("independent", 0, 14, false));
    assert(!independent_wave_before_boss("independent", 2, 0, false));
    assert(!independent_wave_before_boss("independent", 14, 14, false));
    assert(!independent_wave_before_boss("independent", 15, 14, true));
    assert(!independent_wave_before_boss("independent", 2, 14, true));
    assert(!independent_wave_before_boss("joint", 2, 14, false));
    assert(!independent_wave_before_boss("quick", 2, 9, false));
    // Official Risk round 3 reported one early right bar, then two clear frames.
    JointEarlyBossBar early_joint_bar;
    assert(!early_joint_bar.observe(3, 14, false, true, false));
    assert(!early_joint_bar.observe(3, 14, false, false, false));
    assert(!early_joint_bar.observe(3, 14, false, false, false));
    assert(!early_joint_bar.observe(3, 14, false, true, false));
    assert(!early_joint_bar.observe(3, 14, false, true, true));
    assert(!early_joint_bar.observe(4, 14, false, true, true));
    assert(early_joint_bar.observe(4, 14, false, true, true));
    assert(early_joint_bar.observe(14, 14, false, true, false));
    assert(early_joint_bar.observe(15, 14, true, true, true));
    const auto solo_normal =
        independent_boss_variant_for_preparation("independent", 14, 14, 14, false, "numeric_badge");
    const auto solo_hidden =
        independent_boss_variant_for_preparation("independent", 15, 14, 14, true, "independent_hidden_core_phase");
    assert(solo_normal == false);
    assert(solo_hidden == true);
    assert(
        independent_boss_variant_for_preparation("independent", 15, 14, 5, true, "independent_hidden_core_phase") ==
        true);
    assert(!independent_boss_variant_for_preparation("independent", 15, 14, 4, true, "independent_hidden_core_phase"));
    assert(!independent_boss_variant_for_preparation("independent", 15, 14, 14, false, "numeric_badge"));
    assert(!independent_boss_variant_for_preparation("independent", 15, 14, 14, true, "joint_risk_bonus_phase"));
    assert(!independent_boss_variant_for_preparation("joint", 15, 14, 14, true, "independent_hidden_core_phase"));
    assert(!independent_boss_variant_for_preparation("independent", 13, 14, 14, false, "numeric_badge"));
    const auto normal_pipe = boss_objective("假想敌：管", { 2, 4 }, 14, solo_normal);
    const auto hidden_pipe = boss_objective("假想敌：管", { 2, 4 }, 14, solo_hidden);
    assert(normal_pipe.variant_known && hidden_pipe.variant_known);
    assert((normal_pipe.possible_cells == std::vector<BoardCell> { { 10, 3 } }));
    assert((hidden_pipe.possible_cells == std::vector<BoardCell> { { 9, 3 } }));
    assert(estimate_solo_stationary_boss_footprint(normal_pipe).size() == 15);
    assert(estimate_solo_stationary_boss_footprint(hidden_pipe).size() == 15);
    // N12 R14 m06: Quintus appears after the normal-wave terrain changes.
    const auto quintus_board = terrain_layout_model("m06", true);
    assert(quintus_board && !quintus_board->lanes.empty());
    const auto quintus = boss_objective("盐风主教昆图斯", quintus_board->lanes.front().path.back(), 12, solo_normal);
    assert(quintus.stationary_route && (quintus.possible_cells == std::vector<BoardCell> { { 10, 3 } }));
    const auto quintus_cells =
        estimate_stationary_boss_edge_footprint(quintus_board->buildable, quintus.possible_cells.front(), true);
    assert(
        quintus_cells.size() == 12 && (quintus_cells.front() == BoardCell { 8, 1 }) &&
        (quintus_cells.back() == BoardCell { 11, 3 }));
    const auto archetto = member("空弦", { 6, 3 }, 'E', false, PlacementRole::Ranged, *quintus_board);
    assert(boss_basic_attack_covers(archetto, quintus_cells));
    const auto wild_mane = member("野鬃", { 4, 4 }, 'E', true, PlacementRole::Frontline, *quintus_board);
    assert(!boss_basic_attack_covers(wild_mane, quintus_cells));
    auto quintus_mlynar = member("玛恩纳", { 7, 4 }, 'E', false, PlacementRole::Ranged, *quintus_board);
    quintus_mlynar.damage_output = false;
    assert(!conditional_skill_attack_window(quintus_mlynar.id, false, 30).possible);
    const auto quintus_skill = conditional_skill_attack_window(quintus_mlynar.id, false, quintus.time_limit_seconds);
    assert(
        quintus_skill.possible && quintus_skill.first_activation_seconds == 35 && quintus_skill.active_seconds == 35);
    quintus_mlynar.boss_skill_attack_range.assign(quintus_skill.attack_range.begin(), quintus_skill.attack_range.end());
    quintus_mlynar.boss_skill_attack_uptime_percent =
        static_cast<int>(quintus_skill.active_seconds * 100 / quintus.time_limit_seconds);
    assert(boss_conditional_skill_covers(quintus_mlynar, quintus_cells));
    assert(!boss_basic_attack_covers(quintus_mlynar, quintus_cells));
    const auto pipe_board = terrain_layout_model("m06", true);
    assert(pipe_board);
    const auto pipe_edge =
        estimate_stationary_boss_edge_footprint(pipe_board->buildable, normal_pipe.possible_cells.front(), true);
    assert(pipe_edge.size() == 12);
    assert((pipe_edge.front() == BoardCell { 8, 1 }));
    assert((pipe_edge.back() == BoardCell { 11, 3 }));
    const auto old_pipe_head =
        spa_boss_deployment_test::member("乌尔比安", { 7, 4 }, 'E', false, PlacementRole::Frontline, *pipe_board);
    const auto old_head_reaches = [&](const auto& cell) {
        return boss_attack_overlaps_cell(old_pipe_head, cell);
    };
    assert(std::ranges::any_of(estimate_solo_stationary_boss_footprint(normal_pipe), old_head_reaches));
    assert(std::ranges::none_of(pipe_edge, old_head_reaches));
    const auto emperor_board = terrain_layout_model("m04", true);
    assert(emperor_board);
    const auto emperor = boss_objective("阿利斯泰尔，帝国余晖", { 2, 4 }, 12, solo_normal);
    assert(emperor.stationary_route && emperor.possible_cells.size() == 1);
    const auto emperor_region =
        estimate_stationary_boss_edge_footprint(emperor_board->buildable, emperor.possible_cells.front(), true);
    assert(emperor_region.size() == 12);
    assert((emperor_region.front() == BoardCell { 8, 2 }));
    assert((emperor_region.back() == BoardCell { 11, 4 }));
    assert(estimate_stationary_boss_edge_footprint(emperor_board->buildable, { 4, 3 }, true).empty());
    const std::vector<DeploymentUnit> emperor_opening {
        spa_boss_deployment_test::member("旅骨", { 4, 4 }, 'N', true, PlacementRole::Ranged, *emperor_board),
        spa_boss_deployment_test::member("流明", { 3, 3 }, 'E', false, PlacementRole::Healer, *emperor_board),
        spa_boss_deployment_test::member("海沫", { 5, 2 }, 'S', false, PlacementRole::Frontline, *emperor_board),
        spa_boss_deployment_test::member("温蒂", { 5, 3 }, 'E', false, PlacementRole::Frontline, *emperor_board),
        spa_boss_deployment_test::member("瑰盐", { 3, 4 }, 'N', true, PlacementRole::Healer, *emperor_board),
        spa_boss_deployment_test::member("真理", { 3, 2 }, 'E', false, PlacementRole::Ranged, *emperor_board),
        spa_boss_deployment_test::member("蓝毒", { 4, 3 }, 'E', false, PlacementRole::Ranged, *emperor_board),
        spa_boss_deployment_test::member("魔王", { 4, 2 }, 'E', true, PlacementRole::Healer, *emperor_board),
    };
    const auto emperor_plan = propose_deployment(
        emperor_opening,
        emperor_board->lanes,
        emperor_board->buildable,
        5000,
        {},
        emperor_region,
        {},
        {},
        8);
    const auto emperor_moves = sequence_deployment(emperor_opening, emperor_plan.units);
    assert(stationary_boss_attackers(emperor_opening, emperor_region) == 0);
    assert(emperor_plan.input_complete && emperor_plan.improved);
    assert(emperor_moves.complete && deployment_input_steps_with_facing_repairs(emperor_moves) <= 8);
    assert(stationary_boss_attackers(emperor_plan.units, emperor_region) >= 2);
    const std::vector<BoardCell> mirror_tiles { { 5, 1 }, { 3, 2 }, { 3, 3 }, { 2, 4 } };
    const auto mirror_region = estimate_stationary_boss_edge_footprint(mirror_tiles, { 1, 3 }, false);
    assert(mirror_region.size() == 12);
    assert((mirror_region.front() == BoardCell { 3, 2 }));
    assert((mirror_region.back() == BoardCell { 0, 4 }));
    assert(!boss_objective("“萨米的意志”", { 2, 4 }, 14, solo_hidden).known);
    assert(!boss_family_mobility("“萨米的意志”", solo_hidden).known);
    const auto d4_m01_boss = boss_objective("矩兽", { 2, 4 }, 4);
    assert((estimate_solo_boss_opening_cells(d4_m01_boss) == std::vector<BoardCell> { { 10, 2 } }));
    assert(!d4_m01_boss.movement_waypoints.empty());
    const auto moving_objective = boss_objective("假想敌：鳍", { 2, 4 }, 14);
    assert(moving_objective.known && !moving_objective.stationary_route && !moving_objective.variant_known);
    assert((moving_objective.movement_waypoints == std::vector<BoardCell> { { 9, 1 }, { 3, 4 }, { 9, 3 } }));
    assert(boss_objective("假想敌：管", { 2, 4 }, 14).movement_waypoints.empty());
    const std::vector<BoardCell> cells { { 10, 3 } };
    const auto region = [&](const BossFamilyMobility& mobility,
                            bool phase,
                            const std::string& map,
                            int round,
                            const std::vector<BoardCell>& observed) {
        return verified_stationary_boss_region(mobility, phase, "m01", 9, map, round, observed);
    };
    assert(region(fixed, true, "m01", 9, cells) == cells);
    assert(region(fixed, true, "m01", 9, { { 10, 3 }, { 10, 3 } }) == cells);
    assert(region(mobile, true, "m01", 9, cells).empty());
    assert(verified_boss_opening_region(true, "m01", 9, "m01", 9, cells) == cells);
    assert(verified_boss_opening_region(true, "m01", 9, "m01", 8, cells).empty());
    assert((
        verified_boss_opening_region(true, "m01", 9, "m01", 9, { { 12, 3 } }) == std::vector<BoardCell> { { 12, 3 } }));
    assert(region({}, true, "m01", 9, cells).empty());
    assert(region(fixed, false, "m01", 9, cells).empty());
    assert(region(fixed, true, "m02", 9, cells).empty());
    assert(region(fixed, true, "m01", 8, cells).empty());
    assert(region(fixed, true, "m01", 10, cells).empty());
    assert(region(fixed, true, "m01", 9, {}).empty());
    assert(region(fixed, true, "m01", 9, { { 13, 3 } }).empty());
    assert(region(fixed, true, "m01", 9, { { 10, -1 } }).empty());
    assert(region(fixed, true, "m01", 9, { { 10, 3 }, { 13, 3 } }).empty());
    const auto terrain = terrain_layout_model("m01", true);
    assert(terrain);
    // The regulation 4 round-14 Cocoon was advertised without a variant.
    // Both client variants translate to the same cell on the registered map.
    const auto cocoon = boss_objective("假想敌：茧", terrain->lanes.front().path.back(), 4);
    assert(cocoon.known && cocoon.stationary_route && !cocoon.variant_known);
    assert(cocoon.possible_cells == cells);
    const auto cocoon_footprint = estimate_solo_stationary_boss_footprint(cocoon);
    assert(cocoon_footprint.size() == 15);
    assert(cocoon_footprint.front() == BoardCell(8, 2) && cocoon_footprint.back() == BoardCell(12, 4));
    assert(estimate_solo_stationary_boss_footprint(moving_objective).empty());
    const auto hidden_eel = boss_objective("假想敌：鳍", { 2, 4 }, 6, true);
    assert(hidden_eel.known && hidden_eel.variant_known && !hidden_eel.stationary_route);
    const auto hidden_opening_cell = estimate_solo_boss_opening_cells(hidden_eel);
    assert((hidden_opening_cell == std::vector<BoardCell> { { 10, 2 } }));
    const auto hidden_opening_footprint = estimate_solo_boss_opening_cells(hidden_eel, true);
    assert(hidden_opening_footprint.size() == 15);
    assert(hidden_opening_footprint.front() == BoardCell(8, 1) && hidden_opening_footprint.back() == BoardCell(12, 3));
    const std::vector<DeploymentUnit> eel_attackers {
        member("黑键", { 7, 2 }, 'E', true, PlacementRole::Ranged, *terrain),
        member("车尔尼", { 8, 1 }, 'E', true, PlacementRole::Frontline, *terrain)
    };
    assert(stationary_boss_attackers(eel_attackers, hidden_opening_cell) == 1);
    assert(stationary_boss_attackers(eel_attackers, hidden_opening_footprint) == 2);
    assert(hidden_eel.movement_waypoints == moving_objective.movement_waypoints);

    // Actual N12 m11 opening pose. The visible stripe on (8,3) is
    // in the range of an east-facing Black Key on (7,4).
    const auto snow = terrain_layout_model("m11", true);
    assert(snow);
    const std::vector<BoardCell> visible_boss_cells { { 8, 3 }, { 12, 3 } };
    auto black_key = member("黑键", { 7, 4 }, 'W', false, PlacementRole::Ranged, *snow);
    black_key.placement_cells = { black_key.cell };
    assert(!boss_basic_attack_covers(black_key, visible_boss_cells));
    const auto face_boss = propose_deployment(
        { black_key },
        active_preparation_lanes(*snow, 14),
        snow->buildable,
        64,
        {},
        visible_boss_cells,
        {},
        {},
        1);
    assert(face_boss.boss_coverage_improvement > 0 && face_boss.unblocked_lanes_improvement >= 0);
    const auto black_key_turn = sequence_deployment({ black_key }, face_boss.units);
    assert(black_key_turn.complete && black_key_turn.steps.size() == 1);
    assert(black_key_turn.steps.front().kind == DeploymentStepKind::Face);
    assert(black_key_turn.steps.front().facing == 'E');
    assert(boss_basic_attack_covers(face_boss.units.front(), visible_boss_cells));

    assert(estimate_solo_boss_opening_cells(cocoon) == cocoon_footprint);
    assert((estimate_solo_boss_opening_cells(moving_objective) == std::vector<BoardCell> { { 10, 2 } }));
    auto ambiguous_opening = moving_objective;
    ambiguous_opening.possible_cells.emplace_back(11, 3);
    assert(estimate_solo_boss_opening_cells(ambiguous_opening).empty());
    ambiguous_opening.possible_cells = { { 13, 2 } };
    assert(estimate_solo_boss_opening_cells(ambiguous_opening).empty());
    assert(estimate_solo_stationary_boss_footprint(boss_objective("假想敌：管", { 2, 4 }, 14)).empty());
    assert(estimate_solo_stationary_boss_footprint(boss_objective("Unknown", { 2, 4 }, 4)).empty());
    const std::map<std::string, PlacementRole> roles {
        { "乌啾", PlacementRole::Healer },    { "冻河", PlacementRole::Ranged }, { "折桠", PlacementRole::Frontline },
        { "烈夏", PlacementRole::Frontline }, { "真理", PlacementRole::Ranged }, { "空弦", PlacementRole::Ranged },
        { "维伊", PlacementRole::Ranged },    { "魔王", PlacementRole::Healer }
    };
    // Same roster/forms as batch1's final eight-body field (events1911).
    // This is a constructed registered-grid scenario, not a claim that the
    // archived quick round had this boss region or these verified directions.
    std::vector<DeploymentUnit> units { member("乌啾", { 7, 3 }, 'N', false, roles.at("乌啾"), *terrain),
                                        member("冻河", { 6, 2 }, 'E', false, roles.at("冻河"), *terrain),
                                        member("折桠", { 6, 1 }, 'E', true, roles.at("折桠"), *terrain),
                                        member("烈夏", { 8, 1 }, 'E', true, roles.at("烈夏"), *terrain),
                                        member("真理", { 5, 1 }, 'E', false, roles.at("真理"), *terrain),
                                        member("空弦", { 7, 1 }, 'E', false, roles.at("空弦"), *terrain),
                                        member("维伊", { 7, 2 }, 'E', false, roles.at("维伊"), *terrain),
                                        member("魔王", { 3, 1 }, 'E', false, roles.at("魔王"), *terrain) };
    // Their directions were still unknown in the archived field; generic
    // layout planning must neither invent coverage nor move those bodies.
    for (auto& unit : units) {
        if (unit.id == "真理" || unit.id == "空弦" || unit.id == "维伊") {
            unit.range_known = false;
            unit.damage_output = false;
            unit.local_range.clear();
            unit.movable = false;
            unit.placement_cells = { unit.cell };
        }
    }
    const auto preference = [&](const std::vector<DeploymentUnit>& candidate) {
        int result = 0;
        for (const auto& unit : candidate) {
            result +=
                engagement_position_value(roles.at(unit.id), unit.cell, unit.facing, unit.local_range, terrain->lanes);
        }
        return result;
    };
    const auto old = propose_deployment(units, terrain->lanes, terrain->buildable, 4000, preference);
    const auto next = propose_deployment(old.units, terrain->lanes, terrain->buildable, 4000, preference, cells);
    assert(old.input_complete && !old.improved && stationary_boss_attackers(old.units, cells) == 0);
    assert(next.input_complete && next.improved && next.boss_coverage_improvement > 0);
    assert(stationary_boss_attackers(next.units, cells) > 0);
    const auto ordinary = review_deployment(old.units, terrain->lanes, terrain->buildable);
    assert(ordinary.complete);
    for (const auto& lane : ordinary.lanes) {
        assert(!lane.blocker.empty());
    }
    assert(review_deployment(next.units, terrain->lanes, terrain->buildable).complete);
    dump("old", old, cells);
    dump("next", next, cells);
    const auto sequence = sequence_deployment(old.units, next.units);
    assert(sequence.complete && !sequence.steps.empty());
    assert(deployment_change_worth_input(next, sequence));
    const auto expected = deployment_cells_after_step(old.units, sequence.steps.front());
    assert(expected);
    auto observed = old.units;
    std::set<std::string> known;
    for (auto& unit : observed) {
        unit.cell = expected->at(unit.id);
        if (unit.movable) {
            known.insert(unit.id);
        }
        if (unit.id == sequence.steps.front().unit) {
            unit.facing = sequence.steps.front().facing;
        }
    }
    const auto continued = continue_deployment_plan(observed, next.units, known, *expected, true);
    assert(continued.kind != DeploymentPlanContinuationKind::Invalidated);
    assert(continued.kind != DeploymentPlanContinuationKind::Deferred);
    std::cout << "sequence=" << sequence.complete << " steps=" << sequence.steps.size() << '\n';

    // No usable target is exactly the legacy path, including search ordering
    // and bounded evaluations; not merely the same count of attackers.
    const auto no_target = propose_deployment(units, terrain->lanes, terrain->buildable, 4000, preference, {});
    assert(deployment_cell_ledger(no_target.units) == deployment_cell_ledger(old.units));
    assert(no_target.evaluations == old.evaluations && no_target.improved == old.improved);
    assert(no_target.score_improvement == old.score_improvement);
    assert(no_target.preference_improvement == old.preference_improvement);
    for (std::size_t index = 0; index < old.units.size(); ++index) {
        assert(no_target.units[index].facing == old.units[index].facing);
    }

    auto output =
        *std::find_if(next.units.begin(), next.units.end(), [](const auto& unit) { return unit.id == "冻河"; });
    assert(stationary_boss_attackers({ output }, { { 10, 3 }, { 9, 3 }, { 10, 3 } }) == 1);
    assert(stationary_boss_attackers({ output }, { output.cell }) == 1);
    output.healer = true;
    assert(stationary_boss_attackers({ output }, cells) == 0);
    output.healer = false;
    output.holds_position = false;
    assert(stationary_boss_attackers({ output }, cells) == 0);
    output.holds_position = true;
    output.range_known = false;
    assert(stationary_boss_attackers({ output }, cells) == 0);

    // At the boss objective the only melee attacker must leave the ground
    // gate when the forward legal tile is the one that can deal damage.
    auto guard = member("烈夏", { 3, 1 }, 'E', true, PlacementRole::Frontline, *terrain);
    guard.placement_cells = { { 3, 1 }, { 3, 3 } };
    const std::vector<DeploymentLane> one_lane { { "one", { { 5, 1 }, { 4, 1 }, { 3, 1 }, { 2, 1 } }, 0, 2, 1 } };
    const auto attack_boss = propose_deployment({ guard }, one_lane, guard.placement_cells, 4000, {}, { { 4, 3 } });
    assert(attack_boss.input_complete && attack_boss.units.front().cell == BoardCell(3, 3));
    assert(stationary_boss_attackers(attack_boss.units, { { 4, 3 } }) == 1);

    // Keep the gate blocked and healed. Give up the ranged unit's small-mob
    // approach coverage when its alternate orientation can hit the boss.
    guard.movable = false;
    guard.placement_cells = { guard.cell };
    auto medic = member("乌啾", { 2, 2 }, 'E', false, PlacementRole::Healer, *terrain);
    medic.placement_cells = { medic.cell };
    medic.local_range = { { 1, 1 } };
    medic.movable = false;
    output.id = "main-output";
    output.range_known = true;
    output.cell = { 4, 2 };
    output.placement_cells = { output.cell };
    output.local_range = { { 1, 0 }, { 1, 1 } };
    output.facing = 'N';
    output.movable = true;
    const std::vector<BoardCell> separate_cells { guard.cell, medic.cell, output.cell };
    const std::vector<DeploymentUnit> separate_start { guard, medic, output };
    const auto prioritize_boss = propose_deployment(separate_start, one_lane, separate_cells, 96, {}, { { 5, 3 } });
    assert(prioritize_boss.improved && prioritize_boss.boss_coverage_improvement == 1);
    assert(prioritize_boss.units.front().cell == guard.cell);
    assert(deployment_change_worth_input(prioritize_boss, sequence_deployment(separate_start, prioritize_boss.units)));
    auto main_output = output;
    main_output.basic_attack_weight = 700;
    const auto weighted_boss =
        propose_deployment({ guard, medic, main_output }, one_lane, separate_cells, 96, {}, { { 5, 3 } });
    assert(weighted_boss.boss_coverage_improvement == 700);
    assert(stationary_boss_attackers(weighted_boss.units, { { 5, 3 } }) == 1);
    const std::vector<BoardCell> patrol { { 5, 2 }, { 5, 1 } };
    auto patrol_guard = guard;
    patrol_guard.damage_output = false;
    const std::vector<DeploymentUnit> patrol_start { patrol_guard, medic, main_output };
    const auto moving_boss = propose_deployment(patrol_start, one_lane, separate_cells, 96, {}, { { 4, 1 } }, patrol);
    assert(moving_boss.units.front().cell == guard.cell && moving_boss.units.back().facing == 'N');
    assert(moving_boss.boss_coverage_improvement == 0 && moving_boss.boss_movement_coverage_improvement == 0);
    const auto route_only = propose_deployment(patrol_start, one_lane, separate_cells, 96, {}, {}, patrol);
    assert(route_only.units.back().facing == 'E' && route_only.boss_movement_coverage_improvement == 1400);
    assert(deployment_change_worth_input(route_only, sequence_deployment(patrol_start, route_only.units)));

    // A boss may reach the first checkpoint and stay there. North covers
    // both early positions, even though east covers more later checkpoints.
    const std::vector<BoardCell> first_contact_then_patrol { { 3, 1 }, { 5, 2 }, { 5, 1 } };
    const auto early_contact = propose_deployment(
        route_only.units, one_lane, separate_cells, 96, {}, { { 4, 1 } }, first_contact_then_patrol);
    assert(early_contact.units.front().cell == guard.cell && early_contact.units.back().facing == 'N');
    assert(early_contact.boss_early_contact_floor_improvement > 0 &&
           early_contact.boss_early_contact_sum_improvement > 0);
    assert(early_contact.boss_movement_coverage_improvement == -700);
    assert(deployment_change_worth_input(early_contact, sequence_deployment(route_only.units, early_contact.units)));

    // Both firing positions are occupied. A one-facing exchange gives up
    // early attack access; jointly turning the two units covers the last checkpoint.
    auto paired_a = main_output;
    paired_a.id = "paired-a";
    paired_a.cell = { 3, 2 };
    paired_a.facing = 'S';
    paired_a.local_range = { { 2, 0 }, { 1, 0 }, { 2, -1 }, { 1, 2 }, { 1, -1 } };
    paired_a.basic_attack_weight = 500;
    auto paired_b = paired_a;
    paired_b.id = "paired-b";
    paired_b.cell = { 5, 2 };
    paired_b.facing = 'N';
    paired_b.local_range = { { 3, 2 }, { 1, 0 }, { 3, 1 }, { 2, -1 }, { 1, -2 } };
    paired_b.basic_attack_weight = 300;
    paired_a.placement_cells = paired_b.placement_cells = { paired_a.cell, paired_b.cell };
    const std::vector<DeploymentUnit> paired_board { patrol_guard, paired_a, paired_b };
    const std::vector<BoardCell> paired_ground { guard.cell, paired_a.cell, paired_b.cell };
    const std::vector<BoardCell> paired_opening { { 3, 3 } };
    const std::vector<BoardCell> paired_waypoints { { 5, 1 }, { 3, 1 } };
    const auto paired_plan =
        propose_deployment(paired_board, one_lane, paired_ground, 128, {}, paired_opening, paired_waypoints);
    assert(paired_plan.input_complete && paired_plan.boss_uncovered_waypoints_improvement == 1);
    assert(paired_plan.units[1].cell == paired_b.cell && paired_plan.units[1].facing == 'N');
    assert(paired_plan.units[2].cell == paired_a.cell && paired_plan.units[2].facing == 'S');
    const auto one_input =
        propose_deployment(paired_board, one_lane, paired_ground, 128, {}, paired_opening, paired_waypoints, {}, 1);
    assert(one_input.boss_uncovered_waypoints_improvement == 0);

    // The second live D4 矩兽 reached the west side with most units still
    // aimed at its opening. Isolate that trade-off with two direction-only
    // attackers while a separate blocker continues guarding the lane.
    auto eastern_output = main_output;
    eastern_output.facing = 'E';
    eastern_output.local_range = { { 1, 0 }, { 2, 0 }, { 1, -1 } };
    eastern_output.movable = false;
    auto pivot_output = eastern_output;
    pivot_output.id = "pivot-output";
    pivot_output.cell = { 4, 3 };
    pivot_output.placement_cells = { pivot_output.cell };
    pivot_output.local_range = { { 1, 1 }, { 2, 1 }, { 1, 0 } };
    pivot_output.movable = true;
    const std::vector<DeploymentUnit> east_cluster { patrol_guard, medic, eastern_output, pivot_output };
    const std::vector<BoardCell> attack_posts { guard.cell, medic.cell, eastern_output.cell, pivot_output.cell };
    const std::vector<BoardCell> opening { { 5, 2 } };
    const std::vector<BoardCell> moving_route { { 6, 2 }, { 3, 3 }, { 5, 3 } };
    assert(stationary_boss_attackers(east_cluster, opening) == 2);
    assert(stationary_boss_attackers(east_cluster, { moving_route[1] }) == 0);
    const auto route_plan =
        propose_deployment(east_cluster, one_lane, attack_posts, 96, {}, opening, moving_route, {}, 1);
    assert(route_plan.input_complete && route_plan.improved && route_plan.units.back().facing == 'W');
    assert(route_plan.boss_uncovered_waypoints_improvement == 1 && route_plan.boss_weakest_waypoint_improvement > 0);
    assert(route_plan.boss_early_contact_floor_improvement < 0);
    assert(stationary_boss_attackers(route_plan.units, opening) == 1);
    assert(stationary_boss_attackers(route_plan.units, { moving_route[1] }) == 1);
    const auto route_sequence = sequence_deployment(east_cluster, route_plan.units);
    assert(route_sequence.steps.size() == 1 && deployment_change_worth_input(route_plan, route_sequence));
    assert(review_deployment(route_plan.units, one_lane, attack_posts).lanes.front().blocker == patrol_guard.id);

    const auto sand_boss = terrain_layout_model("m03", true);
    assert(sand_boss);
    const auto matrix = boss_objective("矩兽", { 2, 4 }, 7, false);
    const auto sand_interception = boss_interception_for_solo(matrix, "m03", sand_boss->ground_route);
    assert(sand_interception.required_block_count == 2);
    assert(std::ranges::find(sand_interception.cells, BoardCell { 3, 4 }) != sand_interception.cells.end());
    assert(std::ranges::find(sand_interception.cells, BoardCell { 4, 4 }) != sand_interception.cells.end());
    assert(boss_interception_for_solo(boss_objective("假想敌：铳", { 2, 4 }, 7, false), "m03", sand_boss->ground_route)
               .cells.empty());

    const auto fin_board = terrain_layout_model("m06", true);
    assert(fin_board);
    const auto fin = boss_objective("假想敌：鳍", { 2, 4 }, 12, false);
    const auto fin_stop = boss_interception_for_solo(fin, "m06", fin_board->ground_route);
    assert(fin_stop.required_block_count == 1);
    assert((fin_stop.cells == std::vector<BoardCell> { { 7, 3 } }));
    assert(boss_interception_for_solo(fin, "m05", fin_board->ground_route).cells.empty());
    assert(boss_interception_for_solo(fin, "m06", { { 8, 3 } }).cells.empty());
    const auto uncertain_fin = boss_objective("假想敌：鳍", { 2, 4 }, 12);
    assert(boss_interception_for_solo(uncertain_fin, "m06", fin_board->ground_route).cells.empty());

    // The moving boss starts east of the attacker. Its stop to the west is
    // preferable only when a suitable blocker can actually occupy that tile.
    auto intercept_guard = patrol_guard;
    intercept_guard.block_count = 2;
    auto intercept_attacker = main_output;
    intercept_attacker.cell = { 4, 1 };
    intercept_attacker.placement_cells = { intercept_attacker.cell };
    intercept_attacker.facing = 'E';
    intercept_attacker.local_range = { { 1, 0 } };
    const auto plan_interception = [&](const DeploymentUnit& blocker, const BossInterception& interception) {
        return propose_deployment(
            { blocker, intercept_attacker },
            one_lane,
            { blocker.cell, intercept_attacker.cell },
            96,
            {},
            { { 5, 1 } },
            { blocker.cell },
            {},
            1,
            std::nullopt,
            false,
            interception);
    };
    const BossInterception stop { { intercept_guard.cell }, 2 };
    const auto stop_plan = plan_interception(intercept_guard, stop);
    assert(stop_plan.input_complete && stop_plan.units.back().facing == 'W');
    assert(stop_plan.boss_interception_attack_improvement > 0);
    assert(deployment_change_worth_input(
        stop_plan,
        sequence_deployment({ intercept_guard, intercept_attacker }, stop_plan.units)));
    assert(plan_interception(intercept_guard, {}).units.back().facing == 'E');
    intercept_guard.block_count = 1;
    assert(plan_interception(intercept_guard, stop).units.back().facing == 'E');

    // Registered field after the D7 m03 rearrangement. The two right-side
    // spellcasters could not fire on the long contact near the blue gate.
    std::vector<DeploymentUnit> d7_matrix {
        member("凛御银灰", { 9, 4 }, 'N', true, PlacementRole::Frontline, *sand_boss),
        member("初雪", { 7, 3 }, 'E', true, PlacementRole::Ranged, *sand_boss),
        member("哈洛德", { 7, 2 }, 'W', false, PlacementRole::Healer, *sand_boss),
        member("圣聆初雪", { 4, 3 }, 'E', false, PlacementRole::Ranged, *sand_boss),
        member("星源", { 8, 3 }, 'W', false, PlacementRole::Ranged, *sand_boss),
        member("极光", { 5, 4 }, 'E', false, PlacementRole::Frontline, *sand_boss),
        member("灵知", { 4, 4 }, 'E', false, PlacementRole::Ranged, *sand_boss),
        member("空弦", { 3, 3 }, 'E', false, PlacementRole::Ranged, *sand_boss),
    };
    d7_matrix[1].facing_known = false;
    const auto d7_intercept_plan = propose_deployment(
        d7_matrix,
        active_preparation_lanes(*sand_boss, 14),
        sand_boss->buildable,
        4000,
        {},
        matrix.possible_cells,
        matrix.movement_waypoints,
        {},
        8,
        std::nullopt,
        false,
        sand_interception);
    assert(d7_intercept_plan.boss_interception_attack_improvement > 0);
    const auto d7_intercept_sequence = sequence_deployment(d7_matrix, d7_intercept_plan.units);
    assert(deployment_change_worth_input(d7_intercept_plan, d7_intercept_sequence));

    // Regulation 4 R14 plan at 09:58:46. Replay the registered cells and
    // verified forms with season ranges, independent of the live boss pose.
    std::vector<DeploymentUnit> d4_ready {
        member("伺夜", { 6, 1 }, 'E', true, PlacementRole::Ranged, *terrain),
        member("忍冬", { 8, 1 }, 'E', true, PlacementRole::Frontline, *terrain),
        member("拉普兰德", { 8, 2 }, 'E', true, PlacementRole::Frontline, *terrain),
        member("渡桥", { 7, 3 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("空弦", { 7, 1 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("荒芜拉普兰德", { 7, 2 }, 'E', false, PlacementRole::Ranged, *terrain),
        member("褐果", { 5, 1 }, 'E', false, PlacementRole::Healer, *terrain),
        member("陨星", { 6, 2 }, 'E', true, PlacementRole::Ranged, *terrain),
    };
    d4_ready.front().facing_known = false;
    for (auto& unit : d4_ready) {
        if (std::ranges::find(unit.placement_cells, unit.cell) == unit.placement_cells.end()) {
            unit.placement_cells.push_back(unit.cell);
        }
    }
    const auto d4_spawn = estimate_solo_boss_opening_cells(d4_m01_boss);
    const std::vector<BoardCell> d4_west { d4_m01_boss.movement_waypoints[1] };
    const auto d4_boss_lanes = active_preparation_lanes(*terrain, 14);
    assert(stationary_boss_attackers(d4_ready, d4_west) == 0);
    const auto d4_route_plan = propose_deployment(
        d4_ready,
        d4_boss_lanes,
        terrain->buildable,
        4000,
        {},
        d4_spawn,
        d4_m01_boss.movement_waypoints,
        {},
        8);
    assert(d4_route_plan.input_complete && d4_route_plan.boss_uncovered_waypoints_improvement > 0);
    assert(stationary_boss_attackers(d4_route_plan.units, d4_spawn) > 0);
    assert(stationary_boss_attackers(d4_route_plan.units, d4_west) > 0);
    const auto d4_sequence = sequence_deployment(d4_ready, d4_route_plan.units);
    assert(d4_sequence.complete && deployment_input_steps_with_facing_repairs(d4_sequence) <= 8);
    std::cout << "D4 Waverer modeled opening attackers " << stationary_boss_attackers(d4_ready, d4_spawn) << " -> "
              << stationary_boss_attackers(d4_route_plan.units, d4_spawn) << ", west 0 -> "
              << stationary_boss_attackers(d4_route_plan.units, d4_west) << '\n';

    // The supported attacker shares the only useful firing tile with a
    // stronger attacker who cannot be healed by this medic.
    auto covered_attacker = main_output;
    covered_attacker.id = "covered";
    covered_attacker.facing = 'E';
    covered_attacker.local_range = { { 1, 0 } };
    covered_attacker.basic_attack_weight = 500;
    auto uncovered_attacker = covered_attacker;
    uncovered_attacker.id = "uncovered";
    uncovered_attacker.cell = { 3, 3 };
    uncovered_attacker.basic_attack_weight = 700;
    uncovered_attacker.accepts_direct_healing = false;
    covered_attacker.placement_cells = uncovered_attacker.placement_cells = { { 4, 2 }, { 3, 3 } };
    medic.local_range.push_back({ 2, 0 });
    const std::vector<BoardCell> boss_firing_cells { { 5, 2 } };
    const std::vector<BoardCell> firing_terrain { guard.cell, medic.cell, { 4, 2 }, { 3, 3 } };
    assert(boss_movement_attack_weight({ covered_attacker }, boss_firing_cells) == 500);
    assert(boss_movement_attack_weight({ medic, covered_attacker }, boss_firing_cells) == 2500);
    auto unobserved_facing = covered_attacker;
    unobserved_facing.facing_known = false;
    unobserved_facing.movable = false;
    assert(!range_covers(unobserved_facing, { 5, 2 }));
    assert(stationary_boss_attackers({ unobserved_facing }, boss_firing_cells) == 0);
    assert(stationary_boss_attackers({ unobserved_facing }, { { 4, 2 } }) == 1);
    const std::vector<BoardCell> surrounding_footprint { { 5, 2 }, { 4, 3 }, { 3, 2 }, { 4, 1 } };
    assert(stationary_boss_attackers({ unobserved_facing }, surrounding_footprint) == 1);
    assert(stationary_boss_attack_weight({ unobserved_facing }, surrounding_footprint) == 500);
    auto after_synthesis = unobserved_facing;
    after_synthesis.id = "伺夜";
    after_synthesis.movable = true;
    const std::vector<DeploymentUnit> boss_board { guard, medic, after_synthesis };
    const auto repair_boss_facing =
        propose_deployment(boss_board, one_lane, firing_terrain, 96, {}, boss_firing_cells, {}, {}, 1);
    assert(repair_boss_facing.improved && repair_boss_facing.boss_coverage_improvement == 500);
    assert(repair_boss_facing.units.back().facing_known && repair_boss_facing.units.back().facing == 'E');
    const auto repair_sequence = sequence_deployment(boss_board, repair_boss_facing.units);
    assert(repair_sequence.complete && repair_sequence.steps.size() == 1);
    assert(repair_sequence.steps.front().kind == DeploymentStepKind::Face);
    assert(repair_sequence.steps.front().unit == "伺夜");
    assert(sequence_deployment(boss_board, boss_board).steps.empty());
    auto unplanned_move = boss_board;
    unplanned_move.back().cell = { 3, 3 };
    assert(!sequence_deployment(boss_board, unplanned_move).complete);
    auto unknown_medic = medic;
    unknown_medic.facing_known = false;
    assert(boss_movement_attack_weight({ unknown_medic, covered_attacker }, boss_firing_cells) == 500);
    auto skill_attacker = covered_attacker;
    skill_attacker.local_range = { { 0, 1 } };
    skill_attacker.boss_skill_attack_range = { { 1, 0 } };
    skill_attacker.boss_skill_attack_uptime_percent = 40;
    assert(boss_movement_attack_weight({ skill_attacker }, boss_firing_cells) == 200);
    assert(boss_movement_attack_weight({ medic, skill_attacker }, boss_firing_cells) == 1000);
    assert(boss_movement_attack_weight({ medic, skill_attacker }, {}) == 0);
    skill_attacker.facing_known = false;
    assert(boss_movement_attack_weight({ medic, skill_attacker }, boss_firing_cells) == 0);
    // The m06 Boss battle placed elite Młynar at (7,4), facing east.
    // His default skill unlocks at 25 seconds and reaches the footprint.
    const auto m06 = terrain_layout_model("m06", true);
    assert(m06);
    auto mlynar = member("玛恩纳", { 7, 4 }, 'E', true, PlacementRole::Ranged, *m06);
    mlynar.damage_output = false;
    mlynar.block_count = 0;
    mlynar.basic_attack_weight = season_basic_attack_weight(*season_combat_stats(mlynar.id, true), {}, true);
    const auto mlynar_window = conditional_skill_attack_window(mlynar.id, true, 30.0);
    assert(
        mlynar_window.possible && mlynar_window.first_activation_seconds == 25.0 &&
        mlynar_window.active_seconds == 5.0);
    mlynar.boss_skill_attack_range.assign(mlynar_window.attack_range.begin(), mlynar_window.attack_range.end());
    mlynar.boss_skill_attack_uptime_percent = static_cast<int>(mlynar_window.active_seconds * 100 / 30.0);
    const std::vector<BoardCell> sami_opening { { 8, 3 }, { 9, 3 }, { 8, 2 } };
    assert(stationary_boss_attack_weight({ mlynar }, sami_opening) == 0);
    assert(boss_conditional_skill_covers(mlynar, sami_opening));
    assert(
        boss_movement_attack_weight({ mlynar }, { { 8, 3 } }) ==
        *mlynar.basic_attack_weight * mlynar.boss_skill_attack_uptime_percent / 100);
    mlynar.facing = 'W';
    assert(!boss_conditional_skill_covers(mlynar, sami_opening));
    mlynar.facing = 'E';
    mlynar.facing_known = false;
    mlynar.placement_cells = { mlynar.cell };
    assert(!boss_conditional_skill_covers(mlynar, sami_opening));
    const auto skill_facing_repair =
        propose_deployment({ mlynar }, m06->lanes, m06->buildable, 32, {}, sami_opening, {}, {}, 1);
    assert(skill_facing_repair.improved && skill_facing_repair.boss_estimated_attack_improvement > 0);
    const auto skill_facing_steps = sequence_deployment({ mlynar }, skill_facing_repair.units);
    assert(skill_facing_steps.complete && skill_facing_steps.steps.size() == 1);
    assert(skill_facing_steps.steps.front().kind == DeploymentStepKind::Face);
    assert(stationary_boss_attackers(skill_facing_repair.units, sami_opening) == 0);
    mlynar.facing_known = true;
    mlynar.holds_position = false;
    assert(!boss_conditional_skill_covers(mlynar, sami_opening));
    assert(!conditional_skill_attack_window(mlynar.id, false, 30.0).possible);

    const auto sustain_plan = propose_deployment(
        { guard, medic, covered_attacker, uncovered_attacker },
        one_lane,
        firing_terrain,
        96,
        {},
        boss_firing_cells);
    assert(sustain_plan.input_complete && sustain_plan.units[2].cell == covered_attacker.cell);
    assert(stationary_boss_attack_weight(sustain_plan.units, boss_firing_cells) == 500);
    const auto without_healing = propose_deployment(
        { guard, covered_attacker, uncovered_attacker },
        one_lane,
        firing_terrain,
        96,
        {},
        boss_firing_cells);
    assert(without_healing.units[2].cell == covered_attacker.cell && without_healing.boss_coverage_improvement == 200);
    assert(without_healing.boss_sustained_attack_improvement > 0);

    const std::vector<DeploymentLane> trap_routes {
        { "north", { { 6, 1 }, { 5, 1 }, { 4, 1 }, { 3, 1 }, { 2, 1 } }, 0, 2, 2 },
        { "south", { { 6, 3 }, { 5, 3 }, { 4, 3 }, { 3, 3 }, { 2, 3 } }, 0, 2, 2 },
    };
    auto north_blocker = guard;
    north_blocker.cell = { 4, 1 };
    auto south_blocker = north_blocker;
    south_blocker.cell = { 4, 3 };
    auto forward_output = covered_attacker;
    forward_output.cell = { 5, 2 };
    forward_output.facing = 'N';
    forward_output.local_range = { { 1, 0 } };
    const std::vector<DeploymentUnit> trap_field { north_blocker, south_blocker, forward_output };
    assert(fear_trap_charge_count(true, 4, 0) == 0);
    assert(fear_trap_charge_count(true, 4, 4) == 4);
    assert(!fear_trap_charge_count(true, 4, 5));
    assert(!fear_trap_charge_count(true, 4, std::nullopt));
    assert(fear_trap_charge_count(false, 4, std::nullopt) == 0);
    assert(fear_trap_charge_count(true, 1, std::nullopt) == 1);
    const auto trap_priority = [&](BoardCell cell, const std::set<BoardCell>& traps = {}) {
        return fear_trap_route_priority(cell, trap_routes, trap_field, traps);
    };
    assert(trap_priority({ 5, 1 }) > trap_priority({ 3, 1 }));
    assert(trap_priority({ 5, 1 }) > trap_priority({ 6, 1 }));
    assert(trap_priority({ 5, 1 }) > trap_priority({ 5, 3 }));
    assert(trap_priority({ 5, 3 }, { { 5, 1 } }) > trap_priority({ 6, 1 }, { { 5, 1 } }));
    assert(!trap_priority({ 5, 1 }, { { 5, 1 } }));
    assert(!trap_priority({ 4, 1 }) && !trap_priority({ 1, 4 }));
    std::cout << "fixed-boss coverage, fallback, guard and cached continuation checks passed\n";
}
