#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"
#include <filesystem>
#include <fstream>
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) {
        return 2;
    }
    using namespace asst;
    const std::filesystem::path repo(argv[1]), fixtures(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(repo.native()).c_str())) {
        return 3;
    }
    int checks = 0, failures = 0;
    json::array results;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        results.emplace_back(json::object { { "test", label }, { "passed", pass } });
    };
    const auto hit = [](const cv::Mat& image, const std::string& name) {
        PipelineAnalyzer analyzer(image);
        analyzer.set_tasks({ name });
        return analyzer.analyze();
    };
    const std::string entry = "BlackFlow@Roguelike@CurrentHomeTerminalClick";
    const std::string modal = "BlackFlow@Roguelike@HomeCurrencyExchangeModal";
    const auto task = Task.get(entry);
    const auto guard = Task.get(modal);
    check(
        guard && guard->required_page.empty() && guard->excluded_pages.empty() &&
            guard->action == ProcessTaskAction::DoNothing && guard->algorithm != AlgorithmType::JustReturn,
        "exchange guard is a read-only image-backed leaf");
    check(task && !task->required_page.empty(), "terminal entry retains independent home-page evidence");
    if (!task) {
        return 4;
    }
    check(
        !task->rect_move.empty() && task->rect_move.width > 0 && task->rect_move.height > 0,
        "ClickSelf consumer receives a nonempty terminal-card click area");
    const auto home = MAA_NS::imread(fixtures / "home.png");
    const auto exchange = MAA_NS::imread(fixtures / "exchange.png");
    const auto shop = MAA_NS::imread(fixtures / "shop.png");
    if (home.empty() || exchange.empty() || shop.empty()) {
        return 5;
    }
    check(!hit(home, modal), "actual clean home does not falsely match exchange dialog");
    const auto entrance = hit(home, entry);
    check(entrance.has_value(), "actual home still admits terminal entry");
    if (entrance) {
        const auto title = entrance->rect;
        const auto target = title.move(task->rect_move);
        check(title.y + title.height / 2 < 155, "actual decorative terminal title overlaps top control band");
        check(
            target.y + target.height / 2 >= 180 && target.y + target.height / 2 <= 300 &&
                target.x + target.width / 2 >= 850 && target.x + target.width / 2 <= 1100,
            "title-relative click lands inside the actual terminal card body");
    }
    check(hit(exchange, modal).has_value(), "actual exchange dialog is positively recognized");
    check(!hit(exchange, entry), "actual exchange dialog cannot issue a terminal input");
    check(!hit(shop, entry), "actual shop cannot issue a home terminal input");
    const cv::Mat blank = cv::Mat::zeros(720, 1280, CV_8UC3);
    check(!hit(blank, entry), "blank or unknown page cannot issue a terminal input");
    std::ofstream(output / "checks.json") << json::value(
                                                 json::object { { "checks", checks },
                                                                { "failures", failures },
                                                                { "device_inputs", 0 },
                                                                { "results", results } })
                                                 .format();
    std::cout << "HOME_TERMINAL checks=" << checks << " failures=" << failures << " device_inputs=0\n";
    return failures ? 1 : 0;
}
