#include <iostream>

#include "Config/Roguelike/BlackFlow/BlackFlowStrategyConfig.h"
#include "Config/Roguelike/RoguelikeShoppingConfig.h"
#include "Task/Roguelike/BlackFlow/BlackFlowPlanner.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSafetyValue.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSession.h"
#include "Utils/Platform.hpp"

int main()
{
    using namespace asst::blackflow;
    int checks = 0, failures = 0;
    const auto expect = [&](bool value, const char* label) {
        ++checks;
        if (!value) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };
    const GridPosition start { 0, 0 }, first { 0, 1 }, second { 0, 2 }, end { 0, 3 };
    const GridPosition remote1 { 3, 0 }, remote2 { 3, 1 }, remote3 { 3, 2 };
    const std::vector<GridPosition> positions { start,   first,   second,  end,      { 1, 0 }, { 2, 0 },
                                                remote1, remote2, remote3, { 2, 2 }, { 1, 2 } };
    MapObservationBatch batch;
    batch.floor = 3;
    for (const auto position : positions) {
        ObservedNode node;
        node.position = position;
        node.type = position == end ? NodeType::Final
                    : position == first || position == second || position == remote1 || position == remote2 ||
                            position == remote3
                        ? NodeType::Incident
                        : NodeType::Empty;
        node.name = position == start ? "start" : position == end ? "exit" : "reward";
        node.identity_state = NodeIdentityState::Classified;
        node.identity_revealed = node.identity_from_template = true;
        batch.nodes.push_back(node);
    }
    const auto edge = [&](GridPosition first_point, GridPosition second_point) {
        batch.edges.push_back({ first_point, second_point, EdgeKnowledge::Confirmed, {} });
    };
    edge(start, first);
    edge(first, second);
    edge(second, end);
    edge(start, { 1, 0 });
    edge({ 1, 0 }, { 2, 0 });
    edge({ 2, 0 }, remote1);
    edge(remote1, remote2);
    edge(remote2, remote3);
    edge(remote3, { 2, 2 });
    edge({ 2, 2 }, { 1, 2 });
    edge({ 1, 2 }, second);
    NormalizedMap map;
    std::string error;
    expect(map.merge(batch, &error), "merge a near reward route and a connected long alternative");
    RunState run;
    run.floor = 3;
    run.current_node = *make_stable_node_id(3, start);
    run.resources.action_points = 4;
    run.resources.movement_charges[MovementKind::M11] = 3;
    run.resources.movement_pieces[MovementKind::M11] = 1;
    ResolvedPolicy policy;
    Milestone reward;
    reward.id = "optional_rewards";
    reward.kind = MilestoneKind::Preferred;
    reward.floor_begin = reward.floor_end = 3;
    reward.required_count = 99;
    reward.weight = 2;
    reward.selector.node_types = { NodeType::Incident };
    policy.milestones.push_back(reward);
    FactStore facts;
    MissionState mission;
    BlackFlowPlanRequest request;
    request.map = &map.snapshot();
    request.run = &run;
    request.policy = &policy;
    request.facts = &facts;
    request.mission = &mission;
    request.route_search.time_budget_ms = 5000;
    request.route_search.expansions_per_root = 512;
    BlackFlowPlanner planner;
    const auto low = planner.plan(request);
    expect(static_cast<bool>(low), "small optional reward gain has a complete exit route");
    int low_uses = 0;
    for (const auto& step : low.decision.planned_route_steps) {
        low_uses += step.move.movement != MovementKind::Walk;
    }
    std::cout << "LOW_REWARD first=" << (low ? low.decision.selected->action_id : low.error)
              << " processing=" << low_uses << '\n';
    expect(
        low && low.decision.selected->movement == MovementKind::Walk &&
            low.decision.selected->target == *make_stable_node_id(3, first),
        "hypothetical distance to remote rewards cannot make the near walk worse");
    expect(low_uses == 0, "small additional reward does not spend persistent moves without net benefit");
    policy.milestones.front().weight = 20;
    const auto high = planner.plan(request);
    expect(static_cast<bool>(high), "large reward gain remains reachable");
    const auto progress = high.decision.planned_milestone_progress.find(reward.id);
    expect(
        high && progress != high.decision.planned_milestone_progress.end() && progress->second >= 3,
        "a real large reward gain may justify extra movement resources");
    policy.milestones.front().reward_weight_min = 0;
    const auto uncertain = planner.plan(request);
    expect(static_cast<bool>(uncertain), "unknown reward upside retains a complete exit route");
    int uncertain_uses = 0;
    for (const auto& step : uncertain.decision.planned_route_steps) {
        uncertain_uses += step.move.movement != MovementKind::Walk;
    }
    expect(
        uncertain && uncertain.decision.selected->movement == MovementKind::Walk && uncertain_uses == 0,
        "a zero lower bound does not spend persistent charges as guaranteed large rewards");

    // This map can prove its exit before exploring all the reward detours.
    request.maximum_states = 128;
    const auto limited = planner.plan(request);
    expect(
        limited && limited.decision.reason_category == DecisionReasonCategory::SafetyFallback &&
            limited.decision.decisive_rule_id == "route_scoring_limit" &&
            limited.decision.selected->action_id == limited.safety.first_action &&
            limited.decision.selected->action_point_requirement <= run.resources.action_points,
        "route scoring exhaustion preserves the already proved first move");
    request.maximum_states = 400'000;

    using namespace asst;
    if (!RoguelikeShopping.load(utils::path("resource/roguelike/BlackFlow/shopping.json")) ||
        !BlackFlowStrategy.load(utils::path("resource/roguelike/BlackFlow/strategy.json"))) {
        return 2;
    }
    const auto ending1 = BlackFlowStrategy.resolve_profile("ending1");
    if (!ending1) {
        return 3;
    }
    const GridPosition floor_five_boss { 2, 1 };
    const GridPosition floor_five_shop { 1, 2 };
    const GridPosition floor_five_bridge { 2, 2 };
    const GridPosition floor_five_start { 1, 1 };
    MapObservationBatch floor_five;
    floor_five.floor = 5;
    const auto add_floor_five_node = [&](GridPosition position, NodeType type, bool revealed) {
        ObservedNode node;
        node.position = position;
        node.type = type;
        node.identity_state = NodeIdentityState::Classified;
        node.identity_revealed = node.identity_from_template = revealed;
        floor_five.nodes.emplace_back(std::move(node));
    };
    add_floor_five_node(floor_five_start, NodeType::Empty, true);
    add_floor_five_node(floor_five_boss, NodeType::BattleBoss, true);
    add_floor_five_node(floor_five_shop, NodeType::Shop, true);
    add_floor_five_node(floor_five_bridge, NodeType::Empty, true);
    floor_five.edges = {
        { floor_five_start, floor_five_boss, EdgeKnowledge::Confirmed, {} },
        { floor_five_start, floor_five_shop, EdgeKnowledge::Confirmed, {} },
        { floor_five_shop, floor_five_bridge, EdgeKnowledge::Confirmed, {} },
        { floor_five_bridge, floor_five_boss, EdgeKnowledge::Confirmed, {} },
    };
    NormalizedMap floor_five_map;
    expect(floor_five_map.merge(floor_five, &error), "merge floor five with a direct boss and a shop detour");
    RunState floor_five_run;
    floor_five_run.current_node = *make_stable_node_id(5, floor_five_start);
    floor_five_run.floor = 5;
    floor_five_run.resources.action_points = 7;
    floor_five_run.resources.goal_life = 9;
    floor_five_run.resources.ingots = 22;
    FactStore floor_five_facts;
    floor_five_facts.set("current_floor", std::int64_t { 5 });
    floor_five_facts.set("action_points", std::int64_t { 7 });
    floor_five_facts.set("goal_life_known", true);
    floor_five_facts.set("goal_life", std::int64_t { 9 });
    BlackFlowPlanRequest floor_five_request;
    floor_five_request.map = &floor_five_map.snapshot();
    floor_five_request.run = &floor_five_run;
    floor_five_request.policy = &*ending1;
    floor_five_request.facts = &floor_five_facts;
    floor_five_request.mission = &mission;
    floor_five_request.route_search.time_budget_ms = 5000;
    floor_five_request.route_search.total_expansions = 1;
    const NodeId shop_id = *make_stable_node_id(5, floor_five_shop);
    const NodeId boss_id = *make_stable_node_id(5, floor_five_boss);
    const auto floor_five_limited = planner.plan(floor_five_request);
    expect(
        floor_five_limited && floor_five_limited.route_search_expansions_exhausted &&
            floor_five_limited.decision.decisive_rule_id == "floor5_route_limit_safe_development" &&
            floor_five_limited.decision.selected->target == shop_id &&
            floor_five_limited.decision.selected->action_point_requirement < floor_five_run.resources.action_points,
        "floor five scoring exhaustion compares a known shop benefit and preserves a proved boss margin");
    floor_five_run.resources.action_points = 11;
    floor_five_facts.set("action_points", std::int64_t { 11 });
    floor_five_run.resources.goal_life = 5;
    floor_five_facts.set("goal_life", std::int64_t { 5 });
    floor_five_run.resources.ingots = 4;
    const auto ample_steps = planner.plan(floor_five_request);
    expect(
        ample_steps && ample_steps.route_search_expansions_exhausted &&
            ample_steps.decision.decisive_rule_id == "floor5_route_limit_safe_development" &&
            ample_steps.decision.selected->target == shop_id,
        "the observed eleven-point floor-five budget still compares useful recruitment detours on exhaustion");
    floor_five_request.route_search.total_expansions = 2000;
    const auto no_early_boss = planner.plan(floor_five_request);
    expect(
        no_early_boss && !no_early_boss.route_search_expansions_exhausted &&
            no_early_boss.decision.selected->target == shop_id,
        "an adjacent boss cannot displace a useful safe service with eleven points and completed route scoring");
    floor_five_request.route_search.total_expansions = 1;
    floor_five_run.resources.action_points = 7;
    floor_five_facts.set("action_points", std::int64_t { 7 });
    floor_five_run.resources.goal_life = 9;
    floor_five_facts.set("goal_life", std::int64_t { 9 });
    floor_five_run.resources.ingots = 0;
    const auto no_purchase = planner.plan(floor_five_request);
    expect(
        no_purchase && no_purchase.decision.selected->target == boss_id &&
            no_purchase.decision.decisive_rule_id != "floor5_route_limit_safe_development",
        "a shop without purchasing power is no reason to defer the boss");
    floor_five_run.resources.ingots = 22;
    floor_five_run.resources.goal_life = 2;
    floor_five_facts.set("goal_life", std::int64_t { 2 });
    const auto fragile = planner.plan(floor_five_request);
    expect(
        fragile && fragile.decision.selected->target == boss_id,
        "critical life keeps the direct boss available despite a known detour");
    floor_five_run.resources.goal_life = 9;
    floor_five_facts.set("goal_life", std::int64_t { 9 });
    floor_five_run.resources.action_points = 2;
    floor_five_facts.set("action_points", std::int64_t { 2 });
    const auto short_on_steps = planner.plan(floor_five_request);
    expect(
        short_on_steps && short_on_steps.decision.selected->target == boss_id,
        "short action-point budget still prioritizes the direct boss");

    RunState sample_run;
    sample_run.floor = 1;
    sample_run.resources.action_points = 3;
    PolicyCandidate exit_walk;
    exit_walk.safe = true;
    exit_walk.move.action_id = "exit_walk";
    exit_walk.move.predicted_action_point_cost = 2;
    exit_walk.facts.set("candidate.node_type", std::string("final"));
    exit_walk.facts.set("candidate.combat", false);
    auto exit_processing = exit_walk;
    exit_processing.move.action_id = "exit_processing";
    exit_processing.move.movement = MovementKind::M11;
    exit_processing.move.predicted_action_point_cost = 1;
    exit_processing.processing_move_count = exit_processing.persistent_processing_move_count = 1;
    auto emergency = exit_walk;
    emergency.move.action_id = "emergency_combat";
    emergency.facts.set("candidate.node_type", std::string("battle_elite"));
    emergency.facts.set("candidate.combat", true);
    emergency.battle_count = 1;
    emergency.milestone_progress.emplace("ending1_floor1_battles", 1);
    PolicyExecutor executor;
    const auto choose = [&](int life, bool known, const std::vector<PolicyCandidate>& candidates) {
        FactStore life_facts;
        life_facts.set("current_floor", static_cast<std::int64_t>(sample_run.floor));
        life_facts.set("action_points", static_cast<std::int64_t>(sample_run.resources.action_points));
        life_facts.set("goal_life_known", known);
        life_facts.set("goal_life", std::int64_t { life });
        return executor.choose(*ending1, life_facts, {}, sample_run, ResourceRegistry {}, {}, candidates);
    };
    const auto selected = [](const PolicyDecision& decision, const char* id) {
        return decision.selected && decision.selected->action_id == id;
    };
    const std::vector alternatives { emergency, exit_processing, exit_walk };
    expect(selected(choose(2, true, alternatives), "exit_walk"), "N10 floor 1 at two life takes the walking exit");
    const auto critical = choose(2, true, { emergency, exit_walk });
    expect(
        critical.decisive_rule_id == "ending1_critical_life_take_reachable_exit" &&
            critical.reason_category == DecisionReasonCategory::SafetyFallback,
        "the emergency combat loses on the safety rule before reward upside");
    expect(
        selected(choose(1, true, { emergency, exit_processing }), "exit_processing"),
        "critical life may use processing to enter the only direct exit");
    expect(selected(choose(3, true, alternatives), "emergency_combat"), "ordinary life keeps reward ranking");
    expect(selected(choose(2, false, alternatives), "emergency_combat"), "unknown life keeps reward ranking");
    exit_walk.safe = false;
    expect(
        selected(choose(2, true, { exit_walk, emergency }), "emergency_combat"),
        "an unsafe exit cannot displace the only safe continuation");

    auto hidden_battle = emergency;
    hidden_battle.move.action_id = "unknown_battle";
    hidden_battle.facts.set("candidate.node_type", std::string("hide_battle"));
    hidden_battle.milestone_progress = { { "ending1_late_combat", 1 } };
    auto door = exit_processing;
    door.move.action_id = "secret_passage";
    door.move.movement = MovementKind::M02;
    door.facts.set("candidate.node_type", std::string("door"));
    sample_run.floor = 4;
    expect(
        selected(choose(9, true, { door, hidden_battle }), "unknown_battle"),
        "floor four retains its existing development ranking");
    sample_run.floor = 5;
    const auto late_route = choose(9, true, { door, hidden_battle });
    expect(selected(late_route, "secret_passage"), "N10 floor five prefers the eligible secret passage");
    expect(late_route.decisive_rule_id == "ending1_floor5_avoid_hidden_combat", "the route reports its safety rule");
    door.safe = false;
    expect(
        selected(choose(9, true, { door, hidden_battle }), "unknown_battle"),
        "the only safe continuation remains eligible");

    auto boss = emergency;
    boss.move.action_id = "direct_boss";
    boss.facts.set("candidate.node_type", std::string("battle_boss"));
    boss.facts.set("candidate.boss", true);
    boss.facts.set("candidate.movement", std::string("walk"));
    boss.facts.set("candidate.move_edges", std::int64_t { 1 });
    boss.milestone_progress.clear();
    emergency.milestone_progress = { { "ending1_late_combat", 2 } };
    emergency.facts.set("candidate.boss", false);
    const auto direct = choose(9, true, { emergency, boss });
    expect(selected(direct, "direct_boss"), "floor five enters the eligible boss before an optional battle");
    expect(
        direct.decisive_rule_id == "ending1_floor5_take_reachable_boss",
        "the boss preference explains the route decision");
    boss.safe = false;
    expect(
        selected(choose(9, true, { boss, emergency }), "emergency_combat"),
        "an unsafe boss cannot displace the only safe continuation");
    boss.safe = true;
    sample_run.floor = 4;
    expect(
        selected(choose(9, true, { boss, emergency }), "emergency_combat"),
        "the final-floor rule does not change earlier development decisions");

    // The best observed N10 run used M08 with eight points remaining
    // before a safe one-step shop and then entered the boss underdeveloped.
    sample_run.floor = 5;
    sample_run.resources.action_points = 8;
    auto fly_to_boss = boss;
    fly_to_boss.move.action_id = "fly_to_boss";
    fly_to_boss.move.movement = MovementKind::M08;
    fly_to_boss.facts.set("candidate.movement", std::string(to_string(MovementKind::M08)));
    fly_to_boss.facts.set("candidate.move_edges", std::int64_t { 0 });
    auto shop = exit_walk;
    shop.safe = true;
    shop.move.action_id = "walk_to_shop";
    shop.facts.set("candidate.node_type", std::string("shop"));
    shop.facts.set("candidate.movement", std::string("walk"));
    shop.facts.set("candidate.move_edges", std::int64_t { 1 });
    shop.milestone_progress = { { "ending1_non_empty_reward_density", 2 } };
    const auto development = choose(9, true, { fly_to_boss, shop });
    expect(
        selected(development, "walk_to_shop") && development.decisive_rule_id != "ending1_floor5_take_reachable_boss",
        "eight points and a safe shopping route do not trigger a forced flight to the boss");
    expect(
        selected(choose(9, true, { fly_to_boss }), "fly_to_boss"),
        "processing can still reach the only eligible boss");
    sample_run.resources.action_points = 2;
    expect(
        selected(choose(9, true, { fly_to_boss, shop }), "fly_to_boss"),
        "a short action-point budget retains direct processing to the boss");

    auto structural_boss = fly_to_boss;
    structural_boss.move.action_id = "structural_boss";
    structural_boss.move.movement = MovementKind::M11;
    structural_boss.facts.set("candidate.movement", std::string(to_string(MovementKind::M11)));
    auto optional_combat = emergency;
    optional_combat.move.action_id = "optional_combat";
    optional_combat.facts.set("candidate.node_type", std::string("battle_normal"));
    sample_run.resources.action_points = 3;
    const auto short_route = choose(9, true, { optional_combat, structural_boss });
    expect(
        selected(short_route, "structural_boss") &&
            short_route.decisive_rule_id == "ending1_floor5_short_route_over_optional_combat",
        "R29 structural boss entry outranks a further normal battle with three points");
    expect(
        selected(choose(9, true, { structural_boss, shop }), "walk_to_shop"),
        "a known service can still win the normal value comparison");
    structural_boss.safe = false;
    expect(
        selected(choose(9, true, { structural_boss, optional_combat }), "optional_combat"),
        "an unconfirmed structural move cannot displace the only safe continuation");
    structural_boss.safe = true;
    sample_run.resources.action_points = 4;
    expect(
        selected(choose(9, true, { optional_combat, structural_boss }), "optional_combat"),
        "the short-route preference does not apply with more action points");

    sample_run.resources.action_points = 7;
    auto incident = shop;
    incident.move.action_id = "unrevealed_incident";
    incident.facts.set("candidate.node_type", std::string("incident"));
    incident.milestone_progress = { { "ending1_late_incident", 1 }, { "ending1_non_empty_reward_density", 3 } };
    const auto known_destination = choose(5, true, { incident, shop });
    expect(
        selected(known_destination, "walk_to_shop") &&
            known_destination.decisive_rule_id == "ending1_floor5_low_life_prefer_known_destinations",
        "five confirmed life prefers a known shop to a high value unrevealed incident");
    expect(
        selected(choose(6, true, { incident, shop }), "unrevealed_incident") &&
            selected(choose(5, false, { incident, shop }), "unrevealed_incident"),
        "healthy or unread life retains the ordinary reward comparison");
    expect(selected(choose(5, true, { incident }), "unrevealed_incident"), "the last viable incident remains legal");

    sample_run.resources.action_points = 5;
    PolicyCandidate wish_walk;
    wish_walk.safe = true;
    wish_walk.move.action_id = "wish_walk_two";
    wish_walk.move.target = wish_walk.move.landing = *make_stable_node_id(5, { 1, 2 });
    wish_walk.move.predicted_action_point_cost = 2;
    wish_walk.facts.set("candidate.node_type", std::string("wish"));
    wish_walk.facts.set("candidate.combat", false);
    wish_walk.facts.set("route.resources.complete", true);
    auto wish_shortcut = wish_walk;
    wish_shortcut.move.action_id = "wish_exoskeleton_one";
    wish_shortcut.move.movement = MovementKind::M06;
    wish_shortcut.move.predicted_action_point_cost = 1;
    wish_shortcut.processing_move_count = wish_shortcut.persistent_processing_move_count = 1;
    const auto wish_choice = choose(16, true, { wish_walk, wish_shortcut });
    expect(
        selected(wish_choice, "wish_exoskeleton_one") &&
            wish_choice.decisive_metric == "same_destination_action_points_saved",
        "in floor five, a proven one-point move to the same rewarding node beats a two-point walk");
    wish_shortcut.facts.set("route.resources.complete", false);
    expect(
        selected(choose(16, true, { wish_walk, wish_shortcut }), "wish_walk_two"),
        "an incomplete continuation does not justify using a shortcut");
    wish_shortcut.facts.set("route.resources.complete", true);
    wish_shortcut.move.landing = *make_stable_node_id(5, { 1, 3 });
    expect(
        selected(choose(16, true, { wish_walk, wish_shortcut }), "wish_walk_two"),
        "a different landing does not override the value comparison");
    wish_shortcut.move.landing = wish_walk.move.landing;
    sample_run.floor = 4;
    expect(
        selected(choose(16, true, { wish_walk, wish_shortcut }), "wish_walk_two"),
        "a shortcut charge can still be saved for a later floor");
    sample_run.floor = 5;

    // Reconstruct the last observed N10 floor-two map around the current
    // marker, the feather lookout and its nearest dim ground exit.
    MapSnapshot lookout_map;
    const auto add_node = [&](GridPosition position, NodeType type, bool revealed) {
        const NodeId id = *make_stable_node_id(2, position);
        lookout_map.upsert_node(
            Node { .id = id,
                   .floor = 2,
                   .position = position,
                   .type = type,
                   .traversal = default_traversal_for(type),
                   .identity_state = revealed ? NodeIdentityState::Classified : NodeIdentityState::Hidden,
                   .identity_revealed = revealed,
                   .light_reward_verified = type == NodeType::Light });
        return id;
    };
    const NodeId current = add_node({ 3, 1 }, NodeType::Empty, true);
    const NodeId transit = add_node({ 2, 1 }, NodeType::Empty, true);
    const NodeId lookout = add_node({ 2, 2 }, NodeType::Light, true);
    const NodeId adjacent_exit = add_node({ 3, 2 }, NodeType::Final, true);
    add_node({ 2, 4 }, NodeType::Final, true);
    lookout_map.upsert_edge({ current, transit, EdgeKnowledge::Confirmed });
    lookout_map.upsert_edge({ transit, lookout, EdgeKnowledge::Confirmed });
    RunState lookout_run;
    lookout_run.floor = 2;
    lookout_run.current_node = current;
    lookout_run.resources.action_points = 3;
    const MoveCandidate lookout_move { .action_id = "walk_to_lookout",
                                       .source = current,
                                       .target = lookout,
                                       .landing = lookout,
                                       .path = { transit, lookout },
                                       .requires_preview_verification = true };
    FactStore lookout_facts;
    lookout_facts.set("current_floor", std::int64_t { 2 });
    const MissionState lookout_mission;
    BlackFlowPlanRequest lookout_request { .map = &lookout_map,
                                           .run = &lookout_run,
                                           .policy = &*ending1,
                                           .facts = &lookout_facts,
                                           .mission = &lookout_mission };
    const auto inspect_lookout = [&](int cost = 2) {
        return BlackFlowPlanner {}.verify_previewed_move(lookout_request, lookout_move, cost);
    };
    const auto observed = inspect_lookout();
    expect(
        observed.error.empty() && !observed.safe && observed.adjacent_exit_for_observation == adjacent_exit &&
            observed.action_points_after == 2 && !observed.proof_depth,
        "the real-shaped lookout can reveal one adjacent exit without asserting route proof");
    expect(!inspect_lookout(3).adjacent_exit_for_observation, "no probe without one point before the reward");

    auto uncertain_light = *lookout_map.find_node(lookout);
    uncertain_light.light_reward_verified = false;
    lookout_map.upsert_node(uncertain_light);
    expect(!inspect_lookout().adjacent_exit_for_observation, "the map glyph cannot prove the resource reward");
    uncertain_light.light_reward_verified = true;
    lookout_map.upsert_node(uncertain_light);
    lookout_run.consumed_one_time_nodes.emplace(lookout);
    expect(!inspect_lookout().adjacent_exit_for_observation, "a used lookout cannot be probed again");
    lookout_run.consumed_one_time_nodes.clear();
    const std::unordered_set<NodeId> forbidden { adjacent_exit };
    lookout_request.forbidden_nodes = &forbidden;
    expect(!inspect_lookout().adjacent_exit_for_observation, "forbidden exits cannot justify a lookout move");
    lookout_request.forbidden_nodes = nullptr;
    const NodeId competing_exit = add_node({ 2, 3 }, NodeType::Final, false);
    expect(!inspect_lookout().adjacent_exit_for_observation, "two competing adjacent exits are ambiguous");
    lookout_map.remove_node(competing_exit);
    lookout_map.upsert_edge({ lookout, adjacent_exit, EdgeKnowledge::Absent });
    expect(!inspect_lookout().adjacent_exit_for_observation, "a known absent connection cannot justify a lookout move");
    lookout_map.upsert_edge({ lookout, adjacent_exit, EdgeKnowledge::Confirmed });
    const auto verified_route = inspect_lookout();
    expect(
        verified_route.safe && !verified_route.adjacent_exit_for_observation,
        "a known connection keeps the original confirmed-route proof");

    // Returning through a free transfer must not trigger expansion of branches
    // which require more action points than are currently available.
    int off_budget_expansions = 0;
    const auto cyclic_problem = [&] {
        LazySafetyValueProblem problem;
        problem.is_goal = [](SafetyStateId state) {
            return state == 3;
        };
        problem.expand_actions = [&](SafetyStateId state, std::vector<SafetyValueAction>& actions, std::string&) {
            switch (state) {
            case 0:
                actions = { { "a_transfer", 0, 0, { { 1, 0 } } }, { "b_walk", 1, 1, { { 2, 0 } } } };
                break;
            case 1:
                actions = { { "return", 0, 0, { { 0, 0 } } }, { "unaffordable", 9, 9, { { 4, 0 } } } };
                break;
            case 2:
                actions = { { "exit", 1, 1, { { 3, 0 } } } };
                break;
            default:
                ++off_budget_expansions;
                return false;
            }
            return true;
        };
        return problem;
    };
    SafetyValueSolver cyclic_solver(cyclic_problem());
    std::string cycle_error;
    expect(
        cyclic_solver.N_bounded(0, 1, &cycle_error) == UnreachableActionPointRequirement && cycle_error.empty(),
        "a free loop cannot establish a route below its actual action point cost");
    expect(
        cyclic_solver.N_bounded(0, 2, &cycle_error) == 2 && cycle_error.empty(),
        "the shortest affordable route remains provable next to a free loop");
    expect(
        cyclic_solver.bounded_witness(0, 2) == "b_walk" && cyclic_solver.bounded_proof_depth(0, 2) == 2,
        "the witness follows a finite exit path with matching depth");
    expect(
        cyclic_solver.bounded_witness(1, 2) == "return" && cyclic_solver.bounded_proof_depth(1, 2) == 3,
        "a branch deferred under an ancestor remains reachable from its own root");
    expect(off_budget_expansions == 0, "bounded safety never expands the unaffordable branch");
    auto expired_problem = cyclic_problem();
    expired_problem.deadline = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    SafetyValueSolver expired_solver(std::move(expired_problem));
    expect(
        expired_solver.N_bounded(0, 2, &cycle_error) == UnreachableActionPointRequirement &&
            cycle_error.find(SafetySearchDeadlineReached) != std::string::npos &&
            expired_solver.statistics().expanded_states == 0,
        "an expired search is reported without expanding or pretending to prove a route");

    BlackFlowSession shop_session;
    const auto shop_map = [](std::uint64_t sequence, bool exit_edge_confirmed) {
        BlackFlowPerceptionSnapshot snapshot;
        auto& observation = snapshot.observation;
        observation.sequence = observation.viewport_revision = sequence;
        observation.floor = 1;
        observation.floor_from_ocr = observation.recognition_ok = observation.graph_connected = true;
        observation.allow_exit_supplement = false;
        observation.current_marker_temporary_id = 0;
        observation.current_marker_score = 1;
        const std::string types[] { "empty", "shop", "final" };
        for (int column = 0; column < 3; ++column) {
            PerceptionNodeObservation node;
            node.temporary_id = column;
            node.position = { 1, column };
            node.exists = true;
            node.type = types[column];
            node.confidence = 1;
            node.icon_rect = { 200 + column * 100, 250, 35, 35 };
            observation.nodes.push_back(node);
            observation.covered_positions.push_back(node.position);
        }
        observation.edges = {
            { 0, 1, true, true, false, 1, "replay" },
            { 1, 2, true, exit_edge_confirmed, !exit_edge_confirmed, exit_edge_confirmed ? 1.0 : 0.4, "replay" }
        };
        snapshot.run.action_points = 4;
        snapshot.run.active_movement = MovementKind::Walk;
        return snapshot;
    };
    std::string shop_error;
    if (!shop_session.initialize("ending1", &shop_error) || !shop_session.set_current_floor(1, &shop_error) ||
        !shop_session.update(shop_map(1, false), &shop_error)) {
        return 7;
    }
    const NodeId shop_node = *make_stable_node_id(1, { 1, 1 });
    const auto uncertain_shop = shop_session.plan(&shop_error);
    if (!uncertain_shop || uncertain_shop.decision.selected->target != shop_node ||
        !shop_session.begin_transaction(*uncertain_shop.decision.selected, &shop_error)) {
        std::cerr << "Shop fixture initial plan failed: " << shop_error << '\n';
        return 8;
    }
    MovePreview shop_preview;
    shop_preview.reachability = PreviewReachability::Reachable;
    shop_preview.displayed_type = NodeType::Shop;
    shop_preview.identity_revealed = true;
    shop_preview.exact_action_point_cost = uncertain_shop.decision.selected->predicted_action_point_cost;
    expect(
        shop_session.accept_preview(shop_preview, &shop_error) == PreviewDisposition::ReplanAfterDismiss &&
            shop_session.has_unproven_preview_moves(),
        "an inferred shop-exit link never authorizes a move");
    expect(
        shop_session.update(shop_map(2, false), &shop_error) && shop_session.has_unproven_preview_moves() &&
            !shop_session.plan(&shop_error),
        "an unchanged map does not retry the same unproven move");
    expect(
        shop_session.update(shop_map(3, true), &shop_error) && !shop_session.has_unproven_preview_moves(),
        "a newly confirmed link permits a fresh route proof");
    const auto refreshed_shop = shop_session.plan(&shop_error);
    expect(
        refreshed_shop && refreshed_shop.decision.selected->target == shop_node &&
            !refreshed_shop.decision.selected->requires_preview_verification,
        "the shop route can proceed after confirmation of the missing link");
    auto second_path = shop_map(4, true);
    for (int column = 0; column < 3; ++column) {
        auto node = second_path.observation.nodes.front();
        node.temporary_id = 3 + column;
        node.position = { 2, column };
        node.icon_rect = { 200 + column * 100, 350, 35, 35 };
        second_path.observation.nodes.push_back(node);
        second_path.observation.covered_positions.push_back(node.position);
    }
    for (const auto [first, second] :
         { std::pair { 0, 3 }, std::pair { 3, 4 }, std::pair { 4, 5 }, std::pair { 5, 2 } }) {
        second_path.observation.edges.push_back({ first, second, true, true, false, 1, "replay" });
    }
    BlackFlowSession retry_session;
    if (!retry_session.initialize("ending1", &shop_error) || !retry_session.set_current_floor(1, &shop_error) ||
        !retry_session.update(second_path, &shop_error)) {
        return 9;
    }
    const auto initial_attempt = retry_session.plan(&shop_error);
    if (!initial_attempt || !retry_session.begin_transaction(*initial_attempt.decision.selected, &shop_error)) {
        return 10;
    }
    expect(!retry_session.defer_repeated_unreadable_preview(), "first unreadable preview allows one fresh viewport");
    retry_session.cancel_transaction();
    second_path.observation.sequence = second_path.observation.viewport_revision = 5;
    const bool updated = retry_session.update(second_path, &shop_error);
    const auto second_attempt = retry_session.plan(&shop_error);
    if (!updated || !second_attempt ||
        second_attempt.decision.selected->action_id != initial_attempt.decision.selected->action_id ||
        !retry_session.begin_transaction(*second_attempt.decision.selected, &shop_error)) {
        return 11;
    }
    expect(
        retry_session.defer_repeated_unreadable_preview() && retry_session.has_unproven_preview_moves(),
        "the second unreadable preview defers the action without treating it as a confirmed block");
    retry_session.cancel_transaction();
    second_path.observation.sequence = second_path.observation.viewport_revision = 6;
    const bool rebuilt = retry_session.update(second_path, &shop_error);
    const auto alternative = retry_session.plan(&shop_error);
    expect(
        rebuilt && alternative && alternative.decision.selected->target != initial_attempt.decision.selected->target &&
            retry_session.run().resources.action_points == 4,
        "unreadable preview after a fresh rebuild selects a safe alternative and spends no action points");
    std::cout << "ROUTE_VALUE checks=" << checks << " failures=" << failures << " inputs=0 live_route_proven=false\n";
    return failures ? 1 : 0;
}
