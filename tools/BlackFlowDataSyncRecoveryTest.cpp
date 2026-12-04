#include <algorithm>
#include <filesystem>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/BlackFlow/BlackFlowLifecycleTaskPlugin.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

namespace asst::blackflow
{
class BlackFlowActiveRecovery151TestAccess
{
public:
    static bool adopts_verified_saved_victory(BlackFlowLifecycleTaskPlugin& plugin)
    {
        using Work = BlackFlowLifecycleTaskPlugin::PendingWork;
        plugin.m_saved_resume_only = true;
        auto result = json::value(
            json::object {
                { "subtask", "ProcessTask" },
                { "details",
                  json::object {
                      { "task", "BlackFlow@Roguelike@BeginRecovery_Victory" },
                      { "algorithm", "MatchTemplate" },
                      { "result", json::object { { "rect", json::array { 20, 30, 30, 30 } } } },
                  } },
            });
        const auto completed = AsstMsg::SubTaskCompleted;
        const bool rejected_without_page = !plugin.verify(completed, result);
        result["details"]["required_page"] = "BlackFlow@Roguelike@BattleSuccessPage";
        const bool adopted = plugin.verify(completed, result) && plugin.m_pending == Work::AdoptSavedExploration;
        plugin.m_saved_resume_only = false;
        return rejected_without_page && adopted;
    }

    static bool handles_reward_to_map(BlackFlowLifecycleTaskPlugin& plugin)
    {
        using Work = BlackFlowLifecycleTaskPlugin::PendingWork;
        const auto receipt = [](std::string task, std::string page = {}) {
            return json::object { { "subtask", "ProcessTask" },
                                  { "details", json::object { { "task", task }, { "required_page", page } } } };
        };
        const auto reward =
            receipt("BlackFlow@Roguelike@BeginRecovery_Victory", "BlackFlow@Roguelike@BattleSuccessPage");
        const auto unverified = receipt("BlackFlow@Roguelike@BeginRecovery_Victory");
        const auto map = receipt("BlackFlow@Roguelike@MapPrepare-Ready");
        const auto completed = AsstMsg::SubTaskCompleted;
        if (plugin.verify(completed, reward)) {
            return false;
        }
        plugin.m_active_recovery = true;
        if (plugin.verify(completed, unverified) || !plugin.verify(completed, reward) ||
            plugin.m_pending != Work::RecoveryVictoryPageSeen) {
            return false;
        }
        plugin.m_recovery_victory_page_seen = true;
        if (!plugin.verify(completed, map) || plugin.m_pending != Work::RecoveryMapSeen) {
            return false;
        }
        plugin.m_recovery_map_seen = true;
        return plugin.verify(completed, map) && plugin.m_pending == Work::AlignRecoveryMap;
    }
};
} // namespace asst::blackflow

int wmain(int argc, wchar_t** argv)
{
    if (argc != 5) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path root(argv[1]), dialog(argv[2]), lobby(argv[3]), output(argv[4]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(root.native()).c_str())) {
        return 3;
    }
    const auto matches = [](const std::filesystem::path& path, const std::string& task) {
        const auto image = MAA_NS::imread(path);
        if (image.empty()) {
            return false;
        }
        PipelineAnalyzer analyzer(image);
        analyzer.set_tasks({ task });
        const auto result = analyzer.analyze();
        return result && result->task_ptr->name == task;
    };
    const std::string initial = "BlackFlow@Roguelike@BeginRecovery_DataSync";
    const std::string retry = "BlackFlow@Roguelike@ActiveRunRecoveryDataSyncRetry";
    const std::string recovery = "BlackFlow@Roguelike@ActiveRunRecovery";
    const auto root_task = Task.get(recovery), initial_task = Task.get(initial), retry_task = Task.get(retry);
    if (!root_task || !initial_task || !retry_task || MAA_NS::imread(lobby).empty()) {
        return 4;
    }
    const bool correct_graph =
        std::ranges::find(root_task->next, initial) == root_task->next.end() &&
        std::ranges::find(root_task->next, retry) != root_task->next.end() &&
        std::ranges::find(root_task->next, "BlackFlow@Roguelike@BeginRecovery_Victory") != root_task->next.end() &&
        initial_task->specific_rect == Rect { 636, 488, 9, 8 } &&
        retry_task->specific_rect == initial_task->specific_rect &&
        initial_task->reduce_other_times == TaskList { retry } && retry_task->reduce_other_times.empty() &&
        retry_task->max_times == 1 && retry_task->next == TaskList { recovery } &&
        retry_task->exceeded_next == TaskList { "BlackFlow@Roguelike@ActiveRunRecoveryStop" };
    BlackFlowLifecycleTaskPlugin plugin({}, nullptr, "DataSyncRecoveryProbe", {}, {}, {}, {});
    const bool result = correct_graph && matches(dialog, initial) && matches(dialog, retry) &&
                        !matches(lobby, initial) && !matches(lobby, retry) &&
                        BlackFlowActiveRecovery151TestAccess::handles_reward_to_map(plugin);
    std::cout << "DATA_SYNC_RECOVERY passed=" << result << " device_inputs=0\n";
    return result ? 0 : 1;
}
