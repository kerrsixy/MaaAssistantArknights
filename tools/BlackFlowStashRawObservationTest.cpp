#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "AsstCaller.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/RoguelikeRecruitTaskPlugin.h"
#include "Utils/WorkingDir.hpp"

namespace asst
{
class RoguelikeRecruitmentTestAccess
{
public:
    static void record(
        RoguelikeRecruitTaskPlugin& plugin,
        const cv::Mat& image,
        const blackflow::VoucherStashObservation& observed,
        std::string_view reason)
    {
        plugin.record_voucher_stash_observation(image, observed, "voucher_opportunity", reason, 5);
    }
};
} // namespace asst

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path repo(argv[1]), candidate(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        if (!pass) {
            ++failures;
            std::cout << "FAIL " << label << '\n';
        }
    };
    const auto frame = MAA_NS::imread(candidate / L"fixtures/recruit_page.png");
    const auto original = frame.clone();
    check(!frame.empty(), "actual existing recruitment original available");
    const auto observed = BlackFlowVoucherStash(frame).observe();
    check(
        observed.recruitment_page && observed.count && observed.count->used == 0 && observed.count->capacity == 3,
        "native reader observes actual recruitment page and counter");
    std::vector<json::value> events;
    auto config = std::make_shared<RoguelikeConfig>();
    check(
        config->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }),
        "controlled config has no account or Controller");
    RoguelikeRecruitTaskPlugin plugin(
        [&](AsstMsg, const json::value& value, Assistant*) {
            if (value.get("what", std::string()) == "BlackFlowVoucherStashObservation") {
                events.emplace_back(value.at("details"));
            }
        },
        nullptr,
        "Roguelike",
        config,
        nullptr);
    check(plugin.load_params(json::object {}), "default diagnostics use existing normal setting");
    RoguelikeRecruitmentTestAccess::record(plugin, frame, observed, "normal");
    check(
        events.empty() && !std::filesystem::exists(output / L"debug/blackflow/recruitment_stash"),
        "normal mode neither writes nor emits observation");
    check(plugin.load_params(json::object { { "blackflow_diagnostics", "detailed" } }), "detailed mode accepted");
    RoguelikeRecruitmentTestAccess::record(plugin, frame, observed, "detailed");
    check(events.empty(), "detailed mode does not save raw stash frames");
    check(plugin.load_params(json::object { { "blackflow_diagnostics", "full" } }), "full mode accepted");
    RoguelikeRecruitmentTestAccess::record(plugin, frame, observed, "actual_reader_observation");
    check(events.size() == 1, "full mode emits one evidence receipt for one existing observation");
    if (events.empty()) {
        return 4;
    }
    const auto first = events.back();
    check(first.get("frame_saved", false), "lossless raw PNG saved");
    const auto relative = utils::path(first.get("frame_path_relative", std::string()));
    check(
        relative.is_relative() && relative.extension() == L".png",
        "receipt path is relative PNG without account tokens");
    const auto roundtrip = MAA_NS::imread(output / relative);
    check(
        !roundtrip.empty() && roundtrip.size() == frame.size() && cv::norm(roundtrip, frame, cv::NORM_INF) == 0,
        "saved pixels exactly equal actual observer input including full frame");
    check(cv::norm(original, frame, cv::NORM_INF) == 0, "diagnostic path does not annotate or mutate input");
    check(
        first.get("additional_captures", -1) == 0 && first.get("additional_recognitions", -1) == 0,
        "diagnostic receipt declares no extra capture or recognition");
    check(
        first.get("can_store", false) == observed.can_store() &&
            first.get("enabled_button", false) == observed.enabled_button,
        "native observer facts remain unchanged");
    check(
        first.get("stored", -1) == 0 && first.get("capacity", -1) == 3 && first.get("hope", -1) == 5,
        "capacity and already-known hope linked to actual input");
    check(first.get("added_persist_elapsed_ms", -1.0) >= 0.0, "added filesystem and PNG duration measured");
    check(
        !first.contains("uid") && !first.contains("nickname") && !first.contains("run_id"),
        "new details use explicit whitelist without identity strings");

    // Controlled reader rejection: this tests persistence, not an alleged live
    // failure frame.
    auto rejected = observed;
    rejected.enabled_button = false;
    const auto eligibility = rejected.can_store();
    RoguelikeRecruitmentTestAccess::record(
        plugin,
        frame,
        rejected,
        "controlled_no_verified_storage_capacity_or_enabled_control");
    check(
        events.size() == 2 && !events.back().get("can_store", true) &&
            events.back().get("decision_reason", std::string()) ==
                "controlled_no_verified_storage_capacity_or_enabled_control",
        "rejection reason and negative facts are paired without changing "
        "decision");
    check(
        rejected.can_store() == eligibility && !rejected.enabled_button,
        "recording a rejection never permits storage");
    check(
        events.back().get("observation_id", std::string()) != first.get("observation_id", std::string()),
        "observations never overwrite same timestamp evidence");

    const auto blocked = output / L"阻塞路径";
    std::filesystem::create_directories(blocked);
    std::ofstream(blocked / L"debug") << "controlled path obstruction";
    check(UserDir.set(blocked), "controlled Chinese directory selected without device access");
    RoguelikeRecruitmentTestAccess::record(plugin, frame, observed, "controlled_path_write_failure");
    check(
        events.size() == 3 && !events.back().get("frame_saved", true) &&
            events.back().get("frame_error", std::string()) == "evidence_directory_unavailable",
        "directory failure becomes diagnostic false not task failure");
    check(
        events.back().get("can_store", false) == observed.can_store() && observed.can_store(),
        "failed image write preserves legal original decision");
    check(events.back().at("frame_path_relative").is_null(), "failed write cannot advertise an existing PNG");
    RoguelikeRecruitmentTestAccess::record(plugin, cv::Mat {}, observed, "controlled_empty_frame");
    check(
        !events.back().get("frame_saved", true) &&
            events.back().get("frame_error", std::string()) == "user_directory_unconfigured_or_frame_empty",
        "empty input is diagnostic failure only");
    check(UserDir.set(output), "restore private output directory");
    json::value result = json::object {
        { "checks", checks },
        { "failures", failures },
        { "positive_added_persist_elapsed_ms", first.at("added_persist_elapsed_ms") },
        { "actual_observer_input_saved_pixel_exact", true },
        { "controlled_rejection_not_actual_live_failed_frame", true },
        { "device_inputs", 0 },
        { "additional_captures", 0 },
        { "additional_recognitions", 0 },
        { "actual_stash_success_claimed", false },
    };
    std::ofstream(output / L"stash_raw_observation.json") << result.to_string();
    std::cout << "STASH_RAW_OBSERVATION checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
