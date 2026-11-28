#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), candidate(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    const std::filesystem::path logs(L"D:/dsh/明日方舟/日志/blackflow_release_stability_20261128");
    // The original home image is private and is never copied or rendered.
    // Only the existing terminal/operator and modal-title ROIs are read.
    const auto home = MAA_NS::imread(logs / "b_party_shop_continue_15b/before_start.png");
    const auto daily = MAA_NS::imread(logs / "b_party_shop_continue_15a/after_run.png");
    const auto shop = MAA_NS::imread(logs / "b_party_shop_continue_15b/after_run.png");
    if (home.empty() || daily.empty() || shop.empty()) {
        return 4;
    }
    int checks = 0, failures = 0;
    json::array results;
    const auto check = [&](bool pass, const char* label, const char* scope) {
        ++checks;
        failures += !pass;
        results.emplace_back(json::object { { "test", label }, { "passed", pass }, { "scope", scope } });
    };
    const auto hit = [](const cv::Mat& image, TaskList tasks) {
        PipelineAnalyzer analyzer(image);
        analyzer.set_tasks(std::move(tasks));
        return analyzer.analyze();
    };
    const std::string read = "BlackFlow@Roguelike@AccountRead";
    const std::string legacy_home = "BlackFlow@Roguelike@AccountHome";
    const std::string current_home = "BlackFlow@Roguelike@AccountHomeCurrent";
    const std::string daily_page = "BlackFlow@Roguelike@AccountDailySupplyPage";
    const auto old_read = Task.get(read);
    check(
        old_read->algorithm == AlgorithmType::JustReturn && old_read->required_page.empty() &&
            old_read->excluded_pages.empty(),
        "old Read qualifies for the no-new-frame JustReturn shortcut",
        "production_contract");
    check(hit(daily, { read }).has_value(), "old Read accepts actual Daily modal without a page gate", "actual_frame");
    const bool original_home_on_final_modal = hit(daily, { legacy_home, current_home }).has_value();
    if (!Task.load(candidate / "resource/tasks/Roguelike/BlackFlow.json")) {
        return 5;
    }
    const TaskList veto { daily_page,
                          "BlackFlow@Roguelike@AccountMonthlySignInPage",
                          "BlackFlow@Roguelike@AnnouncementHeader" };
    for (const auto& name : veto) {
        const auto task = Task.get(name);
        check(
            task && task->algorithm != AlgorithmType::JustReturn && task->required_page.empty() &&
                task->excluded_pages.empty() && task->action == ProcessTaskAction::DoNothing,
            "modal guard is a legal pure leaf",
            "structural_contract_only");
    }
    const auto positive_home = Task.get(Task.get(read)->required_page);
    check(
        positive_home && positive_home->required_page.empty() && positive_home->excluded_pages.empty() &&
            positive_home->action == ProcessTaskAction::DoNothing &&
            positive_home->algorithm != AlgorithmType::JustReturn,
        "Read positive home evidence is a legal pure leaf",
        "structural_contract_only");
    for (const auto& name : { legacy_home, current_home, read }) {
        check(
            Task.get(name)->excluded_pages == veto,
            "both Home entrances and Read reject all three known modal pages",
            "structural_contract_only");
    }
    const auto guarded_read = Task.get(read);
    check(
        !guarded_read->required_page.empty() && !guarded_read->excluded_pages.empty(),
        "Read no longer qualifies for the unconditional no-capture shortcut",
        "production_contract");
    const TaskList expected_next { "BlackFlow@Roguelike@AccountDailySupply",
                                   "BlackFlow@Roguelike@AccountMonthlySignInClose",
                                   "BlackFlow@Roguelike@AccountAnnouncementClose",
                                   read };
    for (const auto& name : { legacy_home, current_home }) {
        check(
            Task.get(name)->next == expected_next,
            "Home checks modal handlers before entering Read",
            "structural_contract_only");
    }
    const auto begin = Task.get("BlackFlow@Roguelike@AccountBegin")->next;
    check(
        begin.size() >= 3 && std::equal(expected_next.begin(), expected_next.begin() + 3, begin.begin()),
        "AccountBegin retains modal-handler priority",
        "structural_contract_only");
    check(
        hit(daily, { daily_page }).has_value(),
        "actual Daily modal gets positive read-only page evidence",
        "actual_frame");
    check(!hit(daily, { legacy_home }), "actual Daily modal cannot enter legacy Home", "actual_frame");
    check(!hit(daily, { current_home }), "actual Daily modal cannot enter current Home", "actual_frame");
    check(!hit(daily, { read }), "actual Daily modal cannot start UID reader", "actual_frame");
    const auto daily_next = hit(daily, expected_next);
    check(
        daily_next && daily_next->task_ptr->name == expected_next.front(),
        "actual Daily modal is dispatched to its existing handler before Read",
        "actual_frame");
    const auto clean_home = hit(home, { legacy_home, current_home });
    check(clean_home.has_value(), "actual clean Home still has an accepted entrance", "actual_frame");
    check(hit(home, { read }).has_value(), "actual clean Home passes guarded Read", "actual_frame");
    const auto clean_next = hit(home, expected_next);
    check(
        clean_next && clean_next->task_ptr->name == read,
        "actual clean Home next chain enters Read after modal checks",
        "actual_frame");
    for (const auto& name : veto) {
        check(!hit(home, { name }), "actual clean Home is not rejected as a known modal", "actual_frame");
    }
    check(!hit(shop, { read }), "actual shop cannot start home UID reader", "actual_frame");
    check(!hit(shop, { legacy_home, current_home }), "actual shop cannot enter Home account reading", "actual_frame");
    const cv::Mat blank(720, 1280, CV_8UC3, cv::Scalar::all(0));
    check(!hit(blank, { read }), "unknown blank page cannot start UID reader", "controlled_negative");
    std::ofstream result(output / "results.json");
    result << json::object { { "checks", checks },
                             { "failures", failures },
                             { "original_home_on_later_final_modal", original_home_on_final_modal },
                             { "earlier_home_frame_not_preserved", true },
                             { "monthly_signin_positive_frame_available", false },
                             { "announcement_positive_frame_available", false },
                             { "device_inputs", 0 },
                             { "uid_or_nickname_emitted", false },
                             { "results", std::move(results) } };
    std::cout << "checks " << checks << " failures " << failures << '\n';
    return failures == 0 ? 0 : 1;
}
