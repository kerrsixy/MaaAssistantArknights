#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Interface/RoguelikeTask.h"
#include "Task/Roguelike/BlackFlow/BlackFlowResumeRoster.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRoutingTaskPlugin.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSavedShopTaskPlugin.h"
#include "Task/Roguelike/RoguelikeFormationTaskPlugin.h"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Vision/Roguelike/RoguelikeFormationImageAnalyzer.h"

class SavedShopInterfaceProbe final : public asst::RoguelikeTask
{
public:
    using RoguelikeTask::RoguelikeTask;

    std::shared_ptr<asst::ProcessTask> process() const
    {
        return m_subtasks.size() == 1 ? std::dynamic_pointer_cast<asst::ProcessTask>(m_subtasks.front()) : nullptr;
    }
};

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using namespace asst::blackflow;
    if (argc != 5 && argc != 6) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), prepared(argv[2]), candidate(argv[3]), output(argv[4]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str()) ||
        !Task.load(candidate / "resource/tasks/Roguelike/BlackFlow.json")) {
        return 3;
    }
    auto snapshot = json::open(prepared / "resume_roster_private.json");
    const auto cache = json::open(prepared / "account_cache_private.json");
    const auto fields = json::open(candidate / "request_party_fields.json");
    if (!snapshot || !cache || !fields) {
        return 4;
    }
    int checks = 0, failures = 0;
    json::array results;
    const auto check = [&](bool passed, const char* label, const char* source = "controlled_native_consumer") {
        ++checks;
        failures += !passed;
        results.emplace_back(json::object { { "test", label }, { "passed", passed }, { "source", source } });
    };
    json::value params =
        json::object { { "theme", "BlackFlow" },
                       { "blackflow_saved_shop_service_only", true },
                       { "starts_count", 0 },
                       { "scan_account_modules", false },
                       { "blackflow_saved_shop_service_floor", 1 },
                       { "blackflow_resume_roster_file",
                         MAA_NS::from_u16((prepared / "resume_roster_private.json").native()) },
                       { "blackflow_saved_shop_reobserve_party", true },
                       { "blackflow_saved_shop_expected_party", fields->at("blackflow_saved_shop_expected_party") } };
    std::string error;
    const auto request = parse_saved_shop_service_request(params, &error);
    check(request && request->expected_party.size() == 4, "explicit four-member request parses");
    if (!request) {
        return 5;
    }
    BlackFlowSavedShopTaskPlugin
        plugin({}, nullptr, "Roguelike", std::make_shared<RoguelikeConfig>(), nullptr, nullptr, nullptr);
    check(plugin.load_params(params), "actual saved-shop plugin accepts explicit recovery request");
    const auto event = [](const std::string& task) {
        return json::object { { "subtask", "ProcessTask" }, { "details", json::object { { "task", task } } } };
    };
    check(
        plugin.verify(AsstMsg::SubTaskStart, event("BlackFlow@Roguelike@SavedShopPartyObserve")),
        "dedicated observation leaf reaches actual plugin verify");
    check(
        !plugin.verify(AsstMsg::SubTaskCompleted, event("BlackFlow@Roguelike@QuickFormation")),
        "formation-completed callback does not need a second plugin consumer");
    check(
        !plugin.verify(AsstMsg::SubTaskStart, event("BlackFlow@Roguelike@QuickFormation")),
        "formation capacity callback remains independent");
    check(
        !plugin.verify(AsstMsg::SubTaskCompleted, event("BlackFlow@Roguelike@SavedShopPartyObserve")),
        "completed observation callback cannot duplicate proof");
    check(
        Task.get("BlackFlow@Roguelike@SavedShopPartyObserve")->next ==
            std::vector<std::string> { "BlackFlow@Roguelike@FormationConfirm" },
        "dedicated leaf returns only to confirmation");
    check(
        Task.get("BlackFlow@Roguelike@SavedShopFormationBack")->next ==
            std::vector<std::string> { "BlackFlow@Roguelike@SavedShopReady" },
        "shop return cannot enter a battle");
    const auto profile = BlackFlowAccountProfile::parse(*cache, request->client, request->uid, &error);
    check(profile.has_value(), "existing private account cache parses without editing");
    if (!profile) {
        return 6;
    }
    const auto imported = parse_resume_roster(*snapshot, *profile, &error);
    check(imported && imported->size() == 2, "original account-bound subset remains two");
    if (!imported) {
        return 7;
    }
    auto four_snapshot = *snapshot;
    auto& four_entries = four_snapshot["operators"].as_array();
    for (const auto& [name, strength] : request->expected_party) {
        if (!imported->contains(name)) {
            four_entries.emplace_back(
                json::object { { "name", name },
                               { "elite", strength.elite },
                               { "level", strength.level },
                               { "evidence", "controlled-only" } });
        }
    }
    check(!parse_resume_roster(four_snapshot, *profile, &error), "adding missing account entries remains rejected");
    RoguelikeStatus status;
    status.opers = *imported;
    status.decision_seq = 20;
    check(!verify_saved_shop_formation_party(status, *request, 20, &error), "subset cannot enter shop");
    std::vector<PreparationOperatorObservation> observations;
    for (const auto& [name, strength] : request->expected_party) {
        PreparationOperatorObservation value;
        value.name = name;
        value.operator_id = RoguelikeTraining.unique_identity(name);
        value.anchor_verified = true;
        value.training_observed = true;
        value.elite = strength.elite;
        value.level = strength.level;
        observations.push_back(value);
    }
    check(verify_saved_shop_formation_observations(observations, *request), "explicit controlled fields pass");
    auto partial = observations;
    partial.front().elite = -1;
    check(
        !verify_saved_shop_formation_observations(partial, *request),
        "unknown observed elite cannot borrow imported strength");
    partial = observations;
    partial.front().level = -1;
    check(
        !verify_saved_shop_formation_observations(partial, *request),
        "unknown observed level cannot borrow imported strength");
    partial = observations;
    partial.front().anchor_verified = false;
    check(!verify_saved_shop_formation_observations(partial, *request), "unanchored explicit observation rejected");
    partial = observations;
    partial.front().training_observed = false;
    check(!verify_saved_shop_formation_observations(partial, *request), "selection-only observation rejected");
    partial = observations;
    partial.front().operator_id.clear();
    check(!verify_saved_shop_formation_observations(partial, *request), "unknown actual identity rejected");
    partial = observations;
    partial.push_back(partial.front());
    check(!verify_saved_shop_formation_observations(partial, *request), "extra actual observation rejected");
    partial = observations;
    partial.back() = partial.front();
    check(!verify_saved_shop_formation_observations(partial, *request), "duplicate actual observation rejected");
    const cv::Mat controlled_frame(720, 1280, CV_8UC3, cv::Scalar::all(0));
    const auto commit =
        commit_preparation_observations(status, controlled_frame, observations, PreparationPage::Formation);
    const auto committed = commit.find<json::array>("operators");
    check(status.run_id.empty(), "current-training merge does not require or invent run identity");
    check(
        committed && committed->size() == 4 &&
            std::ranges::all_of(*committed, [](const auto& record) { return record.get("applied", false); }),
        "all four actual commit consumers apply controlled anchored training");
    check(status.opers.size() == 4, "fresh training inserts the two absent party members");
    check(
        verify_saved_shop_formation_party(status, *request, 20, &error),
        "complete fresh formation passes Ready gate");
    check(
        std::ranges::all_of(
            status.opers,
            [](const auto& value) { return value.second.preparation.selection_sequence == 0; }),
        "formation recovery grants no selected-skill lease");
    const auto good = status.opers;
    status.opers.erase("古米");
    check(!verify_saved_shop_formation_party(status, *request, 20), "missing member rejected");
    status.opers = good;
    status.opers.emplace("额外未知成员", RoguelikeOper {});
    check(!verify_saved_shop_formation_party(status, *request, 20), "extra member rejected");
    status.opers = good;
    status.opers.at("卡达").preparation.training_sequence = 20;
    check(!verify_saved_shop_formation_party(status, *request, 20), "stale member rejected");
    status.opers = good;
    status.opers.at("卡达").preparation.training_sequence = 22;
    check(!verify_saved_shop_formation_party(status, *request, 20), "future fabricated sequence rejected");
    status.opers = good;
    status.opers.at("古米").elite = 1;
    check(!verify_saved_shop_formation_party(status, *request, 20), "wrong current promotion rejected");
    status.opers = good;
    status.opers.at("古米").level = 60;
    check(!verify_saved_shop_formation_party(status, *request, 20), "wrong current level rejected");
    status.opers = good;
    status.opers.at("卡达").preparation.operator_id.clear();
    check(!verify_saved_shop_formation_party(status, *request, 20), "unresolved identity rejected");
    status.opers = good;
    status.opers.at("卡达").preparation.selection_sequence = 21;
    check(
        !verify_saved_shop_formation_party(status, *request, 20),
        "skill-page receipt cannot replace Formation evidence");
    status.opers = good;
    check(!verify_saved_shop_formation_party(status, *request, -1), "no Account baseline rejected");
    check(
        !verify_saved_shop_formation_party(status, *request, 21),
        "duplicate or new Account epoch invalidates old training");
    RoguelikeStatus unapplied;
    unapplied.opers = *imported;
    unapplied.decision_seq = 20;
    auto weak = observations;
    for (auto& observed : weak) {
        observed.training_observed = false;
    }
    commit_preparation_observations(unapplied, controlled_frame, weak, PreparationPage::Formation);
    check(!verify_saved_shop_formation_party(unapplied, *request, 20), "unapplied name-only observations rejected");
    RoguelikeStatus unanchored;
    unanchored.opers = *imported;
    unanchored.decision_seq = 20;
    weak = observations;
    for (auto& observed : weak) {
        observed.anchor_verified = false;
    }
    commit_preparation_observations(unanchored, controlled_frame, weak, PreparationPage::Formation);
    check(
        !verify_saved_shop_formation_party(unanchored, *request, 20),
        "unanchored missing members cannot be inserted");
    auto invalid = params;
    invalid["blackflow_saved_shop_expected_party"] = json::array {};
    check(!parse_saved_shop_service_request(invalid), "empty expected party rejected");
    invalid = params;
    invalid["blackflow_saved_shop_expected_party"] = "four";
    check(!parse_saved_shop_service_request(invalid), "wrong expected party type rejected");
    invalid = params;
    auto duplicate = fields->at("blackflow_saved_shop_expected_party").as_array();
    duplicate.push_back(duplicate[std::size_t { 0 }]);
    invalid["blackflow_saved_shop_expected_party"] = duplicate;
    check(!parse_saved_shop_service_request(invalid), "duplicate expected member rejected");
    invalid = params;
    invalid["blackflow_saved_shop_reobserve_party"] = false;
    check(!parse_saved_shop_service_request(invalid), "expected party without recovery intent rejected");
    invalid = params;
    invalid["starts_count"] = 1;
    check(!parse_saved_shop_service_request(invalid), "fresh exploration request rejected");
    auto legacy_without_party = json::value(
        json::object {
            { "theme", "BlackFlow" },
            { "blackflow_saved_shop_service_only", true },
            { "starts_count", 0 },
            { "scan_account_modules", false },
            { "blackflow_saved_shop_service_floor", 1 },
            { "blackflow_resume_roster_file", MAA_NS::from_u16((prepared / "resume_roster_private.json").native()) } });
    check(
        !parse_saved_shop_service_request(legacy_without_party),
        "legacy verify cannot shop from an incomplete imported subset");
    legacy_without_party["blackflow_saved_shop_service_only"] = false;
    legacy_without_party["blackflow_saved_shop_mode"] = "verify";
    check(
        !parse_saved_shop_service_request(legacy_without_party),
        "explicit verify cannot shop without full fresh party recovery");
    auto continuation_params = params;
    continuation_params["blackflow_saved_shop_service_only"] = false;
    continuation_params["blackflow_saved_shop_mode"] = "continue";
    auto continuation = parse_saved_shop_service_request(continuation_params);
    check(continuation && continuation->continue_exploration, "explicit same-task continuation mode parses");
    invalid = continuation_params;
    invalid["blackflow_saved_shop_service_only"] = true;
    check(!parse_saved_shop_service_request(invalid), "only plus continue conflict rejected");
    invalid = continuation_params;
    invalid["blackflow_saved_shop_reobserve_party"] = false;
    check(!parse_saved_shop_service_request(invalid), "continuation without complete-party observation rejected");
    invalid = params;
    invalid["blackflow_saved_shop_service_only"] = false;
    invalid["blackflow_saved_shop_mode"] = "";
    check(!parse_saved_shop_service_request(invalid), "empty mode does not activate saved shop");
    invalid["blackflow_saved_shop_mode"] = "verify";
    const auto explicit_verify = parse_saved_shop_service_request(invalid);
    check(explicit_verify && !explicit_verify->continue_exploration, "explicit verify mode stops at MapAck");
    invalid["blackflow_saved_shop_mode"] = "other";
    check(!parse_saved_shop_service_request(invalid), "unknown mode rejected");
    ProcessTask scoped({}, nullptr, "Roguelike");
    check(
        !scoped.get_next_override("unknown-getter-only-name"),
        "getter unknown local key is absent without Task lookup");
    const std::string none_id = "BlackFlow@Roguelike@QuickFormation";
    const std::string empty_id = "BlackFlow@Roguelike@FormationConfirm";
    const std::string nonempty_id = "BlackFlow@Roguelike@SavedShopMapAck";
    const std::string unrelated_id = "BlackFlow@Roguelike@RewardAllClaimed";
    scoped.override_next(empty_id, {});
    scoped.override_next(nonempty_id, { "BlackFlow@Roguelike@SavedShopReady" });
    scoped.override_next(unrelated_id, { "BlackFlow@Roguelike@Stages" });
    check(!scoped.get_next_override(none_id), "getter distinguishes no override");
    check(
        scoped.get_next_override(empty_id) && scoped.get_next_override(empty_id)->empty(),
        "getter distinguishes explicit empty next");
    check(
        scoped.get_next_override(nonempty_id) == std::optional<TaskList> { { "BlackFlow@Roguelike@SavedShopReady" } },
        "getter returns nonempty next by value");
    auto copied = scoped.get_next_override(nonempty_id);
    copied->clear();
    check(!scoped.get_next_override(nonempty_id)->empty(), "getter value mutation cannot change local map");
    std::vector<std::pair<std::string, std::optional<TaskList>>> old_next;
    for (const auto& name : { none_id, empty_id, nonempty_id }) {
        old_next.emplace_back(name, scoped.get_next_override(name));
        scoped.override_next(name, { "BlackFlow@Roguelike@SavedShopContinueMap" });
    }
    plugin.set_service_scope(old_next, {});
    check(plugin.restore_service_scope(scoped), "actual service restores owned IDs");
    check(!scoped.get_next_override(none_id), "restoration removes only formerly absent override");
    check(
        scoped.get_next_override(empty_id) && scoped.get_next_override(empty_id)->empty(),
        "restoration preserves empty next");
    check(
        scoped.get_next_override(nonempty_id) == std::optional<TaskList> { { "BlackFlow@Roguelike@SavedShopReady" } },
        "restoration preserves old nonempty next");
    check(
        scoped.get_next_override(unrelated_id) == std::optional<TaskList> { { "BlackFlow@Roguelike@Stages" } },
        "restoration leaves unrelated override untouched");
    check(plugin.restore_service_scope(scoped), "duplicate restoration is harmless");
    SavedShopInterfaceProbe interface_probe({}, nullptr);
    const auto process = interface_probe.process();
    check(process != nullptr, "actual interface owns one ProcessTask");
    if (process) {
        process->override_next("BlackFlow@Roguelike@QuickFormation", {});
        process->override_next(unrelated_id, { "BlackFlow@Roguelike@Stages" });
        check(interface_probe.set_params(continuation_params), "actual interface loads same-task continue");
        check(
            process->get_next_override("BlackFlow@Roguelike@SavedShopMapAck") ==
                std::optional<TaskList> { { "BlackFlow@Roguelike@SavedShopContinueMap" } },
            "actual continue graph reaches the handoff leaf");
        const auto formation = process->find_plugin<RoguelikeFormationTaskPlugin>();
        const auto routing = process->find_plugin<BlackFlowRoutingTaskPlugin>();
        check(formation && formation->get_enable(), "actual pre-shop formation plugin enabled");
        check(routing && !routing->get_enable(), "routing stays disabled before shop MapAck");
        check(interface_probe.set_params(continuation_params), "repeated continue set_params succeeds");
        auto failed_reconfiguration = continuation_params;
        failed_reconfiguration["blackflow_saved_shop_expected_party"] = json::array {};
        check(
            !interface_probe.set_params(failed_reconfiguration),
            "actual invalid reconfiguration is rejected before execution");
        check(routing && routing->get_enable(), "failed reconfiguration restores original normal plugin enable");
        check(
            !process->get_next_override("BlackFlow@Roguelike@SavedShopMapAck"),
            "failed reconfiguration leaves no stale service MapAck override");
        check(
            process->get_next_override(unrelated_id) == std::optional<TaskList> { { "BlackFlow@Roguelike@Stages" } },
            "failed reconfiguration preserves unrelated caller override");
        check(
            interface_probe.set_params(continuation_params),
            "valid same-task setup can follow a rejected reconfiguration");
        const auto service = process->find_plugin<BlackFlowSavedShopTaskPlugin>();
        check(service && service->restore_service_scope(*process), "second setup retains original override snapshot");
        check(
            process->get_next_override("BlackFlow@Roguelike@QuickFormation") &&
                process->get_next_override("BlackFlow@Roguelike@QuickFormation")->empty(),
            "repeated setup restores original empty override, not the earlier service next");
        check(
            process->get_next_override(unrelated_id) == std::optional<TaskList> { { "BlackFlow@Roguelike@Stages" } },
            "repeated setup preserves unrelated caller override");
        auto ordinary = json::value(json::object { { "theme", "BlackFlow" }, { "mode", 0 }, { "starts_count", 1 } });
        check(interface_probe.set_params(ordinary), "ordinary mode still loads after scoped service reconfiguration");
        check(
            !process->get_next_override("BlackFlow@Roguelike@SavedShopMapAck"),
            "ordinary mode has no stale MapAck continuation");
        check(
            !process->get_next_override("BlackFlow@Roguelike@Begin"),
            "ordinary mode has no stale saved-run Begin override");
    }
    check(
        Task.get("BlackFlow@Roguelike@SavedShopContinueMap")->next == TaskList { "BlackFlow@Roguelike@ResumeSavedMap" },
        "handoff uses real saved-map lifecycle gate");
    if (argc == 6) {
        const std::filesystem::path image_path(argv[5]);
        const auto image = MAA_NS::imread(image_path);
        RoguelikeFormationImageAnalyzer ordinary_names(image);
        const bool ordinary_named = ordinary_names.analyze();
        check(
            ordinary_named && std::ranges::none_of(
                                  ordinary_names.get_result(),
                                  [](const auto& value) { return value.name == "凯尔希·思衡托"; }),
            "original actual narrow name band remains a negative full-identity example",
            "actual_frame_native_reader");
        check(Task.get("RoguelikeFormationOcr")->roi.width == 100, "ordinary name task stays unchanged at 100 pixels");
        RoguelikeFormationImageAnalyzer names(image);
        const bool named = names.analyze("BlackFlow@RoguelikeFormationOcr");
        check(named, "actual quick-formation names recognized", "actual_frame_native_reader");
        for (const auto& expected_name : { "维什戴尔", "古米", "卡达", "凯尔希·思衡托" }) {
            check(
                named && std::ranges::count_if(
                             names.get_result(),
                             [&](const auto& value) { return value.name == expected_name; }) == 1,
                "actual exact short-or-long name appears once, without adjacent card text",
                "actual_frame_native_reader");
        }
        std::vector<PreparationCardAnchor> cards;
        if (named) {
            const auto move = Task.get("BlackFlowPreparationFormationAnchor")->rect_move;
            for (const auto& oper : names.get_result()) {
                cards.push_back({ oper.name, oper.rect.move(move) });
            }
        }
        RoguelikePreparationAnalyzer analyzer(image);
        const auto observed = analyzer.analyze(cards, PreparationPage::Formation);
        check(
            verify_saved_shop_formation_observations(observed, *request, &error),
            "actual quick-formation explicit all-four fields",
            "actual_frame_native_reader");
        RoguelikeStatus actual;
        actual.opers = *imported;
        actual.decision_seq = 20;
        const auto receipt = commit_preparation_observations(actual, image, observed, PreparationPage::Formation);
        check(
            verify_saved_shop_formation_party(actual, *request, 20, &error),
            "actual quick-formation all-four training passes gate",
            "actual_frame_native_consumer");
        std::ofstream frame_receipt(output / "actual_frame_training.json");
        frame_receipt << receipt;
    }
    std::ofstream file(output / "results.json");
    file << json::object { { "checks", checks },
                           { "failures", failures },
                           { "device_inputs", 0 },
                           { "source_account_cache_modified", false },
                           { "results", std::move(results) } };
    std::cout << "checks " << checks << " failures " << failures << '\n';
    return failures == 0 ? 0 : 1;
}
