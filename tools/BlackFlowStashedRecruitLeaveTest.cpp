#include <algorithm>
#include <filesystem>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

int wmain(int argc, wchar_t** argv)
{
    if (argc != 5) {
        return 2;
    }
    using namespace asst;
    const std::filesystem::path root(argv[1]), service_frame(argv[2]), reward_frame(argv[3]), out(argv[4]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(root.native()).c_str())) {
        return 3;
    }
    const std::string ready = "BlackFlow@Roguelike@StashedRecruitReady";
    const std::string decide = "BlackFlow@Roguelike@StashedRecruitDecide";
    const std::string leave = "BlackFlow@Roguelike@StashedRecruitLeave";
    const std::string confirm = "BlackFlow@Roguelike@StashedRecruitLeaveConfirm";
    const auto decision = Task.get(decide), button = Task.get(leave), confirmation = Task.get(confirm);
    if (!decision || !button || !confirmation) {
        return 4;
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
    const bool bounded = button->max_times == 2 && confirmation->max_times == 3 && button->reduce_other_times.empty() &&
                         confirmation->reduce_other_times.empty();
    const bool per_visit = std::ranges::count(decision->reduce_other_times, leave) == button->max_times &&
                           std::ranges::count(decision->reduce_other_times, confirm) == confirmation->max_times;
    const bool scoped = button->required_page == ready && confirmation->required_page == ready;
    const bool actual_frame =
        matches(service_frame, leave) && !matches(service_frame, confirm) && !matches(reward_frame, leave);
    std::cout << "STASHED_RECRUIT_LEAVE bounded=" << bounded << " per_visit=" << per_visit << " scoped=" << scoped
              << " actual_frame=" << actual_frame << " device_inputs=0\n";
    return bounded && per_visit && scoped && actual_frame ? 0 : 1;
}
