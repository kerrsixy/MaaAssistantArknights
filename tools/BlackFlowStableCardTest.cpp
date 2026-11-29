#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Vision/MultiMatcher.h"
#include "Vision/Roguelike/RoguelikeFormationImageAnalyzer.h"
#include "Vision/Roguelike/RoguelikeSkillSelectionImageAnalyzer.h"

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), fixtures(argv[2]), out(argv[3]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto manifest = json::open(fixtures);
    if (!manifest) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        if (!pass) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    const auto stable = Task.get<MatchTaskInfo>("BlackFlowPreparationStableCard");
    const auto skill = Task.get<MatchTaskInfo>("BlackFlowPreparationStableSkillFlag");
    check(
        stable && skill && stable->templ_thresholds.front() == .9 && skill->templ_thresholds.front() == .9,
        "real resource parser keeps .9");
    if (!stable || !skill) {
        return 5;
    }
    check(
        stable->rect_move.move(Task.get("BlackFlowPreparationFormationAnchor")->rect_move) == skill->rect_move,
        "one measured card-to-skill coordinate contract");
    json::array results;
    cv::Mat selected_source;
    cv::Mat skills_source;
    const auto names_equal = [](std::vector<std::string> a, std::vector<std::string> b) {
        std::ranges::sort(a);
        std::ranges::sort(b);
        return a == b;
    };
    const auto evaluate = [&](const cv::Mat& image,
                              const std::string& label,
                              const std::string& kind,
                              const std::vector<std::string>& expected,
                              int selected_count,
                              int away_count) {
        RoguelikeFormationImageAnalyzer formation(image);
        const bool form_ok = formation.analyze("BlackFlow@RoguelikeFormationOcr");
        std::vector<std::string> form_names;
        std::vector<PreparationCardAnchor> form_anchors;
        int selected = 0, away = 0;
        for (const auto& card : formation.get_result()) {
            form_names.push_back(card.name);
            selected += card.selected;
            away += card.expedition_away;
            check(
                Task.get("RoguelikeFormationOper")->roi.include(card.rect),
                "canonical legacy card stays inside original domain");
            if (!card.expedition_away) {
                form_anchors.push_back(
                    { card.name, card.rect.move(Task.get("BlackFlowPreparationFormationAnchor")->rect_move) });
            }
        }
        if (kind == "formation" || kind == "partial" || kind == "none") {
            check(
                names_equal(form_names, expected) && form_ok == !expected.empty(),
                "actual Formation pipeline exact complete names / no extras");
            check(
                selected == selected_count && away == away_count,
                "unchanged selected predicate and away interpretation");
        }
        RoguelikeSkillSelectionImageAnalyzer skills(image);
        const bool skill_ok = skills.analyze("BlackFlowPreparationStableSkillFlag");
        std::vector<std::string> skill_names;
        std::vector<PreparationCardAnchor> skill_anchors;
        const auto move = Task.get("RoguelikeSkillSelectionMove1")->rect_move;
        const auto anchor = Task.get("BlackFlowPreparationSkillAnchor")->rect_move;
        for (const auto& [name, locations] : skills.get_result()) {
            skill_names.push_back(name);
            if (!locations.empty()) {
                skill_anchors.push_back(
                    { name, locations.front().move({ -move.x, -move.y, anchor.width, anchor.height }) });
            }
        }
        MultiMatcher raw(image);
        raw.set_task_info(skill);
        const auto raw_result = raw.analyze();
        const std::size_t raw_count = raw_result ? raw_result->size() : 0;
        if (kind == "skills" || kind == "none" || kind == "skills_partial") {
            check(
                names_equal(skill_names, expected) && skill_ok == !expected.empty(),
                "actual Skills pipeline exact complete names / no Unknown extras");
            if (kind != "skills_partial") {
                check(raw_count == expected.size(), "raw stable flags have no empty-slot or wrong-page extras");
            }
        }
        else {
            check(
                !skill_ok && skill_names.empty(),
                "Skills mode rejects Formation-list/detail and partial wrong pages");
        }
        const auto full = RoguelikePreparationAnalyzer(image).analyze(
            kind == "skills" ? skill_anchors : form_anchors,
            kind == "skills" ? PreparationPage::Skills : PreparationPage::Formation);
        const auto mech = std::ranges::find(full, "机械师", &PreparationOperatorObservation::name);
        if (std::ranges::find(expected, "机械师") != expected.end()) {
            check(
                mech != full.end() && mech->anchor_verified && mech->elite == 2 && mech->level == 90,
                "actual Full Mech stable anchor and training are freshly valid");
            if (kind == "skills") {
                check(mech->selected_skill == 2, "actual Skills Mech selected S2 remains correctly located");
            }
        }
        if (kind == "skills") {
            RoguelikeSkillSelectionImageAnalyzer legacy_actual(image);
            check(
                legacy_actual.analyze() && legacy_actual.get_result().size() == 4,
                "actual historical Skills page already had four members; this is a regression");
            RoguelikeStatus current;
            current.run_id = "controlled_missing_rank_on_actual_skills_frame";
            commit_preparation_observations(current, image, full, PreparationPage::Skills);
            current.opers.at("凯尔希·思衡托").preparation.displayed_skill_levels[1] = -1;
            json::array receipts;
            const auto refreshed =
                refresh_selected_preparation_training(current, image, { { "凯尔希·思衡托", 2 } }, receipts);
            check(refreshed.has_value(), "real refresh producer uses shared stable name path");
            const auto rank =
                blackflow::current_roster_preparation_rank("凯尔希·思衡托", current.opers.at("凯尔希·思衡托"), 2);
            check(rank && *rank == 10, "strict selected rank consumer remains qualified after shared-path refresh");
        }
        results.emplace_back(
            json::object { { "label", label },
                           { "kind", kind },
                           { "formation_names", form_names },
                           { "skills_names", skill_names },
                           { "raw_stable_flag_count", raw_count },
                           { "selected_count", selected },
                           { "away_count", away },
                           { "full_mech_anchor", mech != full.end() && mech->anchor_verified } });
    };
    for (const auto& fixture : manifest->at("frames").as_array()) {
        const auto image = MAA_NS::imread(utils::path(fixture.at("path").as_string()));
        if (image.empty()) {
            return 6;
        }
        std::vector<std::string> expected;
        for (const auto& name : fixture.at("names").as_array()) {
            expected.push_back(name.as_string());
        }
        evaluate(
            image,
            fixture.at("label").as_string(),
            fixture.at("kind").as_string(),
            expected,
            fixture.at("selected_count").as_integer(),
            fixture.at("away_count").as_integer());
        if (fixture.find("legacy_formation_count")) {
            RoguelikeFormationImageAnalyzer legacy_form(image);
            legacy_form.analyze("RoguelikeFormationOcr");
            check(
                legacy_form.get_result().size() == fixture.at("legacy_formation_count").as_integer(),
                "default generic Formation behavior remains unchanged");
            RoguelikeSkillSelectionImageAnalyzer legacy_skill(image);
            legacy_skill.analyze();
            check(
                legacy_skill.get_result().size() == fixture.at("legacy_skills_count").as_integer(),
                "default generic Skills behavior remains unchanged");
        }
        if (fixture.at("label").as_string() == "actual_terminal_four_selected") {
            selected_source = image;
        }
        if (fixture.at("kind").as_string() == "skills") {
            skills_source = image;
        }
    }
    evaluate(cv::Mat::zeros(720, 1280, CV_8UC3), "controlled_blank", "none", {}, 0, 0);
    cv::Mat shifted;
    const cv::Mat affine = (cv::Mat_<double>(2, 3) << 1, 0, -100, 0, 1, 0);
    cv::warpAffine(selected_source, shifted, affine, selected_source.size());
    evaluate(shifted, "controlled_partial_left100", "partial", {}, 0, 0);
    auto partial_skills = skills_source.clone();
    const auto card_block = skills_source(cv::Rect(0, 80, 430, 550)).clone();
    cv::rectangle(partial_skills, cv::Rect(0, 80, 430, 550), cv::Scalar::all(220), cv::FILLED);
    card_block(cv::Rect(100, 0, 330, 550)).copyTo(partial_skills(cv::Rect(0, 80, 330, 550)));
    check(
        RoguelikePreparationAnalyzer::skill_page_visible(partial_skills),
        "controlled partial Skills retains real positive page header");
    evaluate(partial_skills, "controlled_skills_cards_left100_header_retained", "skills_partial", {}, 0, 0);
    RoguelikeSkillSelectionImageAnalyzer reused(skills_source);
    check(
        reused.analyze("BlackFlowPreparationStableSkillFlag") && reused.get_result().size() == 4,
        "reusable analyzer first reads actual four Skills members");
    reused.set_image(cv::Mat::zeros(720, 1280, CV_8UC3));
    check(
        !reused.analyze("BlackFlowPreparationStableSkillFlag") && reused.get_result().empty(),
        "failed second analysis cannot expose stale members");
    auto multidigit = selected_source.clone();
    cv::rectangle(multidigit, cv::Rect(516, 93, 80, 47), cv::Scalar(90, 60, 30), cv::FILLED);
    cv::putText(
        multidigit,
        "10",
        cv::Point(521, 133),
        cv::FONT_HERSHEY_SIMPLEX,
        1.5,
        cv::Scalar::all(255),
        3,
        cv::LINE_AA);
    evaluate(multidigit, "controlled_number10_blue_card", "formation", { "维什戴尔", "机械师", "古米", "卡达" }, 4, 0);
    std::ofstream(out / L"stable_card20.json") << json::object {
        { "checks", checks },
        { "failures", failures },
        { "frames", results },
        { "controller_inputs", 0 },
        { "capture_calls", 0 },
        { "multi_digit_and_partial_are_controlled", true },
        { "other_theme_actual_UI_coverage", false },
        { "scope", "new production analyzers, Full anchor and refresh producer; no UI input or live success" },
    };
    std::cout << "STABLE_CARD20 " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
