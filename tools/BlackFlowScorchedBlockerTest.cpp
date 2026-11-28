#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowScrapTrade.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"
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
        key.name = "焦土之家";
        const auto map = TilePack::find_level(key);
        if (!map) {
            return false;
        }
        actor.m_map_data = *map;
        actor.m_stage_name = "焦土之家";
        auto tiles = TilePack::calc(*map);
        actor.m_normal_tile_info = std::move(tiles.normal_tile_info);
        actor.m_side_tile_info = std::move(tiles.side_tile_info);
        return actor.m_normal_tile_info.size() == 77;
    }

    static void elite(RoguelikeBattleTaskPlugin& a, const std::string& name, int elite)
    {
        if (elite < 0) {
            a.m_oper_elite.erase(name);
        }
        else {
            a.m_oper_elite[name] = elite;
        }
        if (elite >= 0) {
            a.m_config->status().opers[name] = RoguelikeOper { .elite = elite, .level = elite == 2 ? 90 : 55 };
        }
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

    static battle::LocationType tile(RoguelikeBattleTaskPlugin& a, Point tile)
    {
        return a.m_normal_tile_info.at(tile).buildable;
    }

    static Point pixel(RoguelikeBattleTaskPlugin& a, Point p) { return a.m_normal_tile_info.at(p).pos; }

    static void occupy(RoguelikeBattleTaskPlugin& a, Point tile)
    {
        a.m_used_tiles[tile] = { battle::Role::Sniper, "维什戴尔" };
    }

    static void clear_occupancy(RoguelikeBattleTaskPlugin& a) { a.m_used_tiles.clear(); }

    static bool stage_reset(RoguelikeBattleTaskPlugin& a)
    {
        a.clear();
        return initialize(a);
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

    static bool commit(
        RoguelikeBattleTaskPlugin& a,
        Point p,
        battle::DeploymentOutcome outcome,
        const std::string& name = "障碍物",
        battle::Role role = battle::Role::Drone)
    {
        return battle::commit_verified_deployment(outcome, [&] { a.register_deployed_oper(role, name, p); });
    }

    static int occupied(const RoguelikeBattleTaskPlugin& a) { return static_cast<int>(a.m_used_tiles.size()); }

    static int battlefield(const RoguelikeBattleTaskPlugin& a)
    {
        return static_cast<int>(a.m_battlefield_opers.size());
    }

    static void erase(RoguelikeBattleTaskPlugin& a, Point p) { a.m_used_tiles.erase(p); }

    static void quarantine(RoguelikeBattleTaskPlugin& a, Point p) { a.m_unverified_deployment_tiles[p] = 3; }

    static void failed(RoguelikeBattleTaskPlugin& a, Point p)
    {
        a.m_unverified_deployment_attempts[{ { battle::Role::Drone, "障碍物" }, p }] = 1;
    }

    static void blacklist(RoguelikeBattleTaskPlugin& a, Point p) { a.m_blacklist_location.emplace(p); }

    static void counts(RoguelikeBattleTaskPlugin& a)
    {
        a.m_plan_deployment_counts[0] = 1;
        a.m_plan_deployment_counts[1] = 1;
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
        return a.do_best_deploy(false) == blackflow::AuthoredPlanResult::WaitingForCost;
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

asst::battle::roguelike::DeployInfoWithRank duty(const asst::battle::roguelike::CombatData& d, int i)
{
    for (const auto& [g, ps] : d.deploy_plan) {
        for (const auto& p : ps) {
            if (p.plan_index == i) {
                return p;
            }
        }
    }
    return {};
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::battle;
    using A = RoguelikePreparedPrimaryTestAccess;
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
    if (!cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } })) {
        return 4;
    }
    cfg->set_start_opers({ { "维什戴尔", false } });
    RoguelikeBattleTaskPlugin a({}, nullptr, "ScorchedR15cOffline", cfg, nullptr);
    json::array checks, budgets;
    int fail = 0;
    auto ck = [&](bool v, const char* label) {
        checks.emplace_back(json::object { { "passed", v }, { "label", label } });
        fail += !v;
        if (!v) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    ck(A::initialize(a), "actual77tile initializes");
    DeploymentOper g { .role = Role::Tank, .name = "古米" };
    g.cost = 18;
    g.available = true;
    DeploymentOper mech { .role = Role::Tank, .name = "机械师" };
    mech.cost = 19;
    mech.available = false;
    DeploymentOper ew { .role = Role::Sniper, .name = "维什戴尔" };
    ew.cost = 24;
    ew.available = false;
    A::level(a, g.name, 2, 1);
    A::level(a, mech.name, 1, 80);
    A::level(a, ew.name, 2, 90);
    ck(RoguelikeCopilot.load(root / "baseline_resources"), "baseline parser accepts");
    auto base = RoguelikeCopilot.get_stage_data("焦土之家");
    if (!base) {
        return 5;
    }
    A::commit(a, { 3, 3 }, DeploymentOutcome::Confirmed);
    A::commit(a, { 6, 1 }, DeploymentOutcome::Confirmed);
    ck(!A::hard(a, g, duty(*base, 2)), "actual E2level1 Gumi fails old adjacent attack gate with both boxes");
    A::reset(a);
    ck(!A::hard(a, g, duty(*base, 6)), "actual Gumi fails old adjacent attack gate in fallback");
    ck(RoguelikeCopilot.load(root / "resources"), "candidate parser accepts");
    auto d = RoguelikeCopilot.get_stage_data("焦土之家");
    if (!d) {
        return 6;
    }
    auto primary = duty(*d, 2), fallback = duty(*d, 3), backup = duty(*d, 7), backupfallback = duty(*d, 8);
    ck(!A::hard(a, g, fallback) && A::hard(a, g, backupfallback), "zero box complementary fallback only");
    A::commit(a, { 3, 3 }, DeploymentOutcome::Unknown);
    ck(!A::hard(a, g, fallback), "unconfirmed obstacle cannot enable down branch");
    A::commit(a, { 3, 3 }, DeploymentOutcome::Confirmed);
    ck(!A::hard(a, g, fallback) && A::hard(a, g, backupfallback), "one box complementary fallback only");
    A::commit(a, { 6, 1 }, DeploymentOutcome::Confirmed);
    ck(A::hard(a, g, fallback) && !A::hard(a, g, backupfallback),
       "two confirmed same-name boxes enable exactly down pure blocker");
    ck(A::target(a, g, fallback.location), "actual Gumi legal melee down target");
    ck(!A::hard(a, g, primary) && A::hard(a, mech, primary),
       "extended attack primary remains distinct and Mech retains qualification");
    A::level(a, g.name, 1, 60);
    ck(A::hard(a, g, fallback), "actual E1 level60 Gumi base3 qualifies");
    A::level(a, g.name, 0, 45);
    ck(!A::hard(a, g, fallback), "E0 Gumi base2 does not qualify");
    A::level(a, g.name, -1, 0);
    ck(!A::hard(a, g, fallback), "unknown observed phase does not qualify");
    A::level(a, g.name, 2, 1);
    DeploymentOper myrtle { .role = Role::Pioneer, .name = "桃金娘" };
    A::level(a, myrtle.name, 1, 60);
    ck(!A::hard(a, myrtle, fallback), "Bearer not persistent3 fallback");
    DeploymentOper duelist { .role = Role::Tank, .name = "森蚺" };
    A::level(a, duelist.name, 2, 90);
    ck(!A::hard(a, duelist, fallback), "one block duelist excluded by real base capacity");
    A::erase(a, { 6, 1 });
    ck(!A::hard(a, g, fallback) && A::hard(a, g, backupfallback), "removed box revokes down qualification");
    A::commit(a, { 6, 1 }, DeploymentOutcome::Confirmed, "结构性原理");
    ck(!A::hard(a, g, fallback), "other summon identity cannot establish two-box plan");
    A::erase(a, { 6, 1 });
    A::commit(a, { 6, 1 }, DeploymentOutcome::Confirmed);
    A::quarantine(a, { 6, 1 });
    ck(!A::hard(a, g, fallback), "quarantined box revokes primary and fallback down");
    A::reset(a);
    A::commit(a, { 3, 3 }, DeploymentOutcome::Confirmed);
    A::commit(a, { 6, 1 }, DeploymentOutcome::Confirmed);
    A::hand(a, *d, { ew, g }, 18);
    auto rows = A::candidates(a);
    budgets.emplace_back(json::object { { "case", "Gumi18_EW24_budget18" }, { "rows", rows } });
    ck(!rows.empty() && rows[0].at("name").as_string() == g.name && rows[0].at("plan").as_integer() == 3,
       "real candidate builder selects Gumi pure-blocker duty ahead of EW");
    A::hand(a, *d, { ew, g, mech }, 18);
    rows = A::candidates(a);
    budgets.emplace_back(json::object { { "case", "Mech19_Gumi18_EW24_budget18" }, { "rows", rows } });
    ck(!rows.empty() && rows[0].at("name").as_string() == mech.name && rows[0].at("plan").as_integer() == 2,
       "real candidate builder preserves extended attack primary before fallback");
    ck(A::wait(a), "actual strict reservation waits for19DP Mech without deploying affordable lower-ranked fallback");
    A::reset(a);
    A::hand(a, *d, { ew, g }, 17);
    g.available = false;
    A::hand(a, *d, { ew, g }, 17);
    ck(A::wait(a), "actual17DP scheduler waits for18DP Gumi with no input");
    A::reset(a);
    ck(A::target(a, g, backupfallback.location) && A::hard(a, g, backupfallback),
       "actual unboxed Gumi backup remains legal and qualified");
    auto grass = BlackFlowScrapMarket.find("恋心草");
    ck(grass.has_value(), "G17 actual market catalog found");
    if (grass) {
        blackflow::ScrapLedger ledger;
        ledger.reset({ "恋心草", "无缘果", "报废假肢", "标准引擎" }, true);
        const auto& item = grass->get();
        std::unordered_set<std::string> oldtable = { "枯苔藓球", "光彩松露", "恋家果", "霜晶树", "笼控器", "浪花" };
        auto newtable = oldtable;
        newtable.emplace("恋心草");
        ck(item.category == blackflow::ScrapCategory::Natural && item.growth_per_acquisition == 0,
           "G17 is natural and battle-growth must not be mislabeled per-acquisition");
        ck(!ledger.may_sell(item, oldtable), "same-visit postcultivation survey is retained by old idle table");
        ck(ledger.may_sell(item, newtable) && item.growth_per_acquisition == 0,
           "same-visit Prepare zero-acquisition-growth path can sell G17 with minimal table addition");
        ledger.record_sale("恋心草");
        ck(!ledger.may_sell(item, newtable),
           "confirmed sale ledger prevents extra same-name sell when exact inventory exhausted");
    }
    std::ofstream(out / "checks.json") << json::value(
                                              json::object {
                                                  { "checks", checks },
                                                  { "failures", fail },
                                                  { "budgets", budgets },
                                                  { "device_inputs", 0 },
                                                  { "qualification",
                                                    "actual production parser hard gates candidate builder and "
                                                    "no-input budget waiting; not survival or gameplay acceptance" } })
                                              .format();
    return fail ? 1 : 0;
}
