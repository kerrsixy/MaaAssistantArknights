#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRecruitmentDuty.h"
#include "Task/Roguelike/BlackFlow/BlackFlowTemporaryRecruitmentOpportunity.h"

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path repo(argv[1]), fixtures(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    BlackFlowRecruitmentDutyCatalog catalog;
    if (!catalog.load(
            repo / L"resource/roguelike/BlackFlow/recruitment_duties.json",
            repo / L"resource/roguelike/BlackFlow/operator_training.json",
            repo / L"resource/battle_data.json")) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* message) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cout << "FAIL " << message << '\n';
        }
    };
    const auto temporary = load_temporary_training_contract();
    check(temporary_skill_rank(temporary, true, 1, true) == 7, "actual resource loader resolves temporary E1 L7");
    check(temporary_skill_rank(temporary, true, 2, true) == 10, "actual resource loader resolves temporary E2 M3");
    check(temporary_e2_progression_supported(temporary), "actual source-bound user promotion contract loads");
    std::unordered_map<std::string, RoguelikeOper> roster;
    const auto input = json::open(fixtures / L"roster09c.json");
    if (!input) {
        return 5;
    }
    for (const auto& [name, row] : input->as_object()) {
        RoguelikeOper oper;
        oper.elite = row.get("elite", -1);
        oper.level = row.get("level", -1);
        roster.emplace(name, oper);
    }
    check(catalog.body("遥", 1, 80)[1].lower == 0, "old normal-medic body semantics preserved");
    check(
        catalog.healing_presence("遥", 1, 80, 2).lower == 1,
        "unlocked conditional sustained healing known without exact rank");
    check(catalog.healing_presence("遥", 1, 80, 3).lower == 0, "E1 locked S3 not borrowed");
    check(catalog.healing_presence("遥", -1, 80, 2).lower == 0, "unknown phase not substituted");
    check(catalog.healing_presence("灵知", 1, 80, 1).lower == 0, "control is not healing");
    const auto devotion = RoguelikeCopilot.get_stage_data("狂热敬虔");
    const battle::roguelike::DeployInfoWithRank* conditional_support = nullptr;
    if (devotion) {
        if (const auto support = devotion->deploy_plan.find("群奶"); support != devotion->deploy_plan.end()) {
            for (const auto& task : support->second) {
                if (task.location == Point(8, 3) && task.required_selected_skill == 2 &&
                    std::ranges::find(task.operator_names, "凯尔希·思衡托") != task.operator_names.end()) {
                    conditional_support = &task;
                }
            }
        }
    }
    check(conditional_support != nullptr, "native copilot parser exposes independent S2 support task");
    if (conditional_support) {
        check(conditional_support->allow_auto_skill, "support task permits configured automatic skill startup");
        for (const std::string name : { "遥", "凯尔希·思衡托" }) {
            for (const int elite : { 1, 2 }) {
                auto range = BattleData.get_range(name, elite);
                for (auto& point : range) {
                    point = Point(-point.y, point.x);
                }
                check(
                    std::ranges::all_of(
                        conditional_support->required_range_tiles,
                        [&](const Point& tile) {
                            return std::ranges::find(range, tile - conditional_support->location) != range.end();
                        }),
                    "actual E1/E2 base range covers three support patients without borrowing a module");
            }
        }
        RoguelikeOper thinking { .elite = 1, .level = 80 };
        thinking.preparation.operator_id = RoguelikeTraining.unique_identity("凯尔希·思衡托");
        thinking.preparation.displayed_skill_levels = { 7, 7, -1 };
        thinking.preparation.selected_skill = 2;
        thinking.preparation.training_sequence = 5;
        thinking.preparation.selection_sequence = 6;
        check(
            current_roster_preparation_rank("凯尔希·思衡托", thinking, 2) == 7,
            "real run10 E1L80 S2L7 preparation facts admit the support selection lease");
        auto wrong = thinking;
        wrong.preparation.selected_skill = 1;
        check(!current_roster_preparation_rank("凯尔希·思衡托", wrong, 2), "wrong selected skill rejects S2 support");
        wrong = thinking;
        wrong.preparation.selection_sequence = 4;
        check(!current_roster_preparation_rank("凯尔希·思衡托", wrong, 2), "stale selection rejects S2 support");
        wrong = thinking;
        wrong.preparation.operator_id = "other_operator";
        check(!current_roster_preparation_rank("凯尔希·思衡托", wrong, 2), "wrong identity rejects S2 support");
        wrong = thinking;
        wrong.preparation.displayed_skill_levels[1] = -1;
        check(!current_roster_preparation_rank("凯尔希·思衡托", wrong, 2), "unknown skill rank is not account-filled");
        wrong = thinking;
        wrong.elite = 0;
        wrong.level = 50;
        check(!current_roster_preparation_rank("凯尔希·思衡托", wrong, 2), "locked E0 skill rejects S2 support");
    }
    const auto camera = RoguelikeCopilot.get_stage_data("取景胜地");
    const battle::roguelike::DeployInfoWithRank* camera_support = nullptr;
    if (camera) {
        if (const auto group = camera->deploy_plan.find("群奶"); group != camera->deploy_plan.end()) {
            for (const auto& plan : group->second) {
                if (plan.location == Point(2, 4) && plan.required_selected_skill == 2 &&
                    std::ranges::find(plan.operator_names, "凯尔希·思衡托") != plan.operator_names.end()) {
                    camera_support = &plan;
                }
            }
        }
    }
    check(camera_support != nullptr, "camera map admits independent current S2 support instead of dropping its healer");
    if (camera_support) {
        check(camera_support->minimum_elite == 1, "camera support cannot borrow locked E0 skill");
        check(camera_support->allow_auto_skill, "camera support permits configured activation");
        for (const std::string name : { "遥", "凯尔希·思衡托" }) {
            for (const int elite : { 1, 2 }) {
                auto range = BattleData.get_range(name, elite);
                for (auto& point : range) {
                    point = Point(point.y, -point.x);
                }
                check(
                    std::ranges::all_of(
                        camera_support->required_range_tiles,
                        [&](const Point& tile) {
                            return std::ranges::find(range, tile - camera_support->location) != range.end();
                        }),
                    "actual camera support E1/E2 range covers both upper outputs and the lower two patients");
            }
        }
    }
    std::vector<RecruitmentDutyOffer> offers;
    std::vector<std::pair<std::string, int>> eligible;
    for (int page = 0; page < 2; ++page) {
        const auto frame = MAA_NS::imread(fixtures / (page == 0 ? L"support_page0.png" : L"support_page1.png"));
        RoguelikeRecruitImageAnalyzer analyzer(frame);
        check(analyzer.analyze(), "actual09c saved page analyzer succeeds");
        RecruitmentDutyContext context { .client = "Official",
                                         .uid = "offline09c",
                                         .run_id = "offline09c",
                                         .observed_at = "actual09c_source_offline_replay",
                                         .page_index = page,
                                         .hope = 8,
                                         .mode = 0 };
        auto observed = observe_recruitment_duties(analyzer, catalog, nullptr, roster, context);
        for (auto& offer : observed) {
            if (offer.name == "遥" || offer.name == "灵知") {
                check(
                    offer.hope_cost == 6 && offer.elite == 1 && offer.level == 80,
                    "actual equal6hope E1L80 cards observed");
                check(
                    offer.effective_rank < 0 && !offer.account_training_used,
                    "no account or guessed exact rank needed for healing presence");
                if (offer.feasible) {
                    eligible.emplace_back(offer.name, offer.page_index);
                }
                offers.push_back(std::move(offer));
            }
        }
    }
    check(offers.size() == 2, "both actual support offers uniquely retained");
    const auto choice = choose_recruitment_duty(offers, eligible, "灵知", 0, false);
    check(
        choice.selected_offer && offers[*choice.selected_offer].name == "遥",
        "actual chooser prioritizes missing healing over module control at equal price");
    if (choice.selected_offer) {
        check(
            recruitment_duty_refind_matches(offers[*choice.selected_offer], offers[*choice.selected_offer]),
            "chosen conditional healing intent uses existing exact refind contract");
    }
    auto covered = roster;
    RoguelikeOper healer;
    healer.elite = 1;
    healer.level = 80;
    covered.emplace("遥", healer);
    auto reevaluated = offers;
    for (auto& offer : reevaluated) {
        evaluate_recruitment_duties(offer, catalog, covered);
    }
    const auto existing = choose_recruitment_duty(reevaluated, eligible, "灵知", 0, false);
    check(!existing.selected_offer, "already covered healing restores other comparisons");
    auto poor = offers;
    for (auto& offer : poor) {
        if (offer.hope_cost && *offer.hope_cost > 5) {
            offer.feasible = false;
        }
    }
    check(
        !choose_recruitment_duty(poor, {}, "灵知", 0, false).selected_offer,
        "insufficient hope never becomes a payable selection");
    check(!choose_recruitment_duty(offers, eligible, "灵知", 0, true).selected_offer, "fixed opening preserved");
    auto unknown = offers;
    for (auto& offer : unknown) {
        if (offer.name == "遥") {
            offer.planned_skill = 3;
            evaluate_recruitment_duties(offer, catalog, roster);
        }
    }
    check(
        !choose_recruitment_duty(unknown, eligible, "灵知", 0, false).selected_offer,
        "unknown or locked healing slot cannot claim function");
    const auto source_offer = std::ranges::find_if(offers, [](const auto& x) { return x.name == "灵知"; });
    if (source_offer != offers.end()) {
        auto origin = *source_offer;
        origin.ordinary_origin = true;
        origin.observed_temporary = false;
        origin.training_binding = "observed_non_temporary";
        RoguelikeOper before;
        before.elite = 1;
        before.level = 80;
        before.preparation.training_sequence = 10;
        RoguelikeOper after;
        after.elite = 2;
        after.level = 90;
        after.preparation.operator_id = origin.id;
        after.preparation.training_sequence = 11;
        RecruitmentOriginLedger ledger;
        check(
            ledger.bind(origin.client, origin.uid, origin.run_id) && ledger.confirm(origin, {}, true, 6),
            "controlled ordinary source confirmed through actual recruitment ledger");
        check(
            ledger.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, after, 11),
            "same source fresh E2 return inherits ordinary identity");
        const auto returned = ledger.find(origin.client, origin.uid, origin.run_id, origin.id, after);
        check(
            returned && returned->ordinary && returned->operation == "expedition_return" && returned->hope_cost == -1 &&
                returned->analysis_id == 0 && !returned->previous_receipt_id.empty(),
            "return does not invent recruitment price or analysis");
        RecruitmentOriginLedger temporary_ledger;
        origin.positive_temporary = true;
        origin.observed_temporary = true;
        origin.ordinary_origin = false;
        check(
            temporary_ledger.bind(origin.client, origin.uid, origin.run_id) &&
                temporary_ledger.confirm(origin, {}, true, 6) &&
                temporary_ledger
                    .confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, after, 11),
            "confirmed temporary source survives return without account origin");
        const auto temp_return = temporary_ledger.find(origin.client, origin.uid, origin.run_id, origin.id, after);
        check(
            temp_return && temp_return->temporary == true && !temp_return->ordinary,
            "temporary is not converted to ordinary");
        RecruitmentOriginLedger absent;
        check(
            !absent.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, after, 11),
            "no old confirmed source rejected");
        auto bad = after;
        bad.preparation.operator_id = "wrong_identity";
        check(
            !temporary_ledger
                 .confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, after, bad, 11),
            "wrong identity and non-promotion rejected");
        RecruitmentOriginLedger fresh;
        fresh.bind(origin.client, origin.uid, origin.run_id);
        fresh.confirm(origin, {}, true, 6);
        bad = after;
        bad.preparation.operator_id = "wrong_identity";
        check(
            !fresh.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, bad, 11),
            "otherwise valid return with only wrong identity rejected");
        check(
            !fresh.confirm_expedition_return(origin.client, origin.uid, "wrong_run", origin.id, before, after, 11),
            "otherwise valid return with wrong run rejected");
        bad = after;
        bad.preparation.training_sequence = before.preparation.training_sequence;
        check(
            !fresh.confirm_expedition_return(
                origin.client,
                origin.uid,
                origin.run_id,
                origin.id,
                before,
                bad,
                before.preparation.training_sequence),
            "otherwise matching stale sequence rejected");
        check(
            !fresh.confirm_expedition_return(origin.client, "wrong_uid", origin.run_id, origin.id, before, after, 11),
            "cross account return rejected");
        check(
            !fresh.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, after, 12),
            "mismatched fresh sequence rejected");
        check(
            !fresh.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, after, 0),
            "zero sequence rejected");
        bad = after;
        bad.elite = 1;
        check(
            !fresh.confirm_expedition_return(origin.client, origin.uid, origin.run_id, origin.id, before, bad, 11),
            "non E2 return rejected");
    }
    auto wrong_source = json::open(repo / L"resource/roguelike/BlackFlow/recruitment_duties.json");
    const auto source_training = json::open(repo / L"resource/roguelike/BlackFlow/operator_training.json");
    const auto source_battle = json::open(repo / L"resource/battle_data.json");
    if (wrong_source && source_training && source_battle) {
        (*wrong_source)["operators"]["char_4202_haruka"]["conditional_healing_presence"][std::size_t(0)]
                       ["source_skill_sha256"] = std::string(64, '0');
        BlackFlowRecruitmentDutyCatalog invalid;
        check(
            !invalid.configure(*wrong_source, *source_training, *source_battle),
            "stale skill-source proof cannot bind a different data cohort");
        (*wrong_source)["operators"]["char_4202_haruka"]["conditional_healing_presence"] = "invalid_type";
        check(
            !invalid.configure(*wrong_source, *source_training, *source_battle),
            "malformed optional proof fails closed without exception");
    }
    json::value report = json::object {
        { "checks", checks },
        { "failures", failures },
        { "source", "actual09c two PNGs to native analyzer to actual choose_recruitment_duty" },
        { "controlled_identity", true },
        { "account_used", false },
        { "gameplay_inputs", 0 },
        { "healing_scope",
          "requires skill activation; S2 permanent only after second activation; not HPS or survival" }
    };
    std::ofstream(output / L"support_healing.json") << report.to_string();
    std::cout << "SUPPORT_HEALING checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
