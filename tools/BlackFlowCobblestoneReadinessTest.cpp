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
    const auto jungle = BlackFlowNodeExecution.combat_readiness_profile("丛林法则");
    const auto requiem = BlackFlowNodeExecution.combat_readiness_profile("安魂节起义");
    if (!profile || !jungle || !requiem ||
        !catalog.load(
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

    status.run_id = "controlled-jungle-law-geometry";
    status.opers.erase("纯烬艾雅法拉");
    status.opers["机械师"] = current("机械师", 2, 90, 2);
    status.opers["凯尔希·思衡托"] = current("凯尔希·思衡托", 2, 90, 2);
    status.opers["号角"] = current("号角", 2, 90, 3);
    status.opers["桃金娘"] = current("桃金娘", 1, 60, 1);
    status.opers["伊桑"] = current("伊桑", 2, 70, 2);
    const auto jungle_readiness = [&] {
        return evaluate_combat_readiness(jungle->get(), catalog, status, "Bilibili", "100000001", "维什戴尔", true)
            .state;
    };
    const bool jungle_lacks_direct_healing = jungle_readiness() == CombatReadinessState::Missing;
    status.opers["纯烬艾雅法拉"] = current("纯烬艾雅法拉", 2, 90, 1);
    const bool jungle_has_necessary_healer = jungle_readiness() == CombatReadinessState::Supported;
    status.opers.at("纯烬艾雅法拉").preparation = {};
    const bool jungle_unverified = jungle_readiness() == CombatReadinessState::Unknown;
    std::cout << "JUNGLE_READINESS missing=" << jungle_lacks_direct_healing
              << " covered=" << jungle_has_necessary_healer << " unverified=" << jungle_unverified
              << " device_inputs=0\n";

    status.run_id = "observed-requiem-roster";
    status.opers.erase("纯烬艾雅法拉");
    status.opers.erase("号角");
    status.opers.erase("桃金娘");
    status.opers.erase("伊桑");
    status.opers["机械师"] = current("机械师", 1, 80, 2);
    status.opers["梅"] = current("梅", 1, 60, 1);
    status.opers["圣聆初雪"] = current("圣聆初雪", 1, 80, 2);
    const auto requiem_readiness = [&] {
        return evaluate_combat_readiness(requiem->get(), catalog, status, "Bilibili", "100000001", "维什戴尔", true)
            .state;
    };
    const bool requiem_lacks_direct_healing = requiem_readiness() == CombatReadinessState::Missing;
    status.opers["清流"] = current("清流", 1, 60, 1);
    const bool requiem_has_lower_healer = requiem_readiness() == CombatReadinessState::Supported;
    status.opers.at("清流").preparation = {};
    const bool requiem_unverified = requiem_readiness() == CombatReadinessState::Unknown;
    std::cout << "REQUIEM_READINESS missing=" << requiem_lacks_direct_healing << " covered=" << requiem_has_lower_healer
              << " unverified=" << requiem_unverified << " device_inputs=0\n";
    return unsupported && supported && unknown && jungle_lacks_direct_healing && jungle_has_necessary_healer &&
                   jungle_unverified && requiem_lacks_direct_healing && requiem_has_lower_healer && requiem_unverified
               ? 0
               : 1;
}
