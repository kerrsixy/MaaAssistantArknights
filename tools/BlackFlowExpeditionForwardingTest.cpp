#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/RoguelikeStageEncounterTaskPlugin.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"
#include "Vision/Roguelike/BlackFlow/BlackFlowExpeditionSelector.h"

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path repo(argv[1]), frame(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    const auto image = MAA_NS::imread(frame);
    if (image.empty()) {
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
    auto config = std::make_shared<RoguelikeConfig>();
    check(config->verify_and_load_params(json::object { { "theme", "BlackFlow" } }), "real configuration");
    RoguelikeStageEncounterTaskPlugin plugin({}, nullptr, "Roguelike", config, nullptr);
    const auto callback = [](const std::string& name) {
        return json::object { { "subtask", "ProcessTask" }, { "details", json::object { { "task", name } } } };
    };
    const auto hit = [&](const TaskList& tasks) {
        PipelineAnalyzer analyzer(image);
        analyzer.set_tasks(tasks);
        return analyzer.analyze();
    };
    const std::string result = "BlackFlow@Roguelike@StageEncounterResult";
    const std::string select = "BlackFlow@Roguelike@ExpeditionSelect";
    const std::string enter = select + "-Enter";

    // Reproduce the live failure: inheritance preserves the alias name and
    // skips the plugin even though the selector itself is recognizable.
    Task.set_task_base(result, select);
    const auto old = hit({ result });
    check(old && old->task_ptr->name == result, "old inheritance preserves result callback name");
    check(
        old && !plugin.verify(AsstMsg::SubTaskStart, callback(old->task_ptr->name)),
        "old alias never reaches member selection plugin");
    check(
        old && old->task_ptr->next == TaskList { "BlackFlow@Roguelike@StageEncounterReward" },
        "old alias jumps directly to reward on actual member page");

    const auto entry = Task.get(enter);
    check(entry && entry->next == TaskList { select }, "dedicated entry forwards to actual selector name");
    if (entry) {
        check(
            entry->algorithm == AlgorithmType::JustReturn && entry->action == ProcessTaskAction::DoNothing,
            "entry has no game input");
        Task.set_task_base(result, enter);
        const auto forwarded = hit({ result });
        check(forwarded && forwarded->task_ptr->name == result, "result alias remains distinct");
        const auto selected = forwarded ? hit(forwarded->task_ptr->next) : PipelineAnalyzer::ResultOpt {};
        check(selected && selected->task_ptr->name == select, "real pipeline reaches named selector");
        check(
            selected && plugin.verify(AsstMsg::SubTaskStart, callback(selected->task_ptr->name)),
            "real selector callback reaches production plugin verify");
        check(!plugin.verify(AsstMsg::SubTaskCompleted, callback(select)), "completion cannot duplicate dispatch");
        check(!plugin.verify(AsstMsg::SubTaskStart, callback(result)), "result cannot dispatch by alias");
    }
    const auto observed =
        blackflow::observe_expedition_selector(image, { "维什戴尔", "机械师", "卡达", "凯尔希·思衡托", "司霆惊蛰" });
    check(observed.selector_verified && observed.back.has_value(), "actual R17 selector is independently recognized");
    check(!observed.selected_name && !observed.confirm, "unselected page never authorizes dispatch");
    check(observed.portrait_sites.size() == 5, "five current members have bounded portrait sites");
    check(!observed.departure_verified, "member page is not a departure receipt");
    std::ofstream(output / "results.json")
        << json::object { { "checks", checks },
                          { "failures", failures },
                          { "device_inputs", 0 },
                          { "scope", "actual-frame pipeline and plugin callback; no live dispatch or clear proof" } };
    std::cout << "checks=" << checks << " failures=" << failures << " inputs=0\n";
    return failures == 0 ? 0 : 1;
}
