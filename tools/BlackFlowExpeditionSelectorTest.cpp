#include "Vision/Roguelike/BlackFlow/BlackFlowExpeditionSelector.h"
#include "AsstCaller.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Utils/Platform.hpp"
#include "Vision/Matcher.h"
#include <filesystem>
#include <iostream>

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
    const std::vector<std::string> members { "卡达", "梅", "灵知", "伊桑", "维什戴尔", "机械师" };
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* label) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };
    const auto read = [&](const char* name) {
        return MAA_NS::imread(evidence / asst::utils::path(name));
    };
    const auto initial = asst::blackflow::observe_expedition_selector(read("root_readonly_2041.png"), members);
    check(initial.selector_verified, "actual_selector");
    check(initial.back.has_value(), "actual_back");
    check(!initial.confirm, "no_confirmation_before_identity");
    check(!initial.selected_name, "no_identity_from_heads");
    check(initial.portrait_sites.size() == 6, "second_row_member");
    for (const auto& name : { "card1", "card3" }) {
        const auto filename = std::string("selector_") + name + "_preview.png";
        const auto selected = asst::blackflow::observe_expedition_selector(read(filename.c_str()), members);
        check(selected.selector_verified, "selected_page");
        check(selected.confirm.has_value(), "enabled_named_confirmation");
        check(selected.selected_name == (std::string(name) == "card1" ? "卡达" : "灵知"), "complete_sentence_identity");
        check(!selected.departure_verified, "preview_is_not_departure");
    }
    const auto wrong = asst::blackflow::observe_expedition_selector(read("selector_card3_preview.png"), { "遥" });
    check(wrong.selector_verified && wrong.back.has_value(), "unknown_member_can_cancel");
    check(!wrong.selected_name && !wrong.confirm, "never_bind_account_only_name");
    const auto departed = asst::blackflow::observe_expedition_selector(read("selector_after_dispatch.png"), members);
    check(departed.departure_verified, "explicit_companion_departure");
    check(!departed.selector_verified && !departed.confirm, "departure_is_not_another_confirmation");
    asst::Matcher close(read("selector_after_dispatch.png"));
    close.set_task_info("BlackFlow@Roguelike@CloseEventAfterEncounter");
    check(close.analyze().has_value(), "existing_reward_chain_closes_departure_receipt");
    const auto party = asst::blackflow::observe_expedition_selector(read("current_party_after_dispatch.png"), members);
    check(
        !party.selector_verified && !party.departure_verified && !party.confirm,
        "formation_is_not_dispatch_authority");
    const auto black = asst::blackflow::observe_expedition_selector(cv::Mat::zeros(720, 1280, CV_8UC3), members);
    check(!black.selector_verified && !black.departure_verified && !black.confirm, "blank_is_not_success");
    std::cout << "EXPEDITION_SELECTOR checks=" << checks << " failures=" << failures
              << " inputs=0 live_dispatch=false\n";
    return failures == 0 ? 0 : 1;
}
