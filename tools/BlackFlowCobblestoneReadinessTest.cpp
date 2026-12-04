#include <filesystem>
#include <iostream>

#include "AsstCaller.h"
#include "Config/Roguelike/BlackFlow/BlackFlowNodeExecutionConfig.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/BlackFlow/BlackFlowCombatReadiness.h"

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path root(argv[1]), output(argv[2]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(root.native()).c_str())) {
        return 3;
    }
    BlackFlowRecruitmentDutyCatalog catalog;
    const auto resource = root / "resource";
    const auto blackflow = resource / "roguelike/BlackFlow";
    const auto profile = BlackFlowNodeExecution.combat_readiness_profile("圆石技艺");
    if (!profile || !catalog.load(
                        blackflow / "recruitment_duties.json",
                        blackflow / "operator_training.json",
                        resource / "battle_data.json")) {
        return 4;
    }
    auto current = [](const char* name, int elite, int level, int skill) {
        RoguelikeOper oper;
        oper.elite = elite;
        oper.level = level;
        auto& prep = oper.preparation;
        prep.operator_id = RoguelikeTraining.unique_identity(name);
        prep.training_sequence = 10;
        prep.selection_sequence = 10;
        prep.selected_skill = skill;
        prep.displayed_skill_levels[skill - 1] = 7;
        return oper;
    };
    RoguelikeStatus status;
    status.run_id = "controlled-cobblestone-geometry";
    status.opers["维什戴尔"] = current("维什戴尔", 2, 90, 3);
    status.opers["机械师"] = current("机械师", 2, 90, 3);
    status.opers["卡达"] = current("卡达", 1, 60, 2);
    status.opers["凯尔希·思衡托"] = current("凯尔希·思衡托", 1, 80, 2);
    const auto readiness = [&] {
        return evaluate_combat_readiness(profile->get(), catalog, status, "Bilibili", "100000001", "维什戴尔").state;
    };
    const bool unsupported = readiness() != CombatReadinessState::Supported;
    status.opers["纯烬艾雅法拉"] = current("纯烬艾雅法拉", 1, 80, 1);
    const bool supported = readiness() == CombatReadinessState::Supported;
    status.opers.at("纯烬艾雅法拉").preparation = {};
    const bool unknown = readiness() != CombatReadinessState::Supported;
    std::cout << "COBBLESTONE_READINESS missing=" << unsupported << " covered=" << supported
              << " unverified=" << unknown << " device_inputs=0\n";
    return unsupported && supported && unknown ? 0 : 1;
}
