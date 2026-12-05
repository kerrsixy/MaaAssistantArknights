#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRecruitmentTerminalDuty.h"
#include <algorithm>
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
    const std::filesystem::path repo(argv[1]), output(argv[2]);
    const bool partial = std::wstring(argv[3]) == L"partial";
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    int checks = 0, failures = 0;
    json::array results;
    const auto expect = [&](bool ok, const std::string& label) {
        ++checks;
        failures += !ok;
        results.emplace_back(json::object { { "label", label }, { "passed", ok } });
        if (!ok) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    BlackFlowRecruitmentDutyCatalog catalog;
    const auto resource = repo / "resource";
    expect(
        catalog.load(
            resource / "roguelike/BlackFlow/recruitment_duties.json",
            resource / "roguelike/BlackFlow/operator_training.json",
            resource / "battle_data.json"),
        "current19 source-bound catalog");
    const auto stage = RoguelikeCopilot.get_stage_data("永无安宁");
    const auto geometry = TilePack::calc("永无安宁");
    if (!stage || geometry.normal_tile_info.empty()) {
        return 4;
    }
    const auto make = [&](const std::string& name, int elite, int level, int skill, int rank) {
        RoguelikeOper op;
        op.elite = elite;
        op.level = level;
        auto& prep = op.preparation;
        prep.operator_id = RoguelikeTraining.unique_identity(name);
        prep.training_sequence = 11;
        prep.selection_sequence = 11;
        prep.selected_skill = skill;
        for (int slot = 1; slot <= 3; ++slot) {
            prep.displayed_skill_levels[slot - 1] =
                RoguelikeTraining.skill_availability(name, slot, elite, level) == SkillAvailability::Available ? rank
                                                                                                               : -1;
        }
        return op;
    };
    TerminalDutyContext context { .strategy = "ending1",
                                  .client = "Bilibili",
                                  .uid = "100000001",
                                  .run_id = "controlled-zero-range",
                                  .core = "维什戴尔",
                                  .hope = 12 };
    battle::roguelike::DeployInfoWithRank plan;
    plan.location = { 7, 4 };
    plan.direction = battle::DeployDirection::Right;
    plan.minimum_elite = 1;
    plan.require_persistent_blocking = true;
    plan.minimum_base_block_count = 3;
    const std::vector<std::string> groups { "重装", "奶盾", "地面阻挡" };
    for (const auto& name : std::vector<std::string> { "古米", "蛇屠箱" }) {
        const int elite = name == "古米" ? 2 : 1, level = name == "古米" ? 1 : 60;
        const int skill = name == "古米" ? 1 : 2;
        auto op = make(name, elite, level, skill, 7);
        const auto props = BattleData.find_first_oper(battle::Role::Unknown, name);
        if (!props) {
            return 5;
        }
        const auto original = props->ranges;
        const auto admit = [&](const auto& p, const auto& actor) {
            return admits_current_authored_duty(name, actor, p, groups, *stage, context, catalog, geometry);
        };
        const auto& known = BattleData.get_range(props->role, name, static_cast<std::size_t>(elite));
        expect(
            original.size() > static_cast<std::size_t>(elite) && original[elite] == "0-1" &&
                known == BattleDataConfig::EmptyRange && &known != &BattleDataConfig::EmptyRange,
            name + ": real0-1 equals sentinel payload but has distinct known table identity");
        expect(
            admit(plan, op) == std::optional<bool>(true),
            name + ": three-block ordinary task does not require ranged metadata");
        auto self = plan;
        self.required_attack_tiles = { plan.location };
        expect(admit(self, op) == std::optional<bool>(true), name + ": known0-1 permits own tile melee coverage");
        auto adjacent_target = self;
        adjacent_target.required_attack_tiles = { Point(plan.location.x + 1, plan.location.y) };
        expect(
            admit(adjacent_target, op) == std::optional<bool>(false),
            name + ": known0-1 cannot cover adjacent ranged target");
        props->ranges = {};
        expect(
            admit(plan, op) == std::optional<bool>(true),
            name + ": no-range blocking remains proven when range metadata absent");
        expect(!admit(self, op).has_value(), name + ": required coverage stays unknown with missing rangeId");
        props->ranges = original;
        props->ranges[elite] = "controlled-missing-range-table-id";
        expect(
            &BattleData.get_range(props->role, name, static_cast<std::size_t>(elite)) ==
                    &BattleDataConfig::EmptyRange &&
                !admit(self, op).has_value(),
            name + ": missing table entry not invented as legal own-tile range");
        props->ranges = { "0-1" };
        expect(!admit(self, op).has_value(), name + ": missing exact phase rejects legacyphase0 fallback");
        props->ranges = original;
        auto unknown = op;
        unknown.preparation.displayed_skill_levels[skill - 1] = -1;
        expect(
            !admit(self, unknown).has_value(),
            name + ": unread current skill rank remains unknown without account maximum");
        auto no_direction = plan;
        no_direction.direction = battle::DeployDirection::None;
        expect(!admit(no_direction, op).has_value(), name + ": unknown authored direction still rejected");
    }
    auto e0_gumi = make("古米", 0, 45, 1, 4);
    auto three_block_task = plan;
    three_block_task.minimum_elite = 0;
    expect(
        admits_current_authored_duty("古米", e0_gumi, three_block_task, groups, *stage, context, catalog, geometry) ==
            std::optional<bool>(false),
        "Gumi sourceE0 two-block phase never inherits currentE2 three-block qualification");
    const auto& caster_plans = stage->deploy_plan.at("术师");
    using battle::DeployDirection;
    const auto upper = std::ranges::find_if(caster_plans, [](const auto& slot) {
        return slot.location == Point { 6, 2 } && slot.direction == DeployDirection::Up && slot.minimum_elite == 1;
    });
    const auto upper_skill = std::ranges::find_if(caster_plans, [](const auto& slot) {
        return slot.location == Point { 6, 2 } && slot.direction == DeployDirection::Up && slot.minimum_elite == 2;
    });
    const auto right = std::ranges::find_if(caster_plans, [](const auto& slot) {
        return slot.location == Point { 6, 2 } && slot.direction == DeployDirection::Right;
    });
    expect(
        upper != caster_plans.end() && right != caster_plans.end() && right->rank < upper->rank,
        "existing C-phase coverage keeps priority on the shared high tile");
    if (upper != caster_plans.end() && right != caster_plans.end()) {
        const auto current_click = make("卡达", 1, 60, 2, 7);
        const auto early_click = make("卡达", 0, 45, 1, 4);
        const auto admits_click = [&](const auto& op, const auto& plan) {
            return admits_current_authored_duty("卡达", op, plan, { "术师" }, *stage, context, catalog, geometry);
        };
        expect(
            upper->required_attack_tiles == std::vector<Point> { { 5, 1 }, { 6, 1 }, { 7, 1 } } &&
                admits_click(current_click, *upper) == std::optional<bool>(true),
            "current E1 Click can cover the three upper corridor tiles");
        expect(
            admits_click(early_click, *upper) == std::optional<bool>(false) &&
                admits_click(current_click, *right) == std::optional<bool>(false),
            "E0 cannot claim the upper role and E1 Click cannot claim C-phase coverage");
        expect(
            upper->exclude_starting_core &&
                std::ranges::find(upper->excluded_operator_names, context.core) != upper->excluded_operator_names.end(),
            "upper fallback cannot redirect the starting Wiš’adel");
    }
    expect(
        upper_skill != caster_plans.end() && upper != caster_plans.end() && right != caster_plans.end() &&
            right->rank < upper_skill->rank && upper_skill->rank < upper->rank,
        "right-side coverage stays first and the verified Elite 2 S3 precedes the general upper fallback");
    if (upper_skill != caster_plans.end()) {
        for (const std::string name : { "荒芜拉普兰德", "澄闪" }) {
            const auto admit = [&](const RoguelikeOper& op) {
                return admits_current_authored_duty(
                    name,
                    op,
                    *upper_skill,
                    { "术师" },
                    *stage,
                    context,
                    catalog,
                    geometry);
            };
            expect(
                admit(make(name, 2, 90, 3, 7)) == std::optional<bool>(true),
                name + ": prepared Elite 2 S3 qualifies for the upper corridor");
            expect(
                !admit(make(name, 2, 90, 2, 7)).value_or(false) && !admit(make(name, 1, 80, 2, 7)).value_or(false),
                name + ": a different selected skill or promotion cannot claim the preferred role");
        }
        expect(
            !admits_current_authored_duty(
                 "卡达",
                 make("卡达", 1, 60, 2, 7),
                 *upper_skill,
                 { "术师" },
                 *stage,
                 context,
                 catalog,
                 geometry)
                 .value_or(false),
            "Click does not claim the skill-specific upper priority");
    }
    const auto nearer_c = std::ranges::find_if(caster_plans, [](const auto& slot) {
        return slot.location == Point { 7, 2 } && slot.direction == DeployDirection::Right;
    });
    expect(
        nearer_c != caster_plans.end() && right != caster_plans.end() && upper_skill != caster_plans.end() &&
            right->rank < nearer_c->rank && nearer_c->rank < upper_skill->rank,
        "the nearer C site preserves the established C preference and precedes the upper fallbacks");
    if (nearer_c != caster_plans.end()) {
        expect(
            nearer_c->required_attack_tiles == std::vector<Point> { { 10, 2 }, { 9, 1 }, { 8, 1 } } &&
                admits_current_authored_duty(
                    "卡达",
                    make("卡达", 1, 60, 2, 7),
                    *nearer_c,
                    { "术师" },
                    *stage,
                    context,
                    catalog,
                    geometry) == std::optional<bool>(true),
            "the observed Elite 1 Click can reach the C point and both near-gate tiles");
        expect(
            admits_current_authored_duty(
                "灵知",
                make("灵知", 1, 80, 1, 7),
                *nearer_c,
                { "辅助" },
                *stage,
                context,
                catalog,
                geometry) == std::optional<bool>(false),
            "the shorter support range cannot be mistaken for C coverage");
    }
    if (upper != caster_plans.end()) {
        expect(
            admits_current_authored_duty(
                "灵知",
                make("灵知", 1, 80, 1, 7),
                *upper,
                { "辅助" },
                *stage,
                context,
                catalog,
                geometry) == std::optional<bool>(true),
            "the observed Elite 1 Gnosis can instead cover the upper corridor");
    }

    const auto& guard_plans = stage->deploy_plan.at("近卫");
    const auto left = std::ranges::find_if(guard_plans, [](const auto& slot) {
        return slot.location == Point { 4, 2 } && slot.minimum_elite == 1;
    });
    const auto veteran = std::ranges::find_if(guard_plans, [](const auto& slot) {
        return slot.location == Point { 4, 2 } && slot.minimum_elite == 2;
    });
    expect(
        left != guard_plans.end() && veteran != guard_plans.end() && veteran->rank < left->rank &&
            left->direction == DeployDirection::Left,
        "the confirmed A-side slot gains a lower-priority ground output candidate");
    if (left != guard_plans.end()) {
        const std::vector<std::string> guard_groups { "玛恩纳", "近卫" };
        auto permanent_blocking = *left;
        permanent_blocking.require_persistent_blocking = true;
        permanent_blocking.minimum_base_block_count = 2;
        for (std::string name : { "玛恩纳", "司霆惊蛰" }) {
            const auto current = make(name, 1, 80, 2, 7);
            expect(
                admits_current_authored_duty(name, current, *left, guard_groups, *stage, context, catalog, geometry) ==
                    std::optional<bool>(true),
                name + ": exact Elite 1 geometry reaches the left A point");
            expect(
                admits_current_authored_duty(
                    name,
                    current,
                    permanent_blocking,
                    guard_groups,
                    *stage,
                    context,
                    catalog,
                    geometry) == std::optional<bool>(false),
                name + ": an output body cannot stand in for a permanent blocker");
        }
    }

    const auto& economy_plans = stage->deploy_plan.at("投锋");
    const auto& tank_plans = stage->deploy_plan.at("重装");
    const Point final_approach { 7, 1 };
    const auto flagbearer =
        std::ranges::find(economy_plans, final_approach, &battle::roguelike::DeployInfoWithRank::location);
    const auto gate_blocker =
        std::ranges::find(tank_plans, final_approach, &battle::roguelike::DeployInfoWithRank::location);
    const auto right_blocker =
        std::ranges::find(tank_plans, Point { 9, 2 }, &battle::roguelike::DeployInfoWithRank::location);
    expect(
        flagbearer != economy_plans.end() && gate_blocker != tank_plans.end() && flagbearer->max_deployments == 1 &&
            gate_blocker->max_deployments == 1 && flagbearer->plan_index != gate_blocker->plan_index,
        "the one-time economy opener and the late blocker have independent counts");
    if (gate_blocker != tank_plans.end()) {
        expect(
            right_blocker != tank_plans.end() && right_blocker->rank < gate_blocker->rank &&
                gate_blocker->kill_lower_bound == 70 && gate_blocker->direction == DeployDirection::Right,
            "the late gate blocker preserves the earlier right defense and waits for the later wave");
        const auto admits_near_gate = [&](const std::string& name, const RoguelikeOper& oper) {
            return admits_current_authored_duty(
                name,
                oper,
                *gate_blocker,
                { "重装", "其他地面" },
                *stage,
                context,
                catalog,
                geometry);
        };
        expect(
            admits_near_gate("珊比", make("珊比", 2, 90, 2, 7)) == std::optional<bool>(true),
            "the available E2 Thumpy from the late battle qualifies to hold the gate");
        expect(
            admits_near_gate("响石", make("响石", 1, 70, 2, 7)) == std::optional<bool>(true),
            "verified fallback defenders can cover the gate without a named tank override");
        expect(
            !admits_near_gate("桃金娘", make("桃金娘", 1, 60, 1, 7)).value_or(false) &&
                !admits_near_gate("司霆惊蛰", make("司霆惊蛰", 2, 90, 2, 7)).value_or(false),
            "temporary blocking cannot claim the late gate duty");
    }

    if (partial) {
        const auto cfg_skill = [&](const std::string& name, int elite, int level) {
            const auto& cfg = RoguelikeRecruit.get_oper_info("BlackFlow", name);
            std::array<SkillAvailability, 3> available;
            for (int i = 0; i < 3; ++i) {
                available[i] = RoguelikeTraining.skill_availability(name, i + 1, elite, level);
            }
            return resolve_recruitment_skill_plan(cfg.skill, cfg.alternate_skill, available).selected;
        };
        std::unordered_map<std::string, RoguelikeOper> roster;
        roster["古米"] = make("古米", 2, 1, cfg_skill("古米", 2, 1), 7);
        roster["卡达"] = make("卡达", 1, 60, cfg_skill("卡达", 1, 60), 7);
        roster["维什戴尔"] = make("维什戴尔", 2, 90, cfg_skill("维什戴尔", 2, 90), 10);
        roster["凯尔希·思衡托"] = make("凯尔希·思衡托", 1, 80, cfg_skill("凯尔希·思衡托", 1, 80), 7);
        // Explicit controlled fresh-preparation premise. Only the four phase/
        // levels above come from R15; exact ranks/slots are not claimed observed.
        AccountTrainingEvidence t {
            .operator_id = RoguelikeTraining.unique_identity("提丰"),
            .operator_name = "提丰",
            .elite = 2,
            .level = 90,
            .base_skill_level = 7,
            .mastery_levels = { 3, 3, 3 },
            .availability = { SkillAvailability::Available, SkillAvailability::Available, SkillAvailability::Available }
        };
        const auto training = account_training_to_json(t, context.client, context.uid, "controlled", "test-only");
        const auto profile_json =
            json::object { { "schema", 1 },
                           { "package", "com.hypergryph.arknights.bilibili" },
                           { "account", json::object { { "uid", context.uid } } },
                           { "operators",
                             json::object { { t.operator_name,
                                              json::object { { "id", t.operator_id },
                                                             { "elite", 2 },
                                                             { "level", 90 },
                                                             { "own", true },
                                                             { "skill_training", training } } } } } };
        std::string error;
        const auto account = BlackFlowAccountProfile::parse(profile_json, context.client, context.uid, &error);
        if (!account) {
            return 6;
        }
        context.account = &*account;
        RecruitmentDutyOffer output_offer;
        output_offer.name = t.operator_name;
        output_offer.id = t.operator_id;
        output_offer.elite = 1;
        output_offer.level = 80;
        output_offer.planned_skill = 2;
        output_offer.effective_rank = 7;
        output_offer.skill_availability = SkillAvailability::Available;
        output_offer.operation = "招募";
        output_offer.hope_cost = 4;
        output_offer.feasible = true;
        output_offer.replacement_valid = true;
        output_offer.ordinary_origin = true;
        output_offer.account_training_used = true;
        output_offer.training_binding = "source_conditioned_non_temporary";
        output_offer.temporary_rule_source = catalog.temporary_rule_source();
        output_offer.client = context.client;
        output_offer.uid = context.uid;
        output_offer.run_id = context.run_id;
        auto promotion = output_offer;
        promotion.name = "凯尔希·思衡托";
        promotion.id = RoguelikeTraining.unique_identity(promotion.name);
        promotion.elite = 2;
        promotion.level = 90;
        promotion.effective_rank = -1;
        promotion.operation = "进阶";
        promotion.hope_cost = 2;
        promotion.account_training_used = false;
        promotion.training_binding = "confirmed_current_run_non_temporary";
        const std::vector<TerminalDutyEligible> eligible { { "提丰", 0, 1 }, { promotion.name, 0, 99'999 } };
        const auto choose = [&](const auto& held, const auto& offers, const auto& ctx, const std::string& legacy) {
            return choose_terminal_output_duty(catalog, held, ctx, offers, eligible, legacy, 0);
        };
        const std::vector<RecruitmentDutyOffer> offers { promotion, output_offer };
        const auto selected = choose(roster, offers, context, promotion.name);
        expect(
            selected.selected_offer == 1 && selected.intent.has_value(),
            "controlled fresh B15 four-person prep and affordableTP add output instead of support-only promotion");
        expect(
            selected.intent &&
                terminal_output_refind_matches(*selected.intent, output_offer, catalog, roster, context, &error),
            "controlledB15 actual refind recomputes same duty frontier");
        std::ofstream(output / "controlled_B15_projection.json")
            << json::object { { "reason", selected.reason },
                              { "evidence", selected.evidence },
                              { "current_ranks_are_controlled_not_UI_observed", true },
                              { "hope12_price4_and2_are_controlled_not_B15_UI_quote", true },
                              { "Gumi_Carda_account_training_used", false } };
        auto poor = context;
        poor.hope = 3;
        expect(!choose(roster, offers, poor, promotion.name).selected_offer, "unaffordableTP preserves legacy");
        auto unknown = roster;
        unknown["古米"].preparation.displayed_skill_levels[unknown["古米"].preparation.selected_skill - 1] = -1;
        expect(
            !choose(unknown, offers, context, promotion.name).selected_offer,
            "unknown actualGumi preparation does not borrow account or guessedrank");
        auto opening = context;
        opening.fixed_opening = true;
        expect(!choose(roster, offers, opening, promotion.name).selected_offer, "fixed opening still separate");
        auto no_origin = offers;
        no_origin[1].ordinary_origin = false;
        expect(
            !choose(roster, no_origin, context, promotion.name).selected_offer,
            "unknown candidate source rejects override");
        auto sole = roster;
        sole.erase("古米");
        sole["蛇屠箱"] = make("蛇屠箱", 1, 60, cfg_skill("蛇屠箱", 1, 60), 7);
        auto blocker_promotion = promotion;
        blocker_promotion.name = "蛇屠箱";
        blocker_promotion.id = RoguelikeTraining.unique_identity(blocker_promotion.name);
        blocker_promotion.level = 70;
        blocker_promotion.planned_skill = 2;
        const auto keep_blocker = choose(
            sole,
            std::vector<RecruitmentDutyOffer> { blocker_promotion, output_offer },
            context,
            blocker_promotion.name);
        expect(
            !keep_blocker.selected_offer &&
                keep_blocker.reason == "terminal_legacy_promotes_only_qualified_primary_healer_or_blocker_keep_legacy",
            "validE1Cuora toE2 promotion protects sole blocker survival, without a fake GumiE2 promotion");
        auto medical = roster;
        medical["纯烬艾雅法拉"] = make("纯烬艾雅法拉", 1, 80, cfg_skill("纯烬艾雅法拉", 1, 80), 7);
        auto healer_promotion = promotion;
        healer_promotion.name = "纯烬艾雅法拉";
        healer_promotion.id = RoguelikeTraining.unique_identity(healer_promotion.name);
        healer_promotion.planned_skill = 1;
        const auto keep_healer = choose(
            medical,
            std::vector<RecruitmentDutyOffer> { healer_promotion, output_offer },
            context,
            healer_promotion.name);
        expect(
            !keep_healer.selected_offer &&
                keep_healer.reason == "terminal_legacy_promotes_only_qualified_primary_healer_or_blocker_keep_legacy",
            "source-qualifiedE1 main medic toE2 retains unknownHPS benefit, not reclassifiedThinking support");
    }
    std::ofstream(output / "result.json") << json::object {
        { "checks", checks },        { "failures", failures },           { "cases", results },
        { "partial_test", partial }, { "account_cache_mutated", false }, { "new_UI_observation_claimed", false },
        { "device_inputs", 0 }
    };
    std::cout << "ZERO_RANGE_P1 " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
