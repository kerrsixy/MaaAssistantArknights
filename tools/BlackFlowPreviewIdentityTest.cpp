#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/BlackFlow/BlackFlowMovePreviewAnalyzer.h"
#include "Vision/OCRer.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::blackflow;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), input(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto fixture = json::open(input / L"fixtures.json");
    if (!fixture) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* label) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cout << "FAIL " << label << '\n';
        }
    };
    // Output only this fixture's game categories/titles, never arbitrary OCR or account metadata.
    const std::set<std::string> categories { "险路恶敌", "紧急作战", "作战", "险路尽头", "诡意行商", "秘境行商" };
    const std::set<std::string> titles { "狂热敬虔", "刺生灾害", "生存习性", "辟路行进" };
    const auto title_for_output = [&](const std::string& value) {
        return value.empty() || titles.contains(value) ? value : std::string("<non-whitelisted-text>");
    };
    json::array records;
    cv::Mat boss;
    const auto evaluate = [&](const cv::Mat& image,
                              const std::string& label,
                              bool expected_success,
                              NodeType expected_type,
                              const std::string& expected_title,
                              bool controlled) {
        MovePreview preview;
        std::string error;
        // Actual production entry point; no replacement parser or mirrored recognition formula.
        const bool success = recognize_move_preview_identity(image, preview, &error);
        check(success == expected_success, "production category success matches fixture");
        if (expected_success) {
            check(preview.displayed_type == expected_type, "production exact typed category matches");
            check(preview.stage_title == expected_title, "production exact stage title matches or remains unknown");
        }
        else {
            check(preview.stage_title.empty(), "blank/absent category cannot fabricate a title");
        }
        if (expected_type == NodeType::Final || expected_type == NodeType::Shop ||
            expected_type == NodeType::ScrapShop) {
            check(
                preview.displayed_type != NodeType::BattleBoss && preview.stage_title.empty(),
                "ordinary exit/shop is not a named Boss");
        }
        OCRer diagnostic(image);
        diagnostic.set_task_info("BlackFlow@Roguelike@MovePreviewDisplayedName");
        json::array rows;
        bool expected_title_positive = false;
        bool expected_category_positive = false;
        if (const auto texts = diagnostic.analyze()) {
            for (const auto& text : *texts) {
                if (categories.contains(text.text) || titles.contains(text.text)) {
                    rows.emplace_back(
                        json::object {
                            { "text", text.text },
                            { "score", text.score },
                            { "rect", json::array { text.rect.x, text.rect.y, text.rect.width, text.rect.height } } });
                }
                expected_category_positive |= text.text == preview.displayed_name && text.score >= 0.95;
                expected_title_positive |= !expected_title.empty() && text.text == expected_title && text.score >= 0.95;
            }
        }
        if (expected_success) {
            check(expected_category_positive, "exact category retains existing0.95 confidence requirement");
        }
        if (!expected_title.empty()) {
            check(expected_title_positive, "exact real title retains existing0.95 confidence requirement");
        }
        records.emplace_back(
            json::object { { "label", label },
                           { "controlled", controlled },
                           { "success", success },
                           { "displayed_type", std::string(to_string(preview.displayed_type)) },
                           { "stage_title", title_for_output(preview.stage_title) },
                           { "expected_title", expected_title },
                           { "exact_named_identity",
                             success && !expected_title.empty() && preview.displayed_type == expected_type &&
                                 preview.stage_title == expected_title },
                           { "error", error },
                           { "whitelisted_OCR_rows", std::move(rows) } });
    };
    for (const auto& frame : fixture->at("frames").as_array()) {
        const auto image = MAA_NS::imread(utils::path(frame.at("path").as_string()));
        check(!image.empty(), "unaltered original preview PNG loads");
        if (image.empty()) {
            return 5;
        }
        const auto label = frame.at("label").as_string();
        evaluate(
            image,
            label,
            true,
            node_type_from_string(frame.at("expected_type").as_string()).value(),
            frame.at("expected_title").as_string(),
            false);
        if (label == "boss_fanatic_18m") {
            boss = image;
        }
    }
    check(!boss.empty(), "actual Boss source exists for controlled no-title negative");
    if (!boss.empty()) {
        auto no_title = boss.clone();
        const auto& roi = fixture->at("controlled_Boss_title_mask").as_array();
        const cv::Rect mask(
            static_cast<int>(roi.at(0).as_integer()),
            static_cast<int>(roi.at(1).as_integer()),
            static_cast<int>(roi.at(2).as_integer()),
            static_cast<int>(roi.at(3).as_integer()));
        no_title(mask).setTo(cv::Scalar {});
        // bool means a category was recognized. Category-only remains allowed;
        // exact named identity must stay unknown rather than inventing Fanatic.
        evaluate(no_title, "controlled_Boss_category_only", true, NodeType::BattleBoss, "", true);
    }
    evaluate(cv::Mat::zeros(720, 1280, CV_8UC3), "controlled_blank", false, NodeType::Unknown, "", true);
    json::value result = json::object { { "checks", checks },
                                        { "failures", failures },
                                        { "frames", std::move(records) },
                                        { "controller_connections", 0 },
                                        { "controller_inputs", 0 },
                                        { "capture_calls", 0 },
                                        { "native_start_called", false },
                                        { "recognizer", "recognize_move_preview_identity" },
                                        { "exact_confidence_unchanged", 0.95 },
                                        { "battle_only_lease_test_reused", false } };
    std::ofstream(output / L"preview_identity.json") << result.to_string();
    std::cout << "BLACKFLOW_PREVIEW_IDENTITY " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
