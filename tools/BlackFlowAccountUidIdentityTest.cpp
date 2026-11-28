#include "AsstCaller.h"
#include "Config/Roguelike/BlackFlow/BlackFlowAccountProfile.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/ProcessTask.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"
#include "Vision/Oper/AccountUidImageAnalyzer.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

int audit_main(int argc, wchar_t** argv)
{
    using namespace asst;
    if (argc != 5) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), candidate(argv[2]), logs(argv[3]), out(argv[4]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    if (!Task.load(candidate / "resource/tasks/Roguelike/BlackFlow.json")) {
        return 4;
    }
    const auto cachefile = logs / "b_blocker_stash_fresh_16/account_cache_private.json";
    const auto baseline = json::open(cachefile);
    if (!baseline) {
        return 5;
    }
    const auto expected = baseline->get("account", "uid", "");
    int checks = 0, failures = 0;
    json::array tests, frames;
    auto check = [&](bool pass, const char* name) {
        ++checks;
        std::cerr << "CHECKPOINT check=" << checks << " pass=" << pass << std::endl;
        failures += !pass;
        tests.emplace_back(json::object { { "test", name }, { "passed", pass } });
    };
    const std::string sample = "12345678";
    check(parse_account_uid_field("ID: " + sample) == sample, "prefix stripped before strict numeric validation");
    check(parse_account_uid_field("uid：" + sample) == sample, "fullwidth colon accepted after exact prefix");
    check(!parse_account_uid_field("ID1234567890123"), "long field never truncated");
    check(!parse_account_uid_field("name#" + sample), "nickname tag never supplies UID");
    check(!parse_account_uid_field("I2345678"), "letter lookalike never repaired");
    check(!parse_account_uid_field("ID2D345678"), "numeric field D never repaired");
    check(
        !reconcile_account_uid_fields(sample, .999, std::string("12345679"), .999),
        "high confidence independent conflict rejected");
    check(
        !reconcile_account_uid_fields(std::nullopt, 0, sample, .999),
        "confident row alone cannot establish identity");
    check(!reconcile_account_uid_fields(sample, .999, sample, .94), "low confidence row rejected");
    check(
        !reconcile_account_uid_fields(sample, std::numeric_limits<double>::quiet_NaN(), sample, .999),
        "nonfinite confidence rejected");
    check(reconcile_account_uid_fields(sample, .99, sample, .99) == sample, "exact independent agreement accepted");
    auto hit = [](const cv::Mat& image, const std::string& task) {
        PipelineAnalyzer a(image);
        a.set_tasks({ task });
        return a.analyze().has_value();
    };
    std::optional<std::string> lastprofile;
    for (int i = 0; i < 3; ++i) {
        auto suffix = std::to_string(i) + ".png";
        auto home = MAA_NS::imread(logs / ("b_uid_card_fixture_16a/home_card_0" + suffix));
        auto profile = MAA_NS::imread(logs / ("b_uid_profile_fixture_16b/profile_card_0" + suffix));
        if (home.empty() || profile.empty()) {
            return 6;
        }
        std::cerr << "CHECKPOINT home_frame=" << i << std::endl;
        auto h = AccountUidImageAnalyzer(home).home();
        std::cerr << "CHECKPOINT profile_frame=" << i << std::endl;
        auto p = AccountUidImageAnalyzer(profile).self_profile();
        check(!h, "current complex home does not establish uncorroborated UID");
        check(
            hit(home, "BlackFlowAccountIdentity@OpenSelfProfile"),
            "current complex home permits positive exact friend entry OCR");
        check(p.has_value(), "own profile full detector and independent ID row agree");
        check(p && p->uid == expected, "independently observed profile UID exact matches private cache");
        check(!lastprofile || p && p->uid == *lastprofile, "fresh profile frame identities mutually exact");
        if (p) {
            lastprofile = p->uid;
        }
        check(
            hit(profile, "BlackFlowAccountIdentity@SelfProfilePage"),
            "real profile has positive own-page headings and exclusive profile content");
        check(!hit(home, "BlackFlowAccountIdentity@SelfProfilePage"), "home cannot satisfy own-profile page proof");
        check(!hit(profile, "BlackFlow@Roguelike@AccountRead"), "profile is not mistaken for returned home");
        frames.emplace_back(
            json::object { { "fixture", "profile_card_0" + suffix },
                           { "accepted", p.has_value() },
                           { "length", p ? p->uid.size() : 0 },
                           { "full_score", p ? p->full_score : 0 },
                           { "row_score", p ? p->row_score : 0 },
                           { "matches_private_cache", p && p->uid == expected } });
    }
    auto home = MAA_NS::imread(logs / "b_party_shop_continue_15b/before_start.png");
    auto daily = MAA_NS::imread(logs / "b_party_shop_continue_15a/after_run.png");
    auto shop = MAA_NS::imread(logs / "b_party_shop_continue_15b/after_run.png");
    check(hit(home, "BlackFlow@Roguelike@AccountRead"), "actual earlier clean home proves return page");
    check(!hit(daily, "BlackFlow@Roguelike@AccountRead"), "actual daily modal refuses home identity start");
    check(!hit(shop, "BlackFlow@Roguelike@AccountRead"), "actual shop refuses home identity start");
    check(hit(home, "BlackFlowAccountIdentity@OpenSelfProfile"), "actual clean home exact friend-label OCR eligible");
    check(!hit(daily, "BlackFlowAccountIdentity@OpenSelfProfile"), "modal cannot click friend entry");
    check(!hit(shop, "BlackFlowAccountIdentity@OpenSelfProfile"), "shop cannot click friend entry");
    for (const auto& image : { home, daily, shop }) {
        check(
            !AccountUidImageAnalyzer(image).self_profile(),
            "non-profile actual page cannot supply own-profile identity");
    }
    auto open = Task.get("BlackFlowAccountIdentity@OpenSelfProfile");
    check(
        open && open->next == TaskList { "BlackFlowAccountIdentity@SelectSelfProfile" } && open->max_times == 1,
        "one friend entry and positive leaf; no self loop or friend visit");
    ProcessTask nav({}, nullptr, "IdentityFixture");
    const std::string prefix = "BlackFlowAccountScan@Home@QuickSwitch";
    check(
        nav.override_next(prefix + "@ToHome@Open", { prefix + "@ToHome@Entry" }),
        "production expanded home-open override resolves");
    check(
        nav.override_next(
            prefix + "@ToHome@Entry",
            { "BlackFlowAccountScan@Home", "BlackFlowAccountScan@HomeCurrent", prefix + "@Confirm" }),
        "production expanded home-entry override resolves");
    check(
        nav.override_next(prefix + "@Confirm", { "BlackFlowAccountScan@Home", "BlackFlowAccountScan@HomeCurrent" }),
        "production expanded confirm override resolves");
    check(
        nav.get_next_override(prefix + "@Confirm") ==
            std::optional<TaskList> { { "BlackFlowAccountScan@Home", "BlackFlowAccountScan@HomeCurrent" } },
        "bounded confirm override has no self/loading loop");
    auto select = Task.get("BlackFlowAccountIdentity@SelectSelfProfile");
    check(
        select && select->max_times == 1 && select->action == ProcessTaskAction::ClickSelf &&
            select->next == TaskList { "BlackFlowAccountIdentity@SelfProfilePage" },
        "own-profile tab may be selected once then must prove both anchors");
    check(!parse_account_uid_field(sample, true), "own-profile full ID field requires a real ID label");
    for (int i = 0; i < 3; ++i) {
        auto image = MAA_NS::imread(logs / ("b_uid_friends_fixture_16c/friends_card_0" + std::to_string(i) + ".png"));
        check(!image.empty(), "real friends-list counterexample available");
        check(
            !hit(image, "BlackFlowAccountIdentity@SelfProfilePage"),
            "common headings cannot qualify actual friends list as own profile");
        check(
            !AccountUidImageAnalyzer(image).self_profile(),
            "actual friends list cannot supply any own-account identity");
        check(
            hit(image, "BlackFlowAccountIdentity@SelectSelfProfile"),
            "actual friends list has positive exact personal-card tab OCR");
    }
    std::string error;
    check(
        lastprofile &&
            blackflow::BlackFlowAccountProfile::load(cachefile, "Bilibili", *lastprofile, &error).has_value(),
        "actual private cache exact identity reload succeeds");
    check(
        !blackflow::BlackFlowAccountProfile::load(cachefile, "Bilibili", sample, &error),
        "foreign exact identity rejected without rewriting cache");
    check(
        !blackflow::BlackFlowAccountProfile::load(out / "missing.json", "Bilibili", sample, &error),
        "missing cache has no identity proof");
    std::ofstream(out / "results_sanitized.json")
        << json::object { { "checks", checks },
                          { "failures", failures },
                          { "frames", std::move(frames) },
                          { "tests", std::move(tests) },
                          { "device_inputs", 0 },
                          { "sanitized_result_has_account_identifiers", false },
                          { "actual_navigation_executed", false },
                          { "scope", "production recognition and Pipeline; device navigation pending" } };
    std::cout << "checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}

int wmain(int argc, wchar_t** argv)
{
    try {
        return audit_main(argc, argv);
    }
    catch (const std::exception& ex) {
        std::cerr << "PRIVATE_EXCEPTION " << ex.what() << std::endl;
        return 10;
    }
    catch (...) {
        std::cerr << "CHECKPOINT unknown_exception" << std::endl;
        return 11;
    }
}
