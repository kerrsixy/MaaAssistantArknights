#include <filesystem>
#include <iostream>

#include "Arknights-Tile-Pos/TileCalc2.hpp"
#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowMovePreviewAnalyzer.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRoutingLoop.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSession.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Utils/Platform.hpp"
#include "Utils/WorkingDir.hpp"

class PlantationProbe : public asst::RoguelikeBattleTaskPlugin
{
public:
    explicit PlantationProbe(
        std::shared_ptr<asst::RoguelikeConfig> config = std::make_shared<asst::RoguelikeConfig>()) :
        RoguelikeBattleTaskPlugin({}, nullptr, "PlantationProbe", std::move(config), nullptr)
    {
    }

    using RoguelikeBattleTaskPlugin::deployment_requirements_met;
    using RoguelikeBattleTaskPlugin::get_attack_range;

    void elite(const std::string& name, int value) { m_oper_elite[name] = value; }
};

namespace asst
{
class RoguelikePreparedPrimaryTestAccess
{
public:
    static void bind(
        PlantationProbe& actor,
        const std::shared_ptr<blackflow::BlackFlowSession>& session,
        const std::shared_ptr<RoguelikeConfig>& config,
        const blackflow::BlackFlowRecruitmentDutyCatalog& catalog)
    {
        actor.set_blackflow_session(session);
        actor.m_stage_name = "种植园惊魂";
        actor.m_oper_elite["凯尔希·思衡托"] = config->status().opers.at("凯尔希·思衡托").elite;
        actor.m_active_prepared_primary = blackflow::build_prepared_primary_components(
            catalog,
            config->status(),
            config->account_client(),
            config->account_uid(),
            { "凯尔希·思衡托" });
        actor.m_active_prepared_primary->stage = actor.preparation_stage_context();
    }

    static bool scoped(const PlantationProbe& actor)
    {
        return actor.prepared_primary_current() && actor.m_active_prepared_primary->stage.has_value();
    }

    static void corrupt(PlantationProbe& actor, const std::string& field)
    {
        if (field == "stage") {
            actor.m_active_prepared_primary->stage->stage_name = "other-stage";
        }
        if (field == "run") {
            actor.m_active_prepared_primary->run_id = "other-controlled-run";
        }
        if (field == "account") {
            actor.m_active_prepared_primary->uid = "other-controlled-identity";
        }
    }

    static void occupied(RoguelikeBattleTaskPlugin& actor, Point tile, bool present)
    {
        if (present) {
            actor.m_used_tiles[tile] = { battle::Role::Caster, "卡达" };
        }
        else {
            actor.m_used_tiles.erase(tile);
        }
    }
};
}

using namespace asst;
using namespace asst::blackflow;

std::shared_ptr<BlackFlowSession> controlled_session(bool alternative, NodeType type, std::string& error)
{
    auto s = std::make_shared<BlackFlowSession>();
    if (!s->initialize("ending1", &error) || !s->set_current_floor(1, &error)) {
        return nullptr;
    }
    BlackFlowPerceptionSnapshot snapshot;
    auto& map = snapshot.observation;
    map.observation_id = "controlled_jungle_topology_not_live_map";
    map.sequence = map.viewport_revision = 1;
    map.floor = 1;
    map.floor_from_ocr = map.recognition_ok = map.graph_connected = true;
    map.allow_exit_supplement = false;
    map.coverage = ObservationCoverage::FullMap;
    map.current_marker_temporary_id = 0;
    map.current_marker_score = 1;
    map.hud_action_points = 6;
    const std::vector<GridPosition> positions { { 2, 0 }, { 2, 1 }, { 2, 2 }, { 3, 0 }, { 3, 1 }, { 3, 2 } };
    const std::vector<std::string> types { "empty", std::string(to_string(type)), "final", "light", "empty", "empty" };
    for (int i = 0; i < (alternative ? 6 : 3); ++i) {
        PerceptionNodeObservation node;
        node.temporary_id = i;
        node.position = positions[i];
        node.exists = true;
        node.type = types[i];
        node.confidence = 1;
        node.icon_rect = { 100 + positions[i].column * 100, 100 + positions[i].row * 100, 40, 40 };
        map.nodes.push_back(node);
        map.covered_positions.push_back(node.position);
    }
    map.edges = { { 0, 1, true, true, false, 1, "controlled_jungle" },
                  { 1, 2, true, true, false, 1, "controlled_jungle" } };
    if (alternative) {
        for (auto pair : std::vector<std::pair<int, int>> { { 0, 3 }, { 3, 4 }, { 4, 5 }, { 5, 2 } }) {
            map.edges.push_back({ pair.first, pair.second, true, true, false, 1, "controlled_jungle" });
        }
    }
    snapshot.run.action_points = 6;
    snapshot.run.active_movement = MovementKind::Walk;
    if (!s->update(snapshot, &error) || !s->plan(&error)) {
        return nullptr;
    }
    const auto actions = enumerate_move_actions(s->map().snapshot(), s->run());
    const auto found = std::ranges::find_if(actions, [&](const auto& a) {
        const auto* n = s->map().snapshot().find_node(a.candidate.target);
        return a.candidate.movement == MovementKind::Walk && n && n->position == GridPosition { 2, 1 };
    });
    if (found == actions.end() || !s->begin_transaction(found->candidate, &error)) {
        return nullptr;
    }
    return s;
}

