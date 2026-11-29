#include "AsstCaller.h"
#include "BlackFlowRecordingController.h"
#include "Controller/ControlScaleProxy.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Utils/Platform.hpp"
#include "Vision/Roguelike/BlackFlow/BlackFlowExpeditionSelector.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <meojson/json.hpp>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), evidence(argv[2]), runtime(argv[3]);
    std::filesystem::create_directories(runtime);
    if (!AsstSetUserDir(MAA_NS::from_u16(runtime.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    const auto manifest = json::open(evidence / "manifest.json");
    if (!manifest || !manifest->contains("cases")) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool result, const char* label) {
        ++checks;
        if (!result) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };
    for (const auto& row : manifest->at("cases").as_array()) {
        const auto image = MAA_NS::imread(evidence / asst::utils::path(row.at("file").as_string()));
        check(!image.empty(), "fixture_loaded");
        if (image.empty()) {
            continue;
        }
        std::vector<std::string> members;
        for (const auto& member : row.at("members").as_array()) {
            members.push_back(member.as_string());
        }
        const auto name = row.at("selected").as_string();
        const auto actual = asst::blackflow::observe_expedition_selector(image, members);
        check(actual.selector_verified && actual.back.has_value(), "selector_can_cancel");
        check(
            name.empty() ? !actual.selected_name && !actual.confirm
                         : actual.selected_name == name && actual.confirm.has_value(),
            "only_exact_current_member_can_confirm");
        check(!actual.departure_verified, "preview_is_not_departure");
        check(actual.portrait_sites.size() == members.size(), "actual_party_grid_size");
        auto recorder = std::make_shared<asst::test::RecordingController>();
        asst::ControlScaleProxy consumer(recorder, asst::ControllerType::Adb, nullptr);
        bool interior = actual.portrait_sites.size() == members.size();
        for (const auto& site : actual.portrait_sites) {
            const bool clicked = consumer.click(site.center_zoom(0.5));
            const auto point = recorder->clicks.back();
            interior = interior && clicked && site.width > 2 && site.height > 2 && point.x > site.x &&
                       point.x < site.x + site.width && point.y > site.y && point.y < site.y + site.height;
        }
        check(interior, "real_scaled_click_consumer_reaches_portrait_interior");
        if (row.get("negative_cases", false)) {
            const auto unknown = asst::blackflow::observe_expedition_selector(image, { "not-a-run-member" });
            check(unknown.selector_verified && unknown.back.has_value(), "unknown_member_can_cancel");
            check(!unknown.selected_name && !unknown.confirm, "unknown_member_cannot_confirm");
            members.push_back(name);
            const auto duplicate = asst::blackflow::observe_expedition_selector(image, members);
            check(!duplicate.selected_name && !duplicate.confirm, "duplicate_identity_cannot_confirm");
        }
    }
    const auto blank = asst::blackflow::observe_expedition_selector(cv::Mat::zeros(720, 1280, CV_8UC3), {});
    check(!blank.selector_verified && !blank.confirm && !blank.departure_verified, "blank_is_not_authority");
    std::ofstream(runtime / "checks.json")
        << json::value(json::object { { "checks", checks }, { "failures", failures }, { "device_inputs", 0 } })
               .format();
    std::cout << "EXPEDITION_FOOTER checks=" << checks << " failures=" << failures << " device_inputs=0\n";
    return failures == 0 ? 0 : 1;
}
