#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_map>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Vision/Roguelike/RoguelikeSkillSelectionImageAnalyzer.h"

namespace asst::selected_training_test
{
std::vector<PreparationOperatorObservation> read(const cv::Mat& image, PreparationReadMode mode)
{
    RoguelikeSkillSelectionImageAnalyzer names(image);
    if (!names.analyze()) {
        return {};
    }
    const auto move = Task.get("RoguelikeSkillSelectionMove1")->rect_move;
    const auto size = Task.get("BlackFlowPreparationSkillAnchor")->rect_move;
    std::vector<PreparationCardAnchor> cards;
    for (const auto& [name, skills] : names.get_result()) {
        if (!skills.empty()) {
            cards.push_back({ name, skills.front().move({ -move.x, -move.y, size.width, size.height }) });
        }
    }
    return RoguelikePreparationAnalyzer(image).analyze(cards, PreparationPage::Skills, mode);
}

int full_receipts(const json::array& receipts)
{
    return static_cast<int>(std::ranges::count_if(receipts, [](const auto& receipt) {
        return receipt.get("selected_unknown_training_refresh", false);
    }));
}
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::selected_training_test;
    const std::string target = "凯尔希·思衡托";
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), fixture_path(argv[2]), out(argv[3]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto manifest = json::open(fixture_path);
    if (!manifest) {
        return 4;
    }
    std::vector<cv::Mat> frames;
    for (const auto& entry : manifest->at("frames").as_array()) {
        auto frame = MAA_NS::imread(utils::path(entry.at("path").as_string()));
        if (frame.empty()) {
            return 5;
        }
        frames.emplace_back(std::move(frame));
    }
    if (frames.size() != 3) {
        return 6;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        if (!pass) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    RoguelikeStatus baseline;
    baseline.run_id = "controlled_actual_frame_replay";
    const auto initial = read(frames[0], PreparationReadMode::Full);
    check(initial.size() == 4, "initial actual four-member Full evidence");
    commit_preparation_observations(baseline, frames[0], initial, PreparationPage::Skills);
    check(
        baseline.opers.contains(target) && baseline.opers.at(target).preparation.displayed_skill_levels[1] == -1,
        "actual initial Full rank is Unknown with original threshold");
    json::array positives;
    for (std::size_t frame_index = 1; frame_index < frames.size(); ++frame_index) {
        RoguelikeStatus current;
        current = baseline;
        const auto selected = read(frames[frame_index], PreparationReadMode::SelectionOnly);
        commit_preparation_observations(current, frames[frame_index], selected, PreparationPage::Skills);
        std::vector<std::pair<std::string, int>> requested;
        for (const auto& observed : selected) {
            requested.emplace_back(observed.name, observed.selected_skill);
        }
        check(
            requested.size() == 4 && selected_preparation_training_refresh_needed(current, requested),
            "real selected-only transition requests missing-rank refresh");
        check(
            !blackflow::current_roster_preparation_rank(target, current.opers.at(target), 2),
            "old SelectionOnly flow still cannot authorize the S2 rank");
        std::unordered_map<std::string, RoguelikeOper> before = current.opers;
        json::array receipts;
        const auto refreshed = refresh_selected_preparation_training(current, frames[frame_index], requested, receipts);
        check(
            refreshed && full_receipts(receipts) == 1 && receipts.size() == 2,
            "actual producer performs one Full then SelectionOnly commit");
        const auto rank = blackflow::current_roster_preparation_rank(target, current.opers.at(target), 2);
        check(rank && *rank == 10, "strict existing selected-rank consumer now has actual M3 proof");
        const auto& proof = current.opers.at(target).preparation;
        check(
            proof.training_sequence > before.at(target).preparation.training_sequence &&
                proof.selection_sequence > proof.training_sequence,
            "Full training precedes same-frame SelectionOnly sequence");
        check(
            std::ranges::all_of(
                before,
                [&](const auto& entry) {
                    if (entry.first == target) {
                        return true;
                    }
                    const auto& now = current.opers.at(entry.first);
                    return now.elite == entry.second.elite && now.level == entry.second.level &&
                           now.preparation.training_sequence == entry.second.preparation.training_sequence &&
                           now.preparation.displayed_skill_levels == entry.second.preparation.displayed_skill_levels;
                }),
            "other operators training snapshots are not overwritten");
        const auto known_training_sequence = proof.training_sequence;
        check(
            !selected_preparation_training_refresh_needed(current, requested),
            "known selected rank does not request capture");
        const auto known = refresh_selected_preparation_training(current, frames[frame_index], requested, receipts);
        check(
            known && full_receipts(receipts) == 0 && receipts.size() == 1 &&
                current.opers.at(target).preparation.training_sequence == known_training_sequence,
            "direct producer known-rank path has zero Full reads/commits");
        positives.emplace_back(
            json::object {
                { "actual_frame_index", frame_index },
                { "rank", rank ? json::value(*rank) : json::value(nullptr) },
            });
    }
    RoguelikeStatus pending;
    pending = baseline;
    const auto last_selection = read(frames[2], PreparationReadMode::SelectionOnly);
    commit_preparation_observations(pending, frames[2], last_selection, PreparationPage::Skills);
    const std::vector<std::pair<std::string, int>> request { { target, 2 } };
    const auto reject_unchanged = [&](RoguelikeStatus& current, const cv::Mat& frame, const auto& requests) {
        const auto sequence = current.decision_seq;
        json::array receipts;
        const auto result = refresh_selected_preparation_training(current, frame, requests, receipts);
        return !result && receipts.empty() && current.decision_seq == sequence;
    };
    RoguelikeStatus wrong;
    wrong = pending;
    check(reject_unchanged(wrong, frames[0], request), "actual initial S1 frame cannot supplement requested S2");
    wrong = pending;
    check(
        reject_unchanged(wrong, frames[2], std::vector<std::pair<std::string, int>> { { "提丰", 2 } }),
        "absent exact current member is not guessed from a roster/cache");
    wrong = pending;
    check(reject_unchanged(wrong, cv::Mat::zeros(720, 1280, CV_8UC3), request), "blank/wrong page cannot supplement");
    wrong = pending;
    wrong.opers.at(target).elite = 1;
    wrong.opers.at(target).level = 80;
    check(reject_unchanged(wrong, frames[2], request), "actual E2 frame cannot refresh mismatched E1 current phase");
    wrong = pending;
    wrong.opers.at(target).preparation.operator_id = "char_1035_wisdel";
    check(reject_unchanged(wrong, frames[2], request), "wrong identity cannot supplement");
    wrong = pending;
    wrong.opers.at(target).preparation.selection_sequence = 0;
    check(reject_unchanged(wrong, frames[2], request), "stale selection sequence cannot supplement");
    wrong = pending;
    check(
        reject_unchanged(wrong, frames[2], std::vector<std::pair<std::string, int>> { { target, 2 }, { target, 2 } }),
        "duplicate requests reject without partial commits");
    wrong = pending;
    auto unknown = frames[2].clone();
    cv::rectangle(unknown, cv::Rect(270, 260, 34, 35), cv::Scalar::all(0), cv::FILLED);
    json::array unknown_receipts;
    const auto unresolved = refresh_selected_preparation_training(wrong, unknown, request, unknown_receipts);
    check(
        unresolved && full_receipts(unknown_receipts) == 1,
        "controlled erased badge still permits only an honest Full attempt");
    check(
        wrong.opers.at(target).preparation.displayed_skill_levels[1] == -1 &&
            !blackflow::current_roster_preparation_rank(target, wrong.opers.at(target), 2),
        "still-Unknown badge never hard-fills rank or authorizes the duty");
    std::ofstream(out / L"selected_training_refresh.json") << json::object {
        { "checks", checks },
        { "failures", failures },
        { "actual_selected_frame_positives", positives },
        { "product_helper_called", true },
        { "actor_capture_path_executed", false },
        { "controller_inputs", 0 },
        { "capture_calls", 0 },
        { "controlled_negatives", "wrong phase/identity/sequence/duplicate/erased-badge are labelled controls" },
    };
    std::cout << "SELECTED_TRAINING_REFRESH " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