class ReadinessReplayPort final : public IBlackFlowTaskPort
{
public:
    std::shared_ptr<BlackFlowSession> session;
    std::shared_ptr<RoguelikeConfig> config;
    MovePreview recognized;
    CombatReadinessEvidence evidence;
    bool include_evidence = true;
    int previews = 0, confirmations = 0, refreshes = 0;
    NodeId last_confirmed = InvalidNodeId;

    bool refresh(const BlackFlowObservationRequest&, BlackFlowPerceptionSnapshot&, std::string* error) override
    {
        ++refreshes;
        if (error) {
            *error = "Unexpected map refresh in controlled non-combat replan";
        }
        return false;
    }

    bool preview(
        const MoveCandidate& candidate,
        const ViewportObservation& viewport,
        MovePreview& out,
        bool& panel,
        std::string*) override
    {
        ++previews;
        panel = true;
        const auto* n = session->map().snapshot().find_node(candidate.target);
        if (n && n->position == GridPosition { 2, 1 }) {
            out = recognized;
            if (!out.occupation || n->type != out.occupation->base_type) {
                out.occupation.reset();
                out.displayed_type = n->type;
            }
            if (include_evidence) {
                out.combat_readiness = evidence;
            }
        }
        else {
            out = MovePreview {};
            out.displayed_type = n ? n->type : NodeType::Unknown;
            out.identity_revealed = true;
        }
        out.reachability = PreviewReachability::Reachable;
        out.exact_action_point_cost = candidate.predicted_action_point_cost;
        bind_move_preview_identity_frame(
            out,
            config.get(),
            "controlled_jungle_bound_title",
            "controlled_jungle_preview",
            true);
        out.identity_source_node = candidate.source;
        out.identity_target_node = candidate.target;
        out.identity_map_revision = viewport.map_revision();
        out.identity_viewport_revision = viewport.viewport_revision();
        return true;
    }

