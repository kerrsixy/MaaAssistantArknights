#include "AsstCaller.h"
#include "Config/Roguelike/BlackFlow/BlackFlowStrategyConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowPlanner.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

// Offline counterfactual only. No Assistant instance, controller or task input.
int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::blackflow;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), fixture(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* label) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cout << "FAIL " << label << '\n';
        }
    };
    const auto document = json::open(fixture / L"map_whitelist.json");
    check(document.has_value(), "real N19 D10 map whitelist loads");
    if (!document) {
        return 4;
    }
    const auto position = [](const json::value& value) {
        return GridPosition { static_cast<int>(value.at(0).as_integer()), static_cast<int>(value.at(1).as_integer()) };
    };
    MapObservationBatch observation;
    observation.floor = 3;
    observation.coverage = ObservationCoverage::FullMap;
    for (const auto& row : document->at("nodes").as_array()) {
        ObservedNode node;
        node.position = { row.get("row", 0), row.get("column", 0) };
        node.type = node_type_from_string(row.at("type").as_string());
        node.name = row.at("name").as_string();
        const auto identity = row.at("identity_state").as_string();
        node.identity_state = identity == "classified" ? NodeIdentityState::Classified
                              : identity == "hidden"   ? NodeIdentityState::Hidden
                                                       : NodeIdentityState::Unclassified;
        node.identity_revealed = row.get("identity_revealed", false);
        const auto progress = row.at("progress").as_string();
        node.progress = progress == "completed" ? NodeProgress::Completed
                        : progress == "removed" ? NodeProgress::Removed
                                                : NodeProgress::Active;
        observation.nodes.push_back(std::move(node));
    }
    for (const auto& edge : document->at("edges").as_array()) {
        observation.edges.push_back({ position(edge.at(0)), position(edge.at(1)), EdgeKnowledge::Confirmed, {} });
    }
    NormalizedMap normalized;
    std::string error;
    check(normalized.merge(observation, &error), "real26node28edge map passes actual Model");
    if (!error.empty()) {
        std::cout << "MODEL_ERROR " << error << '\n';
        return 5;
    }
    const auto& map = normalized.snapshot();
    RunState run;
    run.floor = 3;
    run.current_node = *make_stable_node_id(3, position(document->at("source")));
    run.resources.action_points = static_cast<int>(document->at("AP").as_integer());
    run.resources.goal_life = static_cast<int>(document->at("goal_life").as_integer());
    // Controlled lower-bound stock from the two movement kinds in the actual projected route.
    // Not a reconstruction of all live inventory or its remaining charges.
    for (auto kind : { MovementKind::M02, MovementKind::M04 }) {
        run.resources.movement_charges[kind] = 1;
        run.resources.movement_pieces[kind] = 1;
    }
    FactStore facts;
    facts.set("current_floor", std::int64_t { 3 });
    facts.set("action_points", std::int64_t { 6 });
    facts.set("goal_life_known", true);
    facts.set("goal_life", std::int64_t { 7 });
    const auto duel_id = *make_stable_node_id(3, { 4, 2 });
    const auto* actual_duel = map.find_node(duel_id);
    check(actual_duel && actual_duel->type == NodeType::Duel, "actual adjacent Duel retained in map");
    if (!actual_duel) {
        return 6;
    }
    OnDemandStateGraph graph;
    check(graph.initialize(map, run, {}, &error), "actual state graph initializes");
    const auto* actions = graph.actions(graph.initial_state(), &error);
    check(
        actions && std::ranges::any_of(
                       *actions,
                       [&](const auto& action) {
                           return action.candidate.target == duel_id && action.candidate.movement == MovementKind::Walk;
                       }),
        "Duel remains a legal walk transit action rather than a forbidden node");
    json::array results;
    for (const char* profile : { "ending1", "ending2", "ending3" }) {
        check(BlackFlowStrategy.load(fixture / L"strategy_baseline.json"), "actual baseline parser");
        const auto baseline = BlackFlowStrategy.resolve_profile(profile);
        check(BlackFlowStrategy.load(fixture / L"strategy_candidate.json"), "actual candidate parser");
        const auto candidate = BlackFlowStrategy.resolve_profile(profile);
        check(baseline && candidate, "actual profile resolves without duplicate milestone ids");
        if (!baseline || !candidate) {
            return 7;
        }
        check(
            baseline->rules.size() == candidate->rules.size() &&
                baseline->reserves.size() == candidate->reserves.size() &&
                baseline->milestones.size() == candidate->milestones.size(),
            "no hard rule reserve or milestone added or removed");
        const auto find = [](const ResolvedPolicy& policy, const char* id) -> const Milestone& {
            return *std::ranges::find(policy.milestones, id, &Milestone::id);
        };
        for (const char* id : { "ending1_late_combat", "ending1_non_empty_reward_density" }) {
            const auto& old_goal = find(*baseline, id);
            const auto& new_goal = find(*candidate, id);
            check(
                old_goal.selector.matches(*actual_duel) && !new_goal.selector.matches(*actual_duel),
                "current auto-avoid Duel earns no new combat or density contribution");
            check(
                old_goal.weight == new_goal.weight &&
                    old_goal.minimum_reward_weight() == new_goal.minimum_reward_weight() &&
                    old_goal.floor_begin == new_goal.floor_begin && old_goal.floor_end == new_goal.floor_end,
                "preference units and floor windows unchanged");
            for (auto type : { NodeType::BattleNormal,
                               NodeType::BattleElite,
                               NodeType::HideBattle,
                               NodeType::Final,
                               NodeType::BattleBoss,
                               NodeType::Shop,
                               NodeType::Empty }) {
                auto node = *actual_duel;
                node.type = type;
                check(
                    old_goal.selector.matches(node) == new_goal.selector.matches(node),
                    "ordinary combat shop empty and exit selectors remain unchanged");
            }
            int old_count = 0, new_count = 0;
            for (const auto& target : document->at("frozen_route").as_array()) {
                const auto* node = map.find_node(*make_stable_node_id(3, position(target)));
                check(node != nullptr, "real projected route target exists");
                if (node) {
                    old_count += milestone_matches_node(old_goal, *node);
                    new_count += milestone_matches_node(new_goal, *node);
                }
            }
            check(old_count == new_count + 1, "same frozen D10 route loses exactly its declined Duel count");
        }
        MissionState avoided;
        avoided.refresh(candidate->milestones, 3, facts);
        auto completed_duel = *actual_duel;
        completed_duel.progress = NodeProgress::Completed;
        avoided.record_node(candidate->milestones, facts, completed_duel);
        check(
            avoided.progress("ending1_late_combat") == 0 && avoided.progress("ending1_non_empty_reward_density") == 0,
            "configured avoidance cannot gain combat or density through generic interaction completion");
        auto completed_normal = completed_duel;
        completed_normal.type = NodeType::BattleNormal;
        MissionState normal;
        normal.refresh(candidate->milestones, 3, facts);
        normal.record_node(candidate->milestones, facts, completed_normal);
        check(
            normal.progress("ending1_late_combat") == 1 && normal.progress("ending1_non_empty_reward_density") == 1,
            "actual mission API still credits an ordinary completed combat");
        const auto plan = [&](const ResolvedPolicy& policy) {
            MissionState mission;
            mission.refresh(policy.milestones, 3, facts);
            BlackFlowPlanRequest request;
            request.map = &map;
            request.run = &run;
            request.policy = &policy;
            request.facts = &facts;
            request.mission = &mission;
            return BlackFlowPlanner {}.plan(request);
        };
        const auto old_plan = plan(*baseline);
        const auto new_plan = plan(*candidate);
        check(old_plan && new_plan, "old and new real-map planners retain an executable exit route");
        json::value record = json::object { { "profile", profile },
                                            { "baseline_valid", static_cast<bool>(old_plan) },
                                            { "candidate_valid", static_cast<bool>(new_plan) },
                                            { "baseline_search_timeout", old_plan.route_search_time_exhausted },
                                            { "candidate_search_timeout", new_plan.route_search_time_exhausted } };
        for (const auto& [name, selected] :
             { std::pair { "baseline", &old_plan }, std::pair { "candidate", &new_plan } }) {
            if (selected->decision.selected) {
                const auto* target = map.find_node(selected->decision.selected->target);
                record[std::string(name) + "_target_type"] = std::string(to_string(target->type));
                record[std::string(name) + "_target_row"] = target->position.row;
                record[std::string(name) + "_target_column"] = target->position.column;
                record[std::string(name) + "_eligible"] = selected->decision.eligible_candidates;
                record[std::string(name) + "_metric"] = selected->decision.decisive_metric;
            }
        }
        results.emplace_back(std::move(record));
    }
    json::value result = json::object { { "checks", checks },
                                        { "failures", failures },
                                        { "cases", std::move(results) },
                                        { "controller_inputs", 0 },
                                        { "full_live_inventory_reproduced", false },
                                        { "Duel_enabled", false },
                                        { "real_battle_reward_or_victory_proven", false } };
    std::ofstream(output / L"duel_auto_avoid_growth.json") << result.to_string();
    std::cout << "DUEL_AUTO_AVOID_GROWTH " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
