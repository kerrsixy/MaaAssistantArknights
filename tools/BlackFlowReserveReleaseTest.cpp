#include "AsstCaller.h"
#include "Config/Roguelike/BlackFlow/BlackFlowStrategyConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowPlanner.h"
#include "Task/Roguelike/BlackFlow/BlackFlowReserveReleaseProof.h"
#include <filesystem>
#include <fstream>
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path repo(argv[1]), candidate(argv[2]), output(argv[3]);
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
    check(BlackFlowStrategy.load(candidate / L"strategy03450.json"), "actual strategy parser");
    const auto parsed = BlackFlowStrategy.resolve_profile("ending1");
    check(parsed.has_value(), "actual ending1 profile");
    if (!parsed) {
        return 4;
    }
    const auto it =
        std::ranges::find_if(parsed->reserves, [](const auto& r) { return r.id == "keep_full_map_before_floor4"; });
    check(it != parsed->reserves.end(), "actual reserve selected");
    if (it == parsed->reserves.end()) {
        return 5;
    }
    ResourceReserve reserve = *it;
    ResourceRegistry resources;
    MapSnapshot map;
    std::vector<NodeId> ids;
    for (int col = 0; col < 4; ++col) {
        Node n;
        n.id = *make_stable_node_id(3, { 1, col });
        n.floor = 3;
        n.position = { 1, col };
        n.type = col == 3 ? NodeType::BattleBoss : NodeType::Incident;
        n.name = col == 3 ? "boss" : "growth";
        n.identity_state = NodeIdentityState::Classified;
        n.identity_revealed = true;
        n.traversal = default_traversal_for(n.type);
        map.upsert_node(n);
        ids.push_back(n.id);
        if (col > 0) {
            map.upsert_edge({ ids[col - 1], n.id, EdgeKnowledge::Confirmed, {} });
        }
    }
    const auto step = [&](NodeId from, NodeId to, MovementKind kind, int before, int cost) {
        MoveCandidate m;
        m.source = from;
        m.target = m.landing = to;
        m.movement = kind;
        m.path = { to };
        m.possible_landings = { to };
        m.action_point_requirement = 1;
        return PlannedRouteStep { m, before, cost, 0, before - cost };
    };
    RunState initial;
    initial.floor = 3;
    initial.current_node = ids[0];
    initial.resources.action_points = 7;
    initial.resources.movement_charges[MovementKind::M08] = 1;
    RunState terminal = initial;
    terminal.current_node = ids[3];
    terminal.resources.action_points = 6;
    terminal.resources.movement_charges[MovementKind::M08] = 0;
    std::vector<PlannedRouteStep> valid { step(ids[0], ids[1], MovementKind::Walk, 7, 1),
                                          step(ids[1], ids[3], MovementKind::M08, 6, 0) };
    const auto proof = [&](const RunState& start,
                           const RunState& end,
                           const std::vector<PlannedRouteStep>& steps,
                           bool complete = true) {
        return route_last_spend_released(resources, reserve, map, start, end, steps, complete);
    };
    check(proof(initial, terminal, valid), "walk growth then actual last group-spend on Boss proves exemption");
    auto wrong_last = std::vector { step(ids[0], ids[1], MovementKind::M08, 7, 0),
                                    step(ids[1], ids[2], MovementKind::Walk, 7, 1),
                                    step(ids[2], ids[3], MovementKind::Walk, 6, 1) };
    auto wrong_terminal = terminal;
    wrong_terminal.resources.action_points = 5;
    check(
        !proof(initial, wrong_terminal, wrong_last),
        "M08 incident then WalkBoss cannot claim terminal-node exemption");
    check(!proof(initial, terminal, valid, false), "incomplete route cannot publish proof");
    auto unknown = map;
    Node unknown_node = *map.find_node(ids[1]);
    unknown_node.identity_revealed = false;
    unknown.upsert_node(unknown_node);
    check(
        !route_last_spend_released(resources, reserve, unknown, initial, terminal, valid, true),
        "unknown intermediate identity fails closed");
    auto random = valid;
    random[0].move.possible_landings.push_back(ids[2]);
    check(!proof(initial, terminal, random), "multi-landing unresolved step fails closed");
    auto mismatch = terminal;
    mismatch.resources.movement_charges[MovementKind::M08] = 1;
    check(!proof(initial, mismatch, valid), "graph terminal inventory must equal replayed known spends");
    auto no_charge = initial;
    no_charge.resources.movement_charges.clear();
    check(!proof(no_charge, terminal, valid), "absent positive charge cannot be borrowed");
    const auto original_release = reserve.release_if;
    reserve.release_if.constant = false;
    reserve.release_if.kind = ConditionKind::Constant;
    check(!proof(initial, terminal, valid), "ordinary future depletion without release rule is rejected");
    reserve.release_if = original_release;
    reserve.minimum = 2;
    check(!proof(initial, terminal, valid), "before-spend below minimum rejects");
    auto double_stock = initial;
    double_stock.resources.movement_charges[MovementKind::M08] = 2;
    auto double_terminal = terminal;
    double_terminal.resources.movement_charges[MovementKind::M08] = 1;
    check(proof(double_stock, double_terminal, valid), "minimum2 before Boss spend2to1 satisfies original release");
    reserve.minimum = 1;
    auto mixed = initial;
    mixed.resources.movement_charges[MovementKind::M11] = 1;
    auto mixed_end = terminal;
    mixed_end.resources.movement_charges[MovementKind::M11] = 0;
    mixed_end.resources.action_points = 5;
    auto mixed_steps = std::vector { step(ids[0], ids[1], MovementKind::Walk, 7, 1),
                                     step(ids[1], ids[2], MovementKind::M11, 6, 1),
                                     step(ids[2], ids[3], MovementKind::M08, 5, 0) };
    check(proof(mixed, mixed_end, mixed_steps), "same resource group across different kinds uses actual last spend");
    auto wrong_group = initial;
    wrong_group.resources.movement_charges[MovementKind::M01] = 1;
    auto wrong_group_end = terminal;
    wrong_group_end.resources.movement_charges[MovementKind::M01] = 0;
    wrong_group_end.resources.action_points = 6;
    auto other_last = std::vector { step(ids[0], ids[1], MovementKind::M08, 7, 0),
                                    step(ids[1], ids[2], MovementKind::Walk, 7, 1),
                                    step(ids[2], ids[3], MovementKind::M01, 6, 0) };
    check(
        !proof(wrong_group, wrong_group_end, other_last),
        "different-resource final move to Boss does not release earlier M08 incident spend");
    Condition absent;
    absent.kind = ConditionKind::Predicate;
    absent.fact = "candidate.unobserved_future_fact";
    Condition negation;
    negation.kind = ConditionKind::Not;
    negation.children = { absent };
    reserve.release_if = negation;
    check(!proof(initial, terminal, valid), "not-of-unknown predicate cannot manufacture release");
    reserve.release_if = original_release;
    const auto known_resource = reserve.resource;
    reserve.resource = "unknown_resource";
    check(!proof(initial, terminal, valid), "unknown resource cannot have proof");
    reserve.resource = known_resource;

    ResolvedPolicy policy;
    policy.reserves = { reserve };
    Milestone growth;
    growth.id = "controlled_growth";
    growth.kind = MilestoneKind::Preferred;
    growth.floor_begin = growth.floor_end = 3;
    growth.weight = 10;
    growth.required_count = 99;
    policy.milestones = { growth };
    FactStore facts;
    facts.set("current_floor", std::int64_t { 3 });
    facts.set("persistent_full_map_count", std::int64_t { 1 });
    MissionState mission;
    PolicyExecutor executor;
    PolicyCandidate walk;
    walk.move = valid.front().move;
    walk.safe = walk.legal = true;
    walk.facts.set("candidate.node_type", std::string("incident"));
    walk.facts.set("route.resources.complete", true);
    walk.facts.set(ResourceRegistry::route_resource_fact_key(reserve.resource), std::int64_t { 0 });
    walk.facts.set(route_reserve_release_fact_key(reserve.id), proof(initial, terminal, valid));
    walk.milestone_progress[growth.id] = 1;
    PolicyCandidate boss;
    boss.move = valid.back().move;
    boss.safe = boss.legal = true;
    boss.facts.set("candidate.node_type", std::string("battle_boss"));
    const auto select = [&](const PolicyCandidate& candidate) {
        return executor.choose(policy, facts, mission, initial, resources, {}, std::vector { candidate, boss });
    };
    auto decision = select(walk);
    check(
        decision.selected && decision.selected->movement == MovementKind::Walk && decision.eligible_candidates == 2,
        "actual Policy consumes producer proof rather than discarding walk growth");
    auto unproven = walk;
    unproven.facts.erase(route_reserve_release_fact_key(reserve.id));
    decision = select(unproven);
    check(
        decision.eligible_candidates == 1 && decision.selected->movement == MovementKind::M08,
        "absent proof keeps original full-route reserve");
    auto incomplete = walk;
    incomplete.facts.set("route.resources.complete", false);
    decision = select(incomplete);
    check(decision.eligible_candidates == 1, "complete flag remains required");
    auto current_spend = walk;
    current_spend.move = valid.back().move;
    current_spend.facts.set("candidate.node_type", std::string("incident"));
    decision = select(current_spend);
    check(decision.eligible_candidates == 1, "proof cannot excuse current nonBoss drop below minimum");
    auto not_all = walk;
    const bool every_outcome = proof(initial, terminal, valid) && proof(initial, wrong_terminal, wrong_last);
    not_all.facts.set(route_reserve_release_fact_key(reserve.id), every_outcome);
    decision = select(not_all);
    check(
        !every_outcome && decision.eligible_candidates == 1,
        "one invalid outcome cannot be promoted to all-outcome proof");

    json::value map_result = nullptr;
    const auto fixture = json::open(candidate / L"r17d_map.json");
    check(fixture.has_value(), "real R17d whitelist map loads");
    if (fixture) {
        MapObservationBatch batch;
        batch.floor = 3;
        batch.coverage = ObservationCoverage::FullMap;
        for (const auto& row : fixture->at("nodes").as_array()) {
            ObservedNode n;
            n.position = { row.get("row", 0), row.get("column", 0) };
            n.type = node_type_from_string(row.at("type").as_string());
            n.name = row.at("name").as_string();
            const auto identity = row.get("identity_state", std::string());
            n.identity_state = identity == "classified" ? NodeIdentityState::Classified
                               : identity == "hidden"   ? NodeIdentityState::Hidden
                                                        : NodeIdentityState::Unclassified;
            n.identity_revealed = row.get("identity_revealed", false);
            const auto progress = row.get("progress", std::string());
            n.progress = progress == "completed" ? NodeProgress::Completed
                         : progress == "removed" ? NodeProgress::Removed
                                                 : NodeProgress::Active;
            batch.nodes.push_back(n);
        }
        for (const auto& row : fixture->at("edges").as_array()) {
            GridPosition a { static_cast<int>(row.at(0).at(0).as_integer()),
                             static_cast<int>(row.at(0).at(1).as_integer()) };
            GridPosition b { static_cast<int>(row.at(1).at(0).as_integer()),
                             static_cast<int>(row.at(1).at(1).as_integer()) };
            batch.edges.push_back({ a, b, EdgeKnowledge::Confirmed, {} });
        }
        NormalizedMap actual;
        std::string error;
        check(actual.merge(batch, &error), "actual Model accepts actual29nodes32edges");
        RunState run = initial;
        run.current_node = *make_stable_node_id(3, { 1, 4 });
        run.resources.hope = 4;
        run.resources.ingots = 9;
        run.resources.goal_life = 10;
        BlackFlowPlanRequest req;
        req.map = &actual.snapshot();
        req.run = &run;
        req.policy = &*parsed;
        req.facts = &facts;
        req.mission = &mission;
        req.strategy_terminal_nodes.insert(*make_stable_node_id(3, { 4, 0 }));
        const auto plan = BlackFlowPlanner {}.plan(req);
        check(static_cast<bool>(plan), "actual Planner has controlled R17d executable route");
        check(
            plan && plan.decision.selected->movement == MovementKind::Walk,
            "actual Planner permits growth before legal future Boss item release");
        map_result = json::object { { "valid", static_cast<bool>(plan) },
                                    { "time_exhausted", plan.route_search_time_exhausted },
                                    { "eligible", plan.decision.eligible_candidates } };
        if (plan.decision.selected) {
            const auto* target = actual.snapshot().find_node(plan.decision.selected->target);
            map_result["movement"] = std::string(to_string(plan.decision.selected->movement));
            map_result["target_row"] = target->position.row;
            map_result["target_column"] = target->position.column;
        }
    }
    json::value result = json::object { { "checks", checks },
                                        { "failures", failures },
                                        { "whole_map_controlled", map_result },
                                        { "input_count", 0 },
                                        { "real_complete_inventory_reproduced", false },
                                        { "original32_assertions_changed", false } };
    std::ofstream(output / L"reserve_boss_release.json") << result.to_string();
    std::cout << "RESERVE_BOSS_RELEASE checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