    MoveConfirmationStatus confirm(const MoveTransaction& t, EnteredPageObservation& entered, std::string*) override
    {
        ++confirmations;
        last_confirmed = t.proposal().target;
        entered.classified_type = t.preview()->displayed_type;
        return MoveConfirmationStatus::Succeeded;
    }
};

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    using namespace asst;
    using namespace asst::battle;
    const std::filesystem::path repo(argv[1]), plans(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str()) || !RoguelikeCopilot.load(plans)) {
        return 3;
    }
    const auto stage = RoguelikeCopilot.get_stage_data("种植园惊魂");
    const auto raw =
        json::open(repo / utils::path("resource/Arknights-Tile-Pos/ro6_n_4_2-obt-roguelike-ro6-level_rogue6_4-2.json"));
    const auto emergency =
        json::open(repo / utils::path("resource/Arknights-Tile-Pos/ro6_e_4_2-obt-roguelike-ro6-level_rogue6_4-2.json"));
    if (!stage || !raw || !emergency) {
        return 4;
    }
    const Map::Level level(*raw), emergency_level(*emergency);
    int checks = 0, failures = 0;
    const auto expect = [&](bool ok, const char* label) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };
    expect(level.get_width() == 13 && level.get_height() == 8, "actual plantation is 13 by 8, not charging-pig map");
    expect(
        stage->deploy_plan_only && stage->reserve_deploy_cost,
        "owning parser retains authored-only and budget controls");
    const auto groups = RoguelikeRecruit.get_group_names(std::string(RoguelikeTheme::BlackFlow));
    PlantationProbe probe;

    struct Candidate
    {
        Role role;
        std::string name;
        std::string group;
        int elite;
        Point tile;
        DeployDirection direction;
        int buildable;
    };

    const std::vector<Candidate> candidates {
        { Role::Tank, "机械师", "机械师", 1, { 7, 4 }, DeployDirection::Down, 1 },
        { Role::Sniper, "维什戴尔", "益达", 2, { 9, 4 }, DeployDirection::Down, 2 },
        { Role::Sniper, "提丰", "提丰", 1, { 8, 1 }, DeployDirection::Left, 2 },
        { Role::Pioneer, "凛御银灰", "回费", 1, { 5, 1 }, DeployDirection::Left, 1 },
    };
    int previous_rank = -1;
    for (const auto& candidate : candidates) {
        const auto found = stage->deploy_plan.find(candidate.group);
        expect(found != stage->deploy_plan.end() && found->second.size() == 1, "real authored group resolves uniquely");
        if (found == stage->deploy_plan.end() || found->second.size() != 1) {
            continue;
        }
        const auto& plan = found->second.front();
        const DeploymentOper card { .role = candidate.role, .name = candidate.name };
        const auto ids = RoguelikeRecruit.get_group_ids_of_oper(
            std::string(RoguelikeTheme::BlackFlow),
            { candidate.role, candidate.name });
        expect(
            std::ranges::any_of(ids, [&](int id) { return groups.at(id) == candidate.group; }),
            "actual recruitment memberships admit intended operator");
        expect(
            plan.operator_names == std::vector<std::string> { candidate.name },
            "names prevent unqualified role substitution");
        expect(
            plan.location == candidate.tile && plan.direction == candidate.direction,
            "real parser retains intended tile and direction");
        expect(plan.rank > previous_rank, "initial blocker, core and two upper-route duties keep their order");
        previous_rank = plan.rank;
        expect(plan.max_deployments == INT_MAX, "ordinary combatants may redeploy after departure");
        expect(
            level.get_item(candidate.tile.y, candidate.tile.x).buildableType == candidate.buildable,
            "normal map has correct buildable terrain");
        expect(
            emergency_level.get_item(candidate.tile.y, candidate.tile.x).buildableType == candidate.buildable,
            "emergency variant retains planned buildable terrain");
        probe.elite(candidate.name, candidate.elite);
        expect(probe.deployment_requirements_met(card, plan), "actual owned elite range covers required route cells");
    }
    const DeploymentOper ew { .role = Role::Sniper, .name = "维什戴尔" };
    const DeploymentOper typhon { .role = Role::Sniper, .name = "提丰" };
    const auto excludes = [&](const DeploymentOper& card, Point origin, DeployDirection direction, Point target) {
        const auto range = probe.get_attack_range(card, direction);
        return std::ranges::find(range, target - origin) == range.end();
    };
    expect(excludes(ew, { 9, 4 }, DeployDirection::Left, { 3, 2 }), "EW basic attack excludes upper random object");
    expect(excludes(ew, { 9, 4 }, DeployDirection::Left, { 3, 6 }), "EW basic attack excludes lower random object");
    expect(
        excludes(typhon, { 8, 1 }, DeployDirection::Left, { 3, 2 }),
        "Typhon basic attack excludes upper random object");
    const auto outside_first_strike = [](Point target) {
        return std::abs(target.x - 7) > 1 || std::abs(target.y - 4) > 1;
    };
    expect(
        outside_first_strike({ 9, 4 }) && outside_first_strike({ 8, 1 }),
        "if struck defender is 7,4, outputs are outside its 3 by 3 splash");
    expect(!outside_first_strike({ 7, 4 }), "defender still takes first strike; geometry does not prove survival");
    expect(level.get_item(6, 6).buildableType == 0, "nonbuildable 6,6 cannot become a fabricated bait tile");
    // An optional inexpensive upper-route alternative must be assessed by its
    // own range. This test does not authorize treating its survivability as Typhon's.
    auto upper = stage->deploy_plan.at("提丰").front();
    upper.operator_names = { "卡达" };
    upper.location = { 5, 2 };
    upper.direction = DeployDirection::Up;
    const DeploymentOper carda { .role = Role::Caster, .name = "卡达" };
    probe.elite(carda.name, 1);
    expect(level.get_item(2, 5).buildableType == 2, "Carda alternative is an actual ranged tile");
    expect(
        probe.deployment_requirements_met(carda, upper),
        "Carda alternative covers the three upper return-lane cells");
    expect(
        excludes(carda, { 5, 2 }, DeployDirection::Up, { 3, 2 }),
        "Carda alternative does not directly attack random object");
    const auto& carda_plan = stage->deploy_plan.at("术师").front();
    expect(
        carda_plan.operator_names == std::vector<std::string> { "卡达" } && carda_plan.location == Point(8, 1) &&
            carda_plan.direction == DeployDirection::Left && probe.deployment_requirements_met(carda, carda_plan),
        "actual fallback plan uses qualified Carda and its own upper-route geometry");
    expect(
        carda_plan.exclusive_locations == std::vector<Point> { { 8, 1 } } &&
            stage->deploy_plan.at("提丰").front().exclusive_locations == std::vector<Point> { { 8, 1 } },
        "two upper-route alternatives exclude one another instead of duplicating duty");
    auto impossible = stage->deploy_plan.at("机械师").front();
    impossible.required_attack_tiles.emplace_back(6, 5);
    expect(
        !probe.deployment_requirements_met({ .role = Role::Tank, .name = "机械师" }, impossible),
        "Mech does not cover6,5; new DOWN scheme retains an explicit early lane risk");

    const auto& first_blocker = stage->deploy_plan.at("机械师").front();
    const DeploymentOper mech { .role = Role::Tank, .name = "机械师" };
    expect(first_blocker.minimum_elite == 1, "observed E1 mechanical defender is not silently skipped");
    probe.elite(mech.name, 0);
    expect(
        !probe.deployment_requirements_met(mech, first_blocker),
        "E0 still fails the explicit first blocker requirement");
    probe.elite(mech.name, 1);
    expect(
        probe.deployment_requirements_met(mech, first_blocker),
        "observed E1 defender has actual required range and blocking");
    auto old_gate = first_blocker;
    old_gate.minimum_elite = 2;
    expect(
        !probe.deployment_requirements_met(mech, old_gate),
        "same observed E1 fails old E2 gate in the common predicate");
    const auto covered = [&](const DeploymentOper& card, Point origin, DeployDirection direction, Point target) {
        return !excludes(card, origin, direction, target);
    };
    for (Point tile : std::vector<Point> { { 9, 6 }, { 10, 6 }, { 11, 6 }, { 7, 4 }, { 7, 5 }, { 7, 6 } }) {
        expect(
            covered(ew, { 9, 4 }, DeployDirection::Down, tile),
            "EW DOWN includes middle defense and right portal lane geometry");
    }
    expect(
        excludes(ew, { 9, 4 }, DeployDirection::Left, { 10, 6 }) &&
            excludes(ew, { 9, 4 }, DeployDirection::Left, { 11, 6 }),
        "old LEFT misses rear ash attack positions");
    expect(
        excludes(ew, { 9, 4 }, DeployDirection::Down, { 6, 5 }) &&
            excludes(ew, { 9, 4 }, DeployDirection::Down, { 9, 2 }),
        "DOWN loses old6,5 and9,2 coverage; no all-route guarantee");
    const std::vector<Point> upper_route { { 6, 1 }, { 5, 1 }, { 4, 1 }, { 3, 1 },
                                           { 2, 1 }, { 2, 2 }, { 2, 3 }, { 3, 3 } };
    const auto blind_threats = [&](Point origin, DeployDirection direction) {
        int count = 0;
        for (Point point : upper_route) {
            const auto delta = point - origin;
            if (delta.x * delta.x + delta.y * delta.y <= 6.25 && excludes(carda, origin, direction, point)) {
                ++count;
            }
        }
        return count;
    };
    expect(
        blind_threats({ 5, 2 }, DeployDirection::Up) > 0,
        "old Carda5,2UP has route cells in enemy2.5 radius outside its base attack geometry");
    expect(
        blind_threats({ 8, 1 }, DeployDirection::Left) == 0,
        "Carda8,1LEFT has no such blind route cell in checked upper return corridor");
    expect(
        covered(carda, { 8, 1 }, DeployDirection::Left, { 6, 1 }) &&
            covered(carda, { 8, 1 }, DeployDirection::Left, { 5, 1 }) &&
            excludes(carda, { 8, 1 }, DeployDirection::Left, { 4, 1 }),
        "Carda covers only6,1 and5,1; does not impersonate Typhon4,1 DPS");
    expect(
        level.get_item(4, 3).buildableType == 0 && emergency_level.get_item(4, 3).buildableType == 0,
        "3,4 is blue end and cannot become a ranged deployment");
    expect(
        level.get_item(5, 4).buildableType == 2 && blind_threats({ 4, 5 }, DeployDirection::Up) == 0,
        "real isolated4,5UP is only a short terminal-coverage alternative");
    RoguelikePreparedPrimaryTestAccess::occupied(probe, { 8, 1 }, true);
    expect(
        !probe.deployment_requirements_met(carda, carda_plan) &&
            !probe.deployment_requirements_met(typhon, stage->deploy_plan.at("提丰").front()),
        "same-cell exclusivity uses actual retained occupancy for both alternatives");
    RoguelikePreparedPrimaryTestAccess::occupied(probe, { 8, 1 }, false);
    expect(
        probe.deployment_requirements_met(carda, carda_plan),
        "cleared upper slot allows the qualified alternative again");
    const auto& support = stage->deploy_plan.at("群奶").front();
    expect(
        support.operator_names == std::vector<std::string> { "凯尔希·思衡托" } && support.location == Point(10, 3) &&
            support.direction == DeployDirection::Left && support.minimum_elite == 2 &&
            support.required_selected_skill == 2,
        "actual parser retains E2 selectedS2 exact Thinking support");
    expect(
        support.required_range_tiles == std::vector<Point> { { 9, 4 } } && support.required_attack_tiles.empty(),
        "support demands only proven EW base-range coverage, not fabricated attack role");
    expect(
        support.rank > carda_plan.rank && support.rank < stage->deploy_plan.at("回费").front().rank,
        "upper output is budgeted before support, and support before Silver");
    expect(
        level.get_item(3, 10).buildableType == 2 && emergency_level.get_item(3, 10).buildableType == 2,
        "Thinking10,3 is a real highland in both maps");
    const DeploymentOper thinking { .role = Role::Medic, .name = "凯尔希·思衡托" };
    probe.elite(thinking.name, 2);
    expect(
        covered(thinking, { 10, 3 }, DeployDirection::Left, { 9, 4 }) &&
            excludes(thinking, { 10, 3 }, DeployDirection::Left, { 7, 4 }),
        "Thinking normal y6 includes EW but not Mech; never persistent dual healing");
    expect(
        !probe.deployment_requirements_met(thinking, support),
        "without an actual current selected-skill lease support remains denied");
    int dual_base_sites = 0;
    for (int y = 0; y < level.get_height(); ++y) {
        for (int x = 0; x < level.get_width(); ++x) {
            if (level.get_item(y, x).buildableType != 2 || Point(x, y) == Point(9, 4)) {
                continue;
            }
            for (auto dir : std::vector<DeployDirection> { DeployDirection::Left,
                                                           DeployDirection::Right,
                                                           DeployDirection::Up,
                                                           DeployDirection::Down }) {
                if (covered(thinking, { x, y }, dir, { 7, 4 }) && covered(thinking, { x, y }, dir, { 9, 4 })) {
                    ++dual_base_sites;
                }
            }
        }
    }
    expect(
        dual_base_sites == 0,
        "all free highlands have no normal Thinking y6 orientation covering both core and blocker");
    expect(
        excludes(ew, { 9, 4 }, DeployDirection::Down, { 10, 3 }),
        "Thinking10,3 is outside EW DOWN Soul generation attack range");
    expect(
        covered(ew, { 9, 4 }, DeployDirection::Down, { 10, 4 }),
        "rejected10,4 medical site lies inside EW DOWN Soul generation range");
    std::string error;
    auto cfg = std::make_shared<RoguelikeConfig>();
    expect(
        cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }),
        "controlled real config initializes current preparation contract");
    cfg->bind_account("Official", "controlled-plantation-identity");
    cfg->status().run_id = "controlled-plantation-run";
    RoguelikeOper observed;
    observed.elite = 2;
    observed.level = 90;
    observed.preparation.operator_id = "char_1052_kalts2";
    observed.preparation.selected_skill = 2;
    observed.preparation.displayed_skill_levels = { 7, 10, -1 };
    observed.preparation.training_sequence = 10;
    observed.preparation.selection_sequence = 10;
    cfg->status().opers[thinking.name] = observed;
    BlackFlowRecruitmentDutyCatalog catalog;
    expect(
        catalog.load(
            ResDir.get() / utils::path("roguelike/BlackFlow/recruitment_duties.json"),
            ResDir.get() / utils::path("roguelike/BlackFlow/operator_training.json"),
            ResDir.get() / utils::path("battle_data.json")),
        "real current preparation catalog loads");
    auto session = controlled_session(false, NodeType::BattleNormal, error);
    expect(session != nullptr, "controlled real Session initializes actual stage lease lifecycle");
    if (!session) {
        return 5;
    }
    session->bind_routing_identity(cfg->account_client(), cfg->account_uid(), cfg->status().run_id, &error);
    ReadinessReplayPort port;
    port.session = session;
    port.config = cfg;
    port.include_evidence = false;
    port.recognized.stage_title = "种植园惊魂";
    port.recognized.displayed_type = NodeType::BattleNormal;
    port.recognized.identity_revealed = true;
    for (int attempt = 0; attempt < 4 && !session->page_context(); ++attempt) {
        if (!session->transaction()) {
            if (!session->plan(&error)) {
                break;
            }
            const auto actions = enumerate_move_actions(session->map().snapshot(), session->run());
            const auto next = std::ranges::find_if(actions, [&](const auto& action) {
                const auto* node = session->map().snapshot().find_node(action.candidate.target);
                return action.candidate.movement == MovementKind::Walk && node &&
                       node->position == GridPosition { 2, 1 };
            });
            if (next == actions.end() || !session->begin_transaction(next->candidate, &error)) {
                break;
            }
        }
        execute_preview_cycle(*session, port);
    }
    PlantationProbe scoped(cfg);
    RoguelikePreparedPrimaryTestAccess::bind(scoped, session, cfg, catalog);
    const bool lease = RoguelikePreparedPrimaryTestAccess::scoped(scoped);
    expect(lease, "actual committed preview creates current client/run/stage preparation scope");
    expect(
        scoped.deployment_requirements_met(thinking, support),
        "E2 S2rank10 actual prepared contract admits Thinking10,3LEFT support");
    if (lease) {
        for (const auto& field : std::vector<std::string> { "stage", "run", "account" }) {
            RoguelikePreparedPrimaryTestAccess::corrupt(scoped, field);
            expect(
                !scoped.deployment_requirements_met(thinking, support),
                "changed prepared scope denies support without relaxed guards");
            RoguelikePreparedPrimaryTestAccess::bind(scoped, session, cfg, catalog);
        }
    }
    cfg->status().opers[thinking.name].preparation.selected_skill = 1;
    RoguelikePreparedPrimaryTestAccess::bind(scoped, session, cfg, catalog);
    expect(!scoped.deployment_requirements_met(thinking, support), "current S1 cannot borrow the required S2 contract");
    cfg->status().opers[thinking.name] = observed;
    cfg->status().opers[thinking.name].preparation.selection_sequence = 0;
    RoguelikePreparedPrimaryTestAccess::bind(scoped, session, cfg, catalog);
    expect(!scoped.deployment_requirements_met(thinking, support), "expired selection evidence denies support");
    // Attack-range geometry does not authenticate effective vision or S2 impact-centered healing.
    std::cout << "PLANTATION checks=" << checks << " failures=" << failures
              << " connections=0 inputs=0 live_pass=false\n";
    return failures ? 1 : 0;
}
