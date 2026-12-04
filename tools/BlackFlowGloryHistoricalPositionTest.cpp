#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"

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
        actor.m_stage_name = key.name;
        auto tiles = TilePack::calc(*map);
        actor.m_normal_tile_info = std::move(tiles.normal_tile_info);
        actor.m_side_tile_info = std::move(tiles.side_tile_info);
        return !actor.m_normal_tile_info.empty();
    }

    static void phase(RoguelikeBattleTaskPlugin& actor, const std::string& name, int value)
    {
        if (value < 0) {
            actor.m_oper_elite.erase(name);
        }
        else {
            actor.m_oper_elite[name] = value;
        }
    }

    static bool hard(
        RoguelikeBattleTaskPlugin& actor,
        const battle::DeploymentOper& oper,
        const battle::roguelike::DeployInfoWithRank& plan)
    {
        return actor.deployment_hard_requirements_met(oper, plan);
    }

    static bool target(RoguelikeBattleTaskPlugin& actor, const battle::DeploymentOper& oper, Point p)
    {
        return actor.deployment_target_allowed(oper, p);
    }

    static bool covers(
        RoguelikeBattleTaskPlugin& actor,
        const battle::DeploymentOper& oper,
        Point location,
        battle::DeployDirection direction,
        Point target)
    {
        const auto range = actor.get_attack_range(oper, direction);
        return std::ranges::find(range, target - location) != range.end();
    }

    static void
        set(RoguelikeBattleTaskPlugin& actor,
            const battle::roguelike::CombatData& data,
            std::vector<battle::DeploymentOper> hand,
            int dp)
    {
        actor.m_deploy_plan = data.deploy_plan;
        actor.m_deploy_plan_only = data.deploy_plan_only;
        actor.m_reserve_deploy_cost = data.reserve_deploy_cost;
        actor.m_blacklist_location = data.blacklist_location;
        actor.m_cur_deployment_opers = std::move(hand);
        actor.m_cost = dp;
    }

    static void occupy(RoguelikeBattleTaskPlugin& actor, Point p, const battle::DeploymentOper& oper)
    {
        actor.m_used_tiles[p] = { oper.role, oper.name };
        actor.m_battlefield_opers[{ oper.role, oper.name }] = p;
    }

    static void reset(RoguelikeBattleTaskPlugin& actor)
    {
        actor.m_used_tiles.clear();
        actor.m_battlefield_opers.clear();
        actor.m_plan_deployment_counts.clear();
        actor.m_unverified_deployment_attempts.clear();
        actor.m_unverified_deployment_tiles.clear();
    }

    static json::array rows(RoguelikeBattleTaskPlugin& actor)
    {
        bool waiting = false;
        json::array result;
        for (const auto& row : actor.build_prepared_authored_candidates(waiting)) {
            result.emplace_back(
                json::object { { "name", row.oper_name },
                               { "plan_index", row.plan_index },
                               { "cost", row.cost },
                               { "rank", row.rank } });
        }
        return result;
    }

    static bool safe_cost_wait(RoguelikeBattleTaskPlugin& actor)
    {
        bool unused = false;
        for (const auto& row : actor.build_prepared_authored_candidates(unused)) {
            if (!actor.m_used_tiles.contains(row.placed) && row.cost <= actor.m_cost) {
                return false;
            }
        }
        return actor.do_best_deploy(false) == blackflow::AuthoredPlanResult::WaitingForCost;
    }

    static bool automatic_skill_denied(RoguelikeBattleTaskPlugin& actor, const battle::DeploymentOper& oper, int plan)
    {
        actor.configure_deployed_skill({ oper.role, oper.name }, plan);
        return actor.m_skill_usage.at({ oper.role, oper.name }) == battle::SkillUsage::NotUse;
    }
};
} // namespace asst

using namespace asst;
using namespace asst::battle;
using A = RoguelikePreparedPrimaryTestAccess;

