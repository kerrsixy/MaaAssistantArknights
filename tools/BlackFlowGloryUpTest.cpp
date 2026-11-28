#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRoutingLoop.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSession.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Utils/Platform.hpp"
#include "Utils/WorkingDir.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

namespace asst
{
class RoguelikePreparedPrimaryTestAccess
{
public:
    static bool initialize(RoguelikeBattleTaskPlugin& actor)
    {
        TilePack::LevelKey key;
        key.name = "光荣远征";
        const auto map = TilePack::find_level(key);
        if (!map) {
            return false;
        }
        actor.m_map_data = *map;
        actor.m_stage_name = "光荣远征";
        auto tiles = TilePack::calc(*map);
        actor.m_normal_tile_info = std::move(tiles.normal_tile_info);
        actor.m_side_tile_info = std::move(tiles.side_tile_info);
        return !actor.m_normal_tile_info.empty();
    }

    static void elite(RoguelikeBattleTaskPlugin& a, const std::string& name, int elite)
    {
        if (elite < 0) {
            a.m_oper_elite.erase(name);
        }
        else {
            a.m_oper_elite[name] = elite;
        }
        // Changing the controlled phase must not erase already observed
        // preparation.
        a.m_config->status().opers[name].elite = elite;
    }

    static battle::AttackRange
        range(RoguelikeBattleTaskPlugin& a, const battle::DeploymentOper& o, battle::DeployDirection d)
    {
        return a.get_attack_range(o, d);
    }

    static bool hard(
        RoguelikeBattleTaskPlugin& a,
        const battle::DeploymentOper& o,
        const battle::roguelike::DeployInfoWithRank& d)
    {
        return a.deployment_hard_requirements_met(o, d);
    }

    static bool target(RoguelikeBattleTaskPlugin& a, const battle::DeploymentOper& o, Point tile)
    {
        return a.deployment_target_allowed(o, tile);
    }

    static void reset(RoguelikeBattleTaskPlugin& a)
    {
        a.m_used_tiles.clear();
        a.m_battlefield_opers.clear();
        a.m_plan_deployment_counts.clear();
        a.m_unverified_deployment_attempts.clear();
        a.m_unverified_deployment_tiles.clear();
        a.m_blacklist_location.clear();
    }

    static void hand(
        RoguelikeBattleTaskPlugin& a,
        const battle::roguelike::CombatData& d,
        std::vector<battle::DeploymentOper> hand,
        int cost)
    {
        a.m_deploy_plan = d.deploy_plan;
        a.m_deploy_plan_only = d.deploy_plan_only;
        a.m_reserve_deploy_cost = d.reserve_deploy_cost;
        a.m_cur_deployment_opers = std::move(hand);
        a.m_cost = cost;
    }

    static json::array candidates(RoguelikeBattleTaskPlugin& a)
    {
        bool waiting = false;
        json::array rows;
        for (const auto& c : a.build_prepared_authored_candidates(waiting)) {
            rows.emplace_back(
                json::object { { "name", c.oper_name },
                               { "plan", c.plan_index },
                               { "rank", c.rank },
                               { "cost", c.cost } });
        }
        return rows;
    }

    static bool wait(RoguelikeBattleTaskPlugin& a)
    {
        bool unused = false;
        for (const auto& c : a.build_prepared_authored_candidates(unused)) {
            if (!a.m_used_tiles.contains(c.placed) && c.cost <= a.m_cost) {
                return false;
            }
        }
        return a.do_best_deploy(false) == blackflow::AuthoredPlanResult::WaitingForCost;
    }

    static void bind(
        RoguelikeBattleTaskPlugin& actor,
        const std::shared_ptr<blackflow::BlackFlowSession>& session,
        const std::shared_ptr<RoguelikeConfig>& config,
        const blackflow::BlackFlowRecruitmentDutyCatalog& catalog)
    {
        actor.set_blackflow_session(session);
        actor.m_stage_name = "光荣远征";
        actor.m_active_prepared_primary = blackflow::build_prepared_primary_components(
            catalog,
            config->status(),
            config->account_client(),
            config->account_uid(),
            { "凯尔希·思衡托" });
        actor.m_active_prepared_primary->stage = actor.preparation_stage_context();
    }

