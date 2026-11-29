#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"
#include "Vision/OCRer.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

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
    constexpr auto old = "BlackFlow@Roguelike@StageEncounterOcr";
    constexpr auto title = "BlackFlow@Roguelike@ExpeditionReturnTreeTitle";
    constexpr auto rest = "BlackFlow@Roguelike@ExpeditionReturnRestOption";
    constexpr auto ready = "BlackFlow@Roguelike@ExpeditionReturnEventReady";
    const auto old_roi = Rect(126, 454, 222, 70);
    const auto old_action = Task.get(old)->action;
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* name) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cout << "FAIL " << name << '\n';
        }
    };
    check(
        Task.get(title) != nullptr && Task.get(rest) != nullptr && Task.get(ready) != nullptr,
        "production return tasks are loaded");
    check(
        Task.get(old)->roi == old_roi && Task.get(old)->action == old_action,
        "global encounter title behavior remains unchanged");
    check(Task.get(ready)->action == ProcessTaskAction::DoNothing, "ready gate has no action input");
    check(
        Task.get(title)->action == ProcessTaskAction::DoNothing &&
            Task.get(rest)->action == ProcessTaskAction::DoNothing,
        "both same-frame leaf recognizers have no action input");
    check(Task.get(ready)->required_page == rest, "ready requires explicit Rest leaf");
    check(
        Task.get(ready)->next == TaskList { "BlackFlow@Roguelike@StageEncounterJudgeOption" },
        "ready then original Judge only");
    const auto fixture = json::open(candidate / L"fixtures.json");
    check(fixture.has_value(), "real frame fixture manifest loads");
    if (!fixture) {
        return 4;
    }
    json::array frames;
    const auto evaluate =
        [&](const cv::Mat& image, const std::string& label, bool title_expected, bool ready_expected) {
            const auto read = [&](const char* task) {
                OCRer analyzer(image);
                analyzer.set_task_info(task);
                analyzer.set_required({ std::string_view(task) == rest ? "休息" : "未涉足之树" });
                const auto hits = analyzer.analyze();
                json::array result;
                if (hits) {
                    for (const auto& hit : *hits) {
                        result.emplace_back(
                            json::object {
                                { "text", hit.text },
                                { "score", hit.score },
                                { "rect", json::array { hit.rect.x, hit.rect.y, hit.rect.width, hit.rect.height } } });
                    }
                }
                return result;
            };
            const auto old_hits = read(old), title_hits = read(title), rest_hits = read(rest);
            PipelineAnalyzer pipeline(image);
            pipeline.set_tasks({ ready });
            const bool hit = pipeline.analyze().has_value();
            check(!title_hits.empty() == title_expected, "wide dedicated title has expected exact identity");
            check(hit == ready_expected, "same-frame title plus Rest gate has expected readiness");
            frames.emplace_back(
                json::object { { "label", label },
                               { "old_title", old_hits },
                               { "dedicated_title", title_hits },
                               { "rest_option", rest_hits },
                               { "ready", hit },
                               { "expected_ready", ready_expected } });
        };
    cv::Mat stable;
    for (const auto& frame : fixture->at("frames").as_array()) {
        const auto path = utils::path(frame.at("path").as_string());
        const auto image = MAA_NS::imread(path);
        check(!image.empty(), "real unedited source frame loads");
        if (image.empty()) {
            return 5;
        }
        const auto label = frame.at("label").as_string();
        evaluate(image, label, frame.at("title").as_boolean(), frame.at("ready").as_boolean());
        if (label == "stable_18h") {
            stable = image;
        }
    }
    evaluate(cv::Mat::zeros(720, 1280, CV_8UC3), "controlled_blank", false, false);
    if (!stable.empty()) {
        auto title_only = stable.clone();
        title_only(cv::Rect(800, 450, 480, 150)).setTo(cv::Scalar {});
        evaluate(title_only, "controlled_Rest_removed", true, false);
        auto rest_only = stable.clone();
        rest_only(cv::Rect(0, 450, 550, 85)).setTo(cv::Scalar {});
        evaluate(rest_only, "controlled_title_removed", false, false);
    }
    json::value result = json::object { { "checks", checks },
                                        { "failures", failures },
                                        { "frames", frames },
                                        { "controller_inputs", 0 },
                                        { "capture_calls", 0 },
                                        { "production_CPP_changed", true },
                                        { "actual_return_transaction_qualified", false } };
    std::ofstream(output / L"return_tree.json") << result.to_string();
    std::cout << "EXPEDITION_RETURN_TREE " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
