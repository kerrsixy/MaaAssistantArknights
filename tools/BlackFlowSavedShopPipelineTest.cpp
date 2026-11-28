#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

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
    const std::filesystem::path logs(L"D:/dsh/明日方舟/日志/blackflow_release_stability_20261128");
    const auto shop = MAA_NS::imread(logs / "b_party_shop_continue_15b/after_run.png");
    const auto grid = MAA_NS::imread(logs / "r15_formation_frames_01/mumu_capture_only/capture_05.png");
    const auto list = MAA_NS::imread(logs / "r15_roster_frames_01/mumu_capture_only/capture_05.png");
    const auto modal = MAA_NS::imread(logs / "b_party_shop_continue_15a/after_run.png");
    if (shop.empty() || grid.empty() || list.empty() || modal.empty()) {
        return 4;
    }
    int checks = 0, failures = 0;
    json::array rows;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        rows.emplace_back(json::object { { "test", label }, { "passed", pass } });
    };
    const auto hit = [](const cv::Mat& image, TaskList tasks) {
        PipelineAnalyzer analyzer(image);
        analyzer.set_tasks(std::move(tasks));
        return analyzer.analyze();
    };
    const std::string open = "BlackFlow@Roguelike@SavedShopOpenFormation";
    const std::string back = "BlackFlow@Roguelike@SavedShopFormationBack";
    const std::string shop_anchor = "BlackFlow@Roguelike@SavedShopFormationShopAnchor";
    const std::string formation_anchor = "BlackFlow@Roguelike@SavedShopFormationPage";
    check(!Task.get(shop_anchor)->required_page.empty(), "published7a shop guard contains nested required page");
    check(
        Task.get(Task.get(back)->required_page)->action == ProcessTaskAction::ClickSelf,
        "published7a back guard points at an action task");
    check(!hit(shop, { open }), "published7a pipeline refuses actual shop footer due nested guard");
    check(!hit(grid, { back }), "published7a pipeline refuses actual formation back due clickable guard");
    if (!Task.load(candidate / "resource/tasks/Roguelike/BlackFlow.json")) {
        return 5;
    }
    for (const auto& name : { shop_anchor, formation_anchor }) {
        const auto guard = Task.get(name);
        check(
            guard && guard->algorithm != AlgorithmType::JustReturn && guard->required_page.empty() &&
                guard->excluded_pages.empty() && guard->action == ProcessTaskAction::DoNothing,
            "candidate guard is a pure positive leaf under actual Pipeline contract");
    }
    const auto opened = hit(shop, { open });
    check(opened && opened->task_ptr->name == open, "actual shop footer accepted through full production Pipeline");
    const auto entry_chain = hit(shop, { "BlackFlow@Roguelike@SavedShopContinue", open });
    check(
        entry_chain && entry_chain->task_ptr->name == open,
        "actual shop saved-root candidate list reaches guarded footer");
    check(hit(shop, { shop_anchor }).has_value(), "pure shop leave anchor recognizes actual shop");
    const auto returned = hit(grid, { back });
    check(
        returned && returned->task_ptr->name == back,
        "actual confirmed formation grid accepts guarded return through Pipeline");
    check(hit(grid, { formation_anchor }).has_value(), "pure grid header recognizes confirmed formation page");
    check(!hit(shop, { back }), "shop is not mistaken for formation back page");
    check(!hit(list, { back }), "quick list cannot be mistaken for confirmed formation grid");
    check(!hit(grid, { open }), "formation grid cannot trigger shop footer");
    check(!hit(list, { open }), "quick list cannot trigger shop footer");
    check(!hit(modal, { open }), "daily supply modal cannot trigger shop footer");
    check(!hit(modal, { back }), "daily supply modal cannot trigger formation back");
    check(!hit(list, { formation_anchor }), "quick list has no grid quick-formation header");
    check(!hit(grid, { shop_anchor }), "formation grid has no shop leave anchor");
    const cv::Mat blank(720, 1280, CV_8UC3, cv::Scalar::all(0));
    check(!hit(blank, { open }), "blank screen has no footer authority");
    check(!hit(blank, { back }), "blank screen has no back authority");
    check(
        Task.get(back)->next == TaskList { "BlackFlow@Roguelike@SavedShopReady" },
        "successful back still reaches full fresh-party and shop gate");
    check(
        Task.get(open)->next == TaskList { "BlackFlow@Roguelike@QuickFormation" },
        "footer still reaches canonical formation plugin entry");
    std::ofstream file(output / "results.json");
    file << json::object { { "checks", checks },
                           { "failures", failures },
                           { "source", "actual_frames_full_production_PipelineAnalyzer" },
                           { "device_inputs", 0 },
                           { "results", std::move(rows) } };
    std::cout << "checks " << checks << " failures " << failures << '\n';
    return failures == 0 ? 0 : 1;
}