static auto plan_at(const roguelike::CombatData& data, int index)
{
    for (const auto& [group, plans] : data.deploy_plan) {
        for (const auto& plan : plans) {
            if (plan.plan_index == index) {
                return plan;
            }
        }
    }
    return roguelike::DeployInfoWithRank {};
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), candidate(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    int checks = 0, failures = 0;
    json::array records, collectors;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        records.emplace_back(json::object { { "label", label }, { "passed", pass } });
        if (!pass) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    auto config = std::make_shared<RoguelikeConfig>();
    check(
        config->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }),
        "real BlackFlow configuration");
    config->set_start_opers({ { "维什戴尔", false } });
    RoguelikeBattleTaskPlugin actor({}, nullptr, "HistoricalGloryZeroInput", config, nullptr);
    check(A::initialize(actor), "real TilePack map");
    check(RoguelikeCopilot.load(candidate), "real private candidate parser");
    const auto stage = RoguelikeCopilot.get_stage_data("光荣远征");
    if (!stage) {
        return 4;
    }
    const auto& data = *stage;
    const auto blocker = plan_at(data, 0), medic = plan_at(data, 1), thinking_plan = plan_at(data, 2),
               medic_fallback = plan_at(data, 3), thinking_fallback = plan_at(data, 4), main = plan_at(data, 5),
               upper = plan_at(data, 6);
    check(data.deploy_plan_only && data.reserve_deploy_cost, "strict authored-only behavior retained");
    check(
        medic.location == Point { 4, 6 } && thinking_plan.location == medic.location &&
            medic.direction == DeployDirection::Up && main.location == Point { 4, 5 } &&
            main.direction == DeployDirection::Up && upper.location == Point { 4, 3 } &&
            upper.direction == DeployDirection::Up && upper.rank > main.rank,
        "lower healer frees the upper approach without spending DP before EW");
    check(
        medic_fallback.location == upper.location && thinking_fallback.location == upper.location &&
            medic_fallback.direction == DeployDirection::Down && thinking_fallback.direction == DeployDirection::Down,
        "original healing tile remains available as a directional fallback");

    DeploymentOper ew { .role = Role::Sniper, .name = "维什戴尔" };
    DeploymentOper mech { .role = Role::Tank, .name = "机械师" };
    DeploymentOper thinking { .role = Role::Medic, .name = "凯尔希·思衡托" };
    DeploymentOper carda { .role = Role::Caster, .name = "卡达" };
    DeploymentOper pure { .role = Role::Medic, .name = "纯烬艾雅法拉" };
    DeploymentOper leizi { .role = Role::Warrior, .name = "司霆惊蛰" };
    DeploymentOper exusiai { .role = Role::Special, .name = "新约能天使" };
    ew.cost = 24;
    mech.cost = 19;
    thinking.cost = 19;
    carda.cost = 18;
    pure.cost = 16;
    leizi.cost = 10;
    A::phase(actor, ew.name, 2);
    A::phase(actor, mech.name, 1);
    A::phase(actor, thinking.name, 2);
    A::phase(actor, carda.name, 1);
    A::phase(actor, pure.name, 1);
    A::phase(actor, leizi.name, 2);
    A::phase(actor, exusiai.name, 1);
    check(A::target(actor, mech, blocker.location) && A::hard(actor, mech, blocker), "E1 Mech real blocker gate");
    check(
        A::target(actor, carda, upper.location) && A::hard(actor, carda, upper),
        "E1 Click covers the upper approach");
    check(A::hard(actor, exusiai, upper), "E1 Exusiai covers the upper approach when still recruited");
    check(
        !A::hard(actor, ew, upper) && !A::hard(actor, leizi, upper),
        "main core and ground DPS do not fill upper slot");
    A::phase(actor, carda.name, 0);
    check(!A::hard(actor, carda, upper), "E0 Click cannot cover both upper approach tiles");
    A::phase(actor, carda.name, 1);
    check(A::target(actor, ew, main.location) && A::hard(actor, ew, main), "E2 EW legal historical job");
    check(
        A::target(actor, thinking, medic.location) && A::hard(actor, thinking, thinking_plan),
        "E2 Thinking base dual-heal at legal4,6Up");
    check(A::hard(actor, pure, medic), "E1 true-medic base dual-heal");
    check(A::hard(actor, pure, medic_fallback), "E1 true-medic base dual-heal from old position");
    check(A::hard(actor, thinking, thinking_fallback), "E2 Thinking can still heal from the original tile");
    check(!A::hard(actor, thinking, medic), "Thinking cannot consume ordinary-medic alternative");
    check(!A::hard(actor, carda, thinking_plan), "caster is not healing replacement");
    check(
        A::automatic_skill_denied(actor, thinking, thinking_plan.plan_index) &&
            A::automatic_skill_denied(actor, thinking, thinking_fallback.plan_index),
        "real skill consumer keeps Thinking in normal healing mode at both positions");
    check(
        thinking_plan.required_selected_skill == 0 && !thinking_plan.allow_auto_skill,
        "base healing not falsely dependent on S2 rank or active impact");
    A::phase(actor, thinking.name, 1);
    check(A::hard(actor, thinking, thinking_plan), "E1 Thinking same base range admission only");
    A::phase(actor, thinking.name, -1);
    check(!A::hard(actor, thinking, thinking_plan), "unknown healer phase rejected");
    A::phase(actor, thinking.name, 2);
    A::phase(actor, ew.name, 1);
    check(A::hard(actor, ew, main), "E1 EW base-range downgrade allowed without S3 claim");
    A::phase(actor, ew.name, -1);
    check(!A::hard(actor, ew, main), "unknown EW phase rejected");
    A::phase(actor, ew.name, 2);
    check(
        A::covers(actor, ew, { 4, 5 }, DeployDirection::Up, { 2, 5 }) &&
            A::covers(actor, ew, { 4, 5 }, DeployDirection::Up, { 3, 2 }),
        "historical base directly covers lower cannon and upper chef");
    check(
        !A::covers(actor, ew, { 4, 5 }, DeployDirection::Up, { 2, 2 }),
        "historical upper cannon direct coverage deficit preserved");
    check(
        A::covers(actor, ew, { 4, 3 }, DeployDirection::Up, { 2, 2 }) &&
            !A::covers(actor, ew, { 4, 3 }, DeployDirection::Up, { 2, 5 }),
        "upper layout has opposite cannon tradeoff");
    check(
        !A::covers(actor, ew, main.location, main.direction, medic.location) &&
            A::covers(actor, ew, main.location, main.direction, upper.location),
        "lower healer is outside the soul domain while upper output may need verified reclaim");
    check(
        !A::covers(actor, ew, { 4, 3 }, DeployDirection::Up, { 4, 5 }),
        "upper-layout healer is outside core soul domain");
    check(!A::target(actor, thinking, { 4, 4 }), "geometrically central forbidden tile cannot host healer");
    check(!A::target(actor, leizi, { 4, 5 }), "ground liberator cannot replace core highland");
    check(!A::target(actor, carda, { 4, 1 }), "upper-cannon side idea4,1 is ground not caster highland");

    const auto capture_rows = [&](const char* label) {
        auto rows = A::rows(actor);
        collectors.emplace_back(json::object { { "case", label }, { "rows", rows } });
        return rows;
    };
    A::reset(actor);
    A::set(actor, data, { ew, thinking, mech, carda, leizi }, 17);
    auto rows = capture_rows("initial17");
    check(!rows.empty() && rows[0].at("name").as_string() == mech.name, "actual collector guard before medic and core");
    check(A::safe_cost_wait(actor), "actual scheduler DP17 waits19 no input");
    A::occupy(actor, { 5, 5 }, mech);
    A::set(actor, data, { ew, thinking, leizi }, 18);
    rows = capture_rows("guard-set-med19-DP18");
    check(
        !rows.empty() && rows[0].at("name").as_string() == thinking.name,
        "actual collector puts held healer19 before core24");
    check(A::safe_cost_wait(actor), "actual scheduler DP18 waits healer19 no input");
    A::occupy(actor, medic.location, thinking);
    check(!A::hard(actor, pure, medic_fallback), "qualified occupied lower healer reserves upper slot for damage");
    A::set(actor, data, { ew, leizi }, 23);
    rows = capture_rows("healer-set-core24-DP23");
    check(!rows.empty() && rows[0].at("name").as_string() == ew.name, "actual collector core after occupied healer");
    check(A::safe_cost_wait(actor), "actual scheduler DP23 waits core24 no input");
    A::set(actor, data, { ew, carda, leizi }, 24);
    rows = capture_rows("assembled-core-before-upper");
    check(
        rows.size() >= 2 && rows[0].at("name").as_string() == ew.name &&
            rows[1].at("plan_index").as_integer() == upper.plan_index,
        "in the actual failure roster Click now gets an upper-route plan after EW");
    A::occupy(actor, main.location, ew);
    A::set(actor, data, { carda, leizi }, 18);
    rows = capture_rows("upper-after-core");
    check(
        rows.size() == 1 && rows[0].at("name").as_string() == carda.name &&
            rows[0].at("plan_index").as_integer() == upper.plan_index,
        "current surviving secondary gets the upper plan once the core is deployed");

    A::reset(actor);
    A::occupy(actor, { 5, 5 }, mech);
    A::set(actor, data, { ew, leizi }, 23);
    rows = capture_rows("no-healer");
    check(!rows.empty() && rows[0].at("name").as_string() == ew.name, "missing healer does not invent a reservation");
    check(A::safe_cost_wait(actor), "no-healer DP23 waits real core24 not phantom medical");
    thinking.cooling = true;
    A::set(actor, data, { ew, thinking, carda, leizi }, 23);
    rows = capture_rows("healer-cooling");
    check(
        std::ranges::none_of(rows, [&](const auto& row) { return row.at("name").as_string() == thinking.name; }),
        "cooling healer not treated as affordable future task");
    thinking.cooling = false;
    DeploymentOper soul { .role = Role::Drone, .name = "魂灵之影" };
    A::occupy(actor, { 4, 3 }, soul);
    A::set(actor, data, { ew, thinking, leizi }, 18);
    rows = capture_rows("late-soul-occupancy");
    check(
        std::ranges::any_of(rows, [&](const auto& row) { return row.at("name").as_string() == thinking.name; }),
        "collector retains occupied row without deployment permission");
    check(A::safe_cost_wait(actor), "existing soul cannot block the separate lower healer DP reservation");
    check(
        std::ranges::any_of(rows, [&](const auto& row) { return row.at("name").as_string() == ew.name; }),
        "occupancy does not fabricate a global no-core gate");

    std::ofstream(output / "results.json") << json::object {
        { "checks", checks },
        { "failures", failures },
        { "assertions", records },
        { "collectors", collectors },
        { "device_inputs", 0 },
        { "full_actor_selection", 0 },
        { "scope", "actual parser TilePack hard gates collector and safe cost waits; no live survival proof" }
    };
    std::cout << "checks=" << checks << " failures=" << failures << " inputs=0\n";
    return failures == 0 ? 0 : 1;
}