    static bool scoped(RoguelikeBattleTaskPlugin& a)
    {
        return a.prepared_primary_current() && a.m_active_prepared_primary->stage.has_value();
    }

    static void corrupt(RoguelikeBattleTaskPlugin& a) { a.m_active_prepared_primary->uid = "other-uid"; }

    static void occupancy(RoguelikeBattleTaskPlugin& a, Point p, const std::string& n, battle::Role role)
    {
        a.m_used_tiles[p] = { role, n };
    }

    static void level(RoguelikeBattleTaskPlugin& a, const std::string& n, int e, int l)
    {
        elite(a, n, e);
        if (e >= 0) {
            a.m_config->status().opers[n].level = l;
        }
    }
};
} // namespace asst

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
    map.observation_id = "controlled_glory_topology_not_live_map";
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
    map.edges = { { 0, 1, true, true, false, 1, "controlled_glory" },
                  { 1, 2, true, true, false, 1, "controlled_glory" } };
    if (alternative) {
        for (auto pair : std::vector<std::pair<int, int>> { { 0, 3 }, { 3, 4 }, { 4, 5 }, { 5, 2 } }) {
            map.edges.push_back({ pair.first, pair.second, true, true, false, 1, "controlled_glory" });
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
            "controlled_glory_bound_title",
            "controlled_glory_preview",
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

using namespace asst::battle;
using A = asst::RoguelikePreparedPrimaryTestAccess;

auto duty(const asst::battle::roguelike::CombatData& d, int idx)
{
    for (const auto& [g, vs] : d.deploy_plan) {
        for (const auto& v : vs) {
            if (v.plan_index == idx) {
                return v;
            }
        }
    }
    return asst::battle::roguelike::DeployInfoWithRank {};
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    std::filesystem::path repo(argv[1]), root(argv[2]), out(argv[3]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    auto cfg = std::make_shared<RoguelikeConfig>();
    cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } });
    cfg->bind_account("Bilibili", "controlled-glory-uid");
    cfg->status().run_id = "controlled-glory-run";
    cfg->set_start_opers({ { "维什戴尔", false } });
    RoguelikeOper observed;
    observed.elite = 2;
    observed.level = 90;
    observed.preparation.operator_id = "char_1052_kalts2";
    observed.preparation.selected_skill = 2;
    observed.preparation.displayed_skill_levels = { 7, 10, -1 };
    observed.preparation.training_sequence = 10;
    observed.preparation.selection_sequence = 10;
    cfg->status().opers["凯尔希·思衡托"] = observed;
    BlackFlowRecruitmentDutyCatalog catalog;
    bool catalogok = catalog.load(
        ResDir.get() / utils::path("roguelike/BlackFlow/recruitment_duties.json"),
        ResDir.get() / utils::path("roguelike/BlackFlow/operator_training.json"),
        ResDir.get() / utils::path("battle_data.json"));
    std::string error;
    auto session = controlled_session(false, NodeType::BattleNormal, error);
    if (!session) {
        return 4;
    }
    if (!session->bind_routing_identity(cfg->account_client(), cfg->account_uid(), cfg->status().run_id, &error)) {
        return 4;
    }
    ReadinessReplayPort port;
    port.session = session;
    port.config = cfg;
    port.include_evidence = false;
    port.recognized.stage_title = "光荣远征";
    port.recognized.displayed_type = NodeType::BattleNormal;
    port.recognized.identity_revealed = true;
    bool preparedContext = false;
    for (int i = 0; i < 4 && !preparedContext; ++i) {
        if (!session->transaction()) {
            if (!session->plan(&error)) {
                break;
            }
            auto acts = enumerate_move_actions(session->map().snapshot(), session->run());
            auto it = std::ranges::find_if(acts, [&](const auto& x) {
                auto* n = session->map().snapshot().find_node(x.candidate.target);
                return x.candidate.movement == MovementKind::Walk && n && n->position == GridPosition { 2, 1 };
            });
            if (it == acts.end() || !session->begin_transaction(it->candidate, &error)) {
                break;
            }
        }
        MovePreview replayPreview;
        bool replayPanel = false;
        if (!port.preview(
                session->transaction()->proposal(),
                session->viewport(),
                replayPreview,
                replayPanel,
                &error) ||
            !replayPanel) {
            break;
        }
        (void)session->accept_preview(replayPreview, &error);
        if (session->transaction() && session->validate_commit(&error)) {
            EnteredPageObservation entered;
            entered.classified_type = NodeType::BattleNormal;
            preparedContext = session->commit(entered, &error);
        }
    }
    if (!preparedContext) {
        std::cerr << "fixture bounded prepare failed " << error;
        return 9;
    }

    RoguelikeBattleTaskPlugin a({}, nullptr, "GloryUpZeroInput", cfg, nullptr);
    int count = 0, fail = 0;
    json::array checks, builders;
    auto ck = [&](bool v, const char* s) {
        ++count;
        fail += !v;
        checks.emplace_back(json::object { { "label", s }, { "passed", v } });
        if (!v) {
            std::cerr << "FAIL " << s << '\n';
        }
    };
    ck(catalogok, "actual training catalog");
    ck(A::initialize(a), "actual Glory tilepack");
    A::bind(a, session, cfg, catalog);
    ck(A::scoped(a), "real session preview supplies current prepared lease");
    if (!A::scoped(a)) {
        return 11;
    }
    DeploymentOper thinking { .role = Role::Medic, .name = "凯尔希·思衡托" };
    thinking.cost = 19;
    thinking.available = false;
    DeploymentOper ew { .role = Role::Sniper, .name = "维什戴尔" };
    ew.cost = 24;
    ew.available = false;
    DeploymentOper carda { .role = Role::Caster, .name = "卡达" };
    carda.cost = 18;
    carda.available = false;
    A::level(a, thinking.name, 2, 90);
    A::level(a, ew.name, 2, 90);
    A::level(a, carda.name, 1, 60);
    ck(RoguelikeCopilot.load(root / "baseline_resources"), "baseline parser");
    auto base = RoguelikeCopilot.get_stage_data("光荣远征");
    if (!base) {
        return 5;
    }
    auto oldmed = duty(*base, 3);
    ck(!A::hard(a, thinking, oldmed), "baseline exact-name rejects Thinking");
    oldmed.operator_names = { thinking.name };
    ck(!A::hard(a, thinking, oldmed), "name-only admission still fails EW base coverage4,6UP");
    oldmed.location = { 4, 4 };
    ck(A::hard(a, thinking, oldmed), "4,4 geometrically covers both");
    ck(!A::target(a, thinking, { 4, 4 }), "4,4 forbidden cannot deploy");
    ck(RoguelikeCopilot.load(root / "resources"), "candidate parser");
    auto d = RoguelikeCopilot.get_stage_data("光荣远征");
    if (!d) {
        return 6;
    }
    auto ep = duty(*d, 1), sp = duty(*d, 2), cp = duty(*d, 3);
    ck(ep.minimum_elite == 1 && ep.required_attack_tiles == std::vector<Point> { { 5, 3 } },
       "EW E1 retained central-only contract");
    ck(ep.direction == DeployDirection::Up, "EW UP authored");
    ck(A::hard(a, ew, ep), "EW E2 core hard gate");
    auto range = A::range(a, ew, DeployDirection::Up);
    ck(std::ranges::find(range, Point { 2, 2 } - ep.location) != range.end(), "E2 base contains upper cannon");
    A::level(a, ew.name, 1, 80);
    ck(A::hard(a, ew, ep), "EW E1 remains selectable");
    range = A::range(a, ew, DeployDirection::Up);
    ck(std::ranges::find(range, Point { 2, 2 } - ep.location) != range.end(),
       "E1 actual3-9 also contains upper cannon per pinned primary");
    A::level(a, ew.name, 2, 90);
    ck(A::target(a, thinking, { 4, 5 }) && A::hard(a, thinking, sp),
       "E2 S2 current base dual-heal qualified at real highland4,5");
    cfg->status().opers[thinking.name].preparation.selected_skill = 1;
    A::bind(a, session, cfg, catalog);
    ck(!A::hard(a, thinking, sp), "S1 cannot fill S2 duty");
    cfg->status().opers[thinking.name] = observed;
    cfg->status().opers[thinking.name].preparation.selection_sequence = 0;
    A::bind(a, session, cfg, catalog);
    ck(!A::hard(a, thinking, sp), "unknown current selected lease rejects");
    cfg->status().opers[thinking.name] = observed;
    A::bind(a, session, cfg, catalog);
    A::corrupt(a);
    ck(!A::hard(a, thinking, sp), "wrong UID prepared lease rejects");
    A::bind(a, session, cfg, catalog);
    A::level(a, thinking.name, 1, 80);
    ck(!A::hard(a, thinking, sp), "E1 Thinking not admitted to E2 support");
    A::level(a, thinking.name, -1, 0);
    ck(!A::hard(a, thinking, sp), "unknown phase rejects");
    A::level(a, thinking.name, 2, 90);
    auto hand = [&](int budget) {
        carda.available = budget >= carda.cost;
        A::hand(a, *d, { ew, thinking, carda }, budget);
    };
    auto rows = [&](const char* name) {
        auto x = A::candidates(a);
        builders.emplace_back(json::object { { "case", name }, { "rows", x } });
        return x;
    };
    A::reset(a);
    hand(0);
    auto cr = rows("initial-allheld");
    ck(!cr.empty() && cr[0].at("name").as_string() == ew.name, "EW authored before Thinking and caster");
    ck(A::wait(a), "all unavailable budget0 waits earlier EW24 without input");
    A::occupancy(a, { 4, 3 }, ew.name, Role::Sniper);
    A::occupancy(a, { 5, 5 }, "机械师", Role::Tank);
    hand(18);
    cr = rows("support19-caster18-budget18");
    ck(std::ranges::any_of(cr, [&](const auto& x) { return x.at("name").as_string() == thinking.name; }),
       "DP18 actual builder retains higher support19; scheduler call skipped "
       "because lower affordable input would be possible");
    hand(17);
    ck(A::wait(a),
       "safe all-over-budget DP17 scheduler waits qualified "
       "support19 before caster18");
    cfg->status().opers[thinking.name].preparation.selected_skill = 1;
    A::bind(a, session, cfg, catalog);
    hand(17);
    cr = rows("S1fallback");
    ck(std::ranges::none_of(cr, [&](const auto& x) { return x.at("name").as_string() == thinking.name; }),
       "invalid support has no candidate or budget claim");
    ck(std::ranges::any_of(cr, [&](const auto& x) { return x.at("name").as_string() == carda.name; }),
       "invalid support retains actual caster fallback");
    ck(A::wait(a), "DP17 waits caster18 not invalid support19");
    cfg->status().opers[thinking.name] = observed;
    A::bind(a, session, cfg, catalog);
    A::occupancy(a, { 4, 5 }, carda.name, Role::Caster);
    hand(0);
    cr = rows("casteralreadydeployed");
    ck(std::ranges::none_of(cr, [&](const auto& x) { return x.at("name").as_string() == thinking.name; }),
       "existing caster excludes Thinking same-cell candidate");
    ck(!A::wait(a), "existing caster does not wait phantom support");
    A::occupancy(a, { 4, 5 }, thinking.name, Role::Medic);
    cr = rows("supportalreadydeployed");
    ck(std::ranges::none_of(cr, [&](const auto& x) { return x.at("name").as_string() == carda.name; }),
       "existing support excludes caster same-cell candidate");
    A::reset(a);
    cfg->status().opers[thinking.name].preparation.selected_skill = 1;
    A::bind(a, session, cfg, catalog);
    A::hand(a, *d, { thinking }, 0);
    ck(A::candidates(a).empty() && !A::wait(a), "only unknown support does not wait infinitely");
    std::ofstream(out / "checks.json") << json::value(
                                              json::object { { "checks", checks },
                                                             { "failures", fail },
                                                             { "builders", builders },
                                                             { "device_inputs", 0 } })
                                              .format();
    std::cout << "GLORY_UP " << count << "/" << fail << " device_inputs0\n";
    return fail ? 1 : 0;
}
