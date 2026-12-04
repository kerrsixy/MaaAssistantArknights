#include <iostream>

#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "Vision/Roguelike/BlackFlow/BlackFlowLifeGameAnalyzer.h"

int main(int argc, char** argv)
{
    using asst::blackflow::BlackFlowLifeGameAnalyzer;
    const std::pair complete { 67, 67 };
    const std::pair unfinished { 66, 67 };
    int checks = 0;
    int failures = 0;
    const auto expect = [&](bool ok, std::string_view label) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };

    expect(BlackFlowLifeGameAnalyzer::parse_collected("67/67") == complete, "plain completion counter");
    expect(BlackFlowLifeGameAnalyzer::parse_collected("66 / 67") == unfinished, "plain unfinished counter");
    expect(BlackFlowLifeGameAnalyzer::parse_collected(".67/67", 67) == complete, "observed completion OCR variation");
    expect(!BlackFlowLifeGameAnalyzer::parse_collected(".67/67"), "leading punctuation requires completion evidence");
    expect(!BlackFlowLifeGameAnalyzer::parse_collected(".66/67", 67), "an unfinished reading is rejected");
    expect(!BlackFlowLifeGameAnalyzer::parse_collected(".66/66", 67), "a different catalog size is rejected");
    expect(!BlackFlowLifeGameAnalyzer::parse_collected("..67/67", 67), "multiple leading dots are rejected");
    expect(!BlackFlowLifeGameAnalyzer::parse_number(".6"), "point balance remains strictly numeric");

    if (argc != 3 || !AsstSetUserDir(argv[2]) || !AsstLoadResource(argv[1])) {
        return 2;
    }
    const auto defeat_return = asst::Task.get("BlackFlow@Roguelike@ClickToStartPointAfterFailed");
    const auto general_return = asst::Task.get("BlackFlow@Roguelike@ClickToStartPoint");
    const auto life_game = asst::Task.get("BlackFlow@Roguelike@LifeGameLobby");
    expect(
        defeat_return && !defeat_return->next.empty() &&
            defeat_return->next.front() == "BlackFlow@Roguelike@LifeGameLobby",
        "defeat return visits Life Game before checking the next start limit");
    expect(
        general_return && general_return->next.size() > 1 &&
            general_return->next[1] == "BlackFlow@Roguelike@LifeGameLobby",
        "general settlement return visits Life Game before checking the next start limit");
    expect(
        life_game && life_game->next == std::vector<std::string> { "BlackFlow@Roguelike@StartExplore" },
        "the next exploration still passes through its guarded start task");
    std::cout << "LIFE_GAME checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
