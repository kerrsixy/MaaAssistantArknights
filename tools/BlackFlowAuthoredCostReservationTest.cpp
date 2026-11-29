#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace asst
{
class RoguelikePreparedPrimaryTestAccess
{
public:
    static bool init(RoguelikeBattleTaskPlugin& a)
    {
        TilePack::LevelKey key;
        key.name = "黑色逆流";
        auto map = TilePack::find_level(key);
        if (!map) {
            return false;
        }
        a.m_map_data = *map;
        a.m_stage_name = key.name;
        auto tiles = TilePack::calc(*map);
        a.m_normal_tile_info = std::move(tiles.normal_tile_info);
        a.m_side_tile_info = std::move(tiles.side_tile_info);
        return !a.m_normal_tile_info.empty();
    }

    static void setup(
        RoguelikeBattleTaskPlugin& a,
        const battle::roguelike::CombatData& data,
        const std::vector<battle::DeploymentOper>& hand,
        int dp,
        bool protected_field)
    {
        a.m_deploy_plan = data.deploy_plan;
        a.m_reserve_deploy_cost = data.reserve_deploy_cost;
        a.m_deploy_plan_only = data.deploy_plan_only;
        a.m_cur_deployment_opers = hand;
        a.m_cost = dp;
        a.m_kills = 0;
        a.m_first_deploy = false;
        a.m_used_tiles.clear();
        a.m_blacklist_location.clear();
        a.m_plan_deployment_counts.clear();
        a.m_battlefield_opers.clear();
        a.m_deployed_time.clear();
        if (protected_field) {
            a.m_used_tiles[{ 4, 3 }] = { battle::Role::Warrior, "司霆惊蛰" };
            a.m_used_tiles[{ 5, 4 }] = { battle::Role::Tank, "古米" };
            a.m_used_tiles[{ 3, 4 }] = { battle::Role::Medic, "清流" };
        }
    }

    static void observed(RoguelikeBattleTaskPlugin& a, const json::value& entries)
    {
        for (const auto& o : entries.as_array()) {
            const auto n = o.at("name").as_string();
            a.m_oper_elite[n] = o.at("elite").as_integer();
            auto& x = a.m_config->status().opers[n];
            x.elite = o.at("elite").as_integer();
            x.level = o.at("level").as_integer();
            x.preparation.operator_id = o.at("operator_id").as_string();
            x.preparation.selected_skill = o.at("selected_skill").as_integer();
            for (std::size_t i = 0; i < 3; ++i) {
                x.preparation.displayed_skill_levels[i] = o.at("displayed_skill_levels").at(i).as_integer();
            }
            x.preparation.training_sequence = o.at("training_source_sequence").as_integer();
            x.preparation.selection_sequence = o.at("selection_source_sequence").as_integer();
        }
    }

    static void elite(RoguelikeBattleTaskPlugin& a, const std::string& n, int e)
    {
        a.m_oper_elite[n] = e;
        a.m_config->status().opers[n].elite = e;
        a.m_config->status().opers[n].level = e == 1 ? 80 : 90;
    }

    static json::array rows(RoguelikeBattleTaskPlugin& a)
    {
        bool success = false;
        json::array out;
        for (const auto& x : a.build_prepared_authored_candidates(success)) {
            out.emplace_back(
                json::object { { "name", x.oper_name },
                               { "rank", x.rank },
                               { "plan", x.plan_index },
                               { "cost", x.cost },
                               { "tile", json::array { x.placed.x, x.placed.y } } });
        }
        return out;
    }

    static bool wait(RoguelikeBattleTaskPlugin& a)
    {
        return a.do_best_deploy(false) == blackflow::AuthoredPlanResult::WaitingForCost;
    }

    static bool no_action(RoguelikeBattleTaskPlugin& a)
    {
        return a.do_best_deploy(false) == blackflow::AuthoredPlanResult::NoAction;
    }

    static bool costwait(const battle::DeploymentOper& o, int dp)
    {
        return RoguelikeBattleTaskPlugin::deployment_cost_wait_required(o, dp);
    }

    static bool covers(
        RoguelikeBattleTaskPlugin& a,
        const battle::DeploymentOper& o,
        Point origin,
        battle::DeployDirection dir,
        const std::vector<Point>& targets)
    {
        auto range = a.get_attack_range(o, dir);
        return std::ranges::all_of(targets, [&](Point t) {
            return std::ranges::find(range, t - origin) != range.end();
        });
    }

    static bool legal(RoguelikeBattleTaskPlugin& a, const battle::DeploymentOper& o, Point t)
    {
        return a.deployment_target_allowed(o, t);
    }

    static void block(RoguelikeBattleTaskPlugin& a, Point p) { a.m_blacklist_location.insert(p); }
};
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::battle;
    using A = RoguelikePreparedPrimaryTestAccess;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), root(argv[2]), out(argv[3]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    auto cfg = std::make_shared<RoguelikeConfig>();
    if (!cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } })) {
        return 4;
    }
    cfg->status().run_id = "controlled_actual20b_preparation_replay";
    cfg->set_start_opers({ { "维什戴尔", false } });
    RoguelikeBattleTaskPlugin actor({}, nullptr, "DarkCurrentBudgetReadOnly", cfg, nullptr);
    int checks = 0, failures = 0;
    auto ck = [&](bool b, const char* text) {
        ++checks;
        failures += !b;
        if (!b) {
            std::cerr << "FAIL " << text << '\n';
        }
    };
    ck(A::init(actor), "actual TilePack 黑色逆流 geometry");
    auto actual = json::open(root / L"actual_preparation.json");
    if (!actual) {
        return 5;
    }
    A::observed(actor, actual->at("operators"));
    ck(RoguelikeCopilot.load(root / L"baseline_resources"), "actual baseline parser");
    auto old = RoguelikeCopilot.get_stage_data("黑色逆流");
    if (!old) {
        return 6;
    }
    ck(!old->reserve_deploy_cost && !old->deploy_plan_only, "old hybrid budget flags are false");
    ck(RoguelikeCopilot.load(root / L"resources"), "actual candidate parser");
    auto now = RoguelikeCopilot.get_stage_data("黑色逆流");
    if (!now) {
        return 7;
    }
    ck(now->reserve_deploy_cost && !now->deploy_plan_only, "only strict authored budget is enabled, hybrid retained");
    DeploymentOper ew { .role = Role::Sniper, .name = "维什戴尔" };
    ew.cost = 24;
    ew.available = false;
    DeploymentOper carda { .role = Role::Caster, .name = "卡达" };
    carda.cost = 18;
    carda.available = true;
    DeploymentOper saint { .role = Role::Caster, .name = "圣聆初雪" };
    saint.cost = 24;
    saint.available = false;
    DeploymentOper gumi { .role = Role::Tank, .name = "古米" };
    gumi.cost = 16;
    gumi.available = false;
    DeploymentOper medic { .role = Role::Medic, .name = "清流" };
    medic.cost = 17;
    medic.available = false;
    DeploymentOper leizi { .role = Role::Warrior, .name = "司霆惊蛰" };
    leizi.cost = 12;
    leizi.available = true;
    A::setup(actor, *now, { leizi, gumi, medic, carda, ew, saint }, 12, false);
    carda.available = false;
    A::setup(actor, *now, { leizi, gumi, medic, carda, ew, saint }, 12, false);
    auto opening = A::rows(actor);
    ck(!opening.empty() && opening.at(0).at("name").as_string() == "古米",
       "necessary initial blocker remains first authored task");
    ck(std::ranges::none_of(opening, [](const auto& r) { return r.at("name").as_string() == "司霆惊蛰"; }),
       "actual Leizi only-Mlynar group is not this author's blocking slot");
    ck(A::wait(actor), "real do_best at DP12 waits for Gumi16, no generic initial Leizi dispatch");
    carda.available = true;
    A::setup(actor, *old, { ew, carda, saint }, 19, true);
    auto oldrows = A::rows(actor);
    int ewrank = 999, crank = 999;
    for (const auto& r : oldrows) {
        if (r.at("name").as_string() == ew.name) {
            ewrank = std::min(ewrank, r.at("rank").as_integer());
        }
        if (r.at("name").as_string() == carda.name) {
            crank = std::min(crank, r.at("rank").as_integer());
        }
    }
    ck(ewrank < crank && A::costwait(ew, 19),
       "baseline actual ranks prefer EW but lack fee; prior live Carda takeover retained");
    A::setup(actor, *now, { ew, carda, saint }, 19, true);
    ck(A::wait(actor), "real do_best DP19 cannot spend Carda18 ahead of waiting EW24");
    A::setup(actor, *now, { ew, carda, saint }, 23, true);
    ck(A::wait(actor), "real do_best DP23 retains one-DP short core budget");
    ew.available = true;
    A::setup(actor, *now, { ew, carda, saint }, 24, true);
    auto ready = A::rows(actor);
    ck(!ready.empty() && ready.at(0).at("name").as_string() == ew.name &&
           ready.at(0).at("tile").at(0).as_integer() == 5 && ready.at(0).at("tile").at(1).as_integer() == 5,
       "actual collector puts ready EW first at authored5,5; no dispatch executed");
    // Terrain/range questions use an explicitly empty geometry state. The
    // preceding real budget probes retain their observed occupied slots.
    A::setup(actor, *now, { ew, carda, saint }, 24, false);
    ck(A::legal(actor, ew, { 5, 5 }) && A::covers(actor, ew, { 5, 5 }, DeployDirection::Up, { { 4, 3 }, { 5, 4 } }),
       "actual E2 EW base range covers gate blocker and forward block");
    A::elite(actor, ew.name, 1);
    ck(A::covers(actor, ew, { 5, 5 }, DeployDirection::Up, { { 4, 3 }, { 5, 4 } }),
       "controlled E1 EW retains base coverage, no global E2-only gate");
    A::elite(actor, ew.name, 2);
    ck(A::legal(actor, medic, { 3, 4 }) &&
           A::covers(actor, medic, { 3, 4 }, DeployDirection::Right, { { 4, 3 }, { 5, 4 }, { 5, 5 } }),
       "actual E1 Clearstream base medical geometry covers both ground tiles and EW");
    ck(A::legal(actor, leizi, { 4, 3 }) && A::covers(actor, leizi, { 4, 3 }, DeployDirection::Down, { { 4, 4 } }) &&
           !A::covers(actor, leizi, { 4, 3 }, DeployDirection::Down, { { 5, 4 } }),
       "actual Leizi deployed Down base geometry is measured, not author's Right");
    A::setup(actor, *now, { carda }, 18, true);
    auto absent = A::rows(actor);
    ck(!absent.empty() && absent.at(0).at("name").as_string() == carda.name,
       "missing core keeps actual eligible Carda fallback; no guessed unavailable core reserve");
    ew.available = false;
    ew.cost = 0;
    A::setup(actor, *now, { ew }, 19, true);
    ck(!A::costwait(ew, 19) && A::no_action(actor), "unknown core cost cannot create an indefinite positive cost-wait");
    ew.cost = 24;
    A::setup(actor, *now, { ew }, -1, true);
    ck(!A::costwait(ew, -1) && A::no_action(actor), "unknown current DP cannot reserve a fabricated budget");
    A::setup(actor, *now, { ew }, 19, true);
    A::block(actor, { 5, 5 });
    A::block(actor, { 4, 5 });
    A::block(actor, { 6, 3 });
    ck(A::no_action(actor), "no deployable core target releases strict waiting");
    A::setup(actor, *now, { medic, ew }, 17, false);
    A::block(actor, { 4, 3 });
    A::block(actor, { 5, 4 });
    auto healing = A::rows(actor);
    ck(!healing.empty() && healing.at(0).at("name").as_string() == medic.name,
       "necessary healing remains ahead of EW, not displaced by priority string");
    std::ofstream(out / L"darkcurrent20b_budget.json")
        << json::object { { "checks", checks },
                          { "failures", failures },
                          { "actual_preparation_replayed", true },
                          { "old_collector", oldrows },
                          { "new_ready_collector", ready },
                          { "opening_collector", opening },
                          { "controller_inputs", 0 },
                          { "capture_calls", 0 },
                          { "full_actor_dispatch_executed", false },
                          { "actual_do_best_waiting_branch_executed", true },
                          { "not_a_live_survival_or_damage_proof", true } };
    std::cout << "DARKCURRENT20B_BUDGET " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
