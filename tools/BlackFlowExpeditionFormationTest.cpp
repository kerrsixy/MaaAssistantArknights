#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "Config/Roguelike/RoguelikeTrainingConfig.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/ProcessTask.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSession.h"
#include "Task/Roguelike/RoguelikeFormationTaskPlugin.h"
#include "Task/Roguelike/RoguelikeStageEncounterTaskPlugin.h"

namespace asst
{
class BlackFlowExpeditionFormationTestAccess
{
public:
    static bool available(
        const RoguelikeFormationTaskPlugin& formation,
        const RoguelikeFormationImageAnalyzer::FormationOper& card)
    {
        return formation.formation_member_available(card);
    }

    static void observe(
        RoguelikeFormationTaskPlugin& formation,
        const cv::Mat& frame,
        const std::vector<RoguelikeFormationImageAnalyzer::FormationOper>& cards)
    {
        formation.observe_preparation(frame, cards);
    }

    static void depart(RoguelikeStageEncounterTaskPlugin& encounter, const std::string& run, int floor)
    {
        encounter.m_expedition_returns.push_back({ run, "提丰", floor, 1, RoguelikeOper { .elite = 1, .level = 80 } });
    }

    static std::size_t pending(const RoguelikeStageEncounterTaskPlugin& encounter)
    {
        return encounter.m_expedition_returns.size();
    }
};
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using A = BlackFlowExpeditionFormationTestAccess;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), fixtures(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto manifest = json::open(fixtures);
    if (!manifest) {
        return 4;
    }
    std::vector<cv::Mat> images;
    for (const auto& entry : manifest->at("frames").as_array()) {
        auto image = MAA_NS::imread(utils::path(entry.at("path").as_string()));
        if (image.empty()) {
            return 5;
        }
        images.push_back(std::move(image));
    }
    if (images.size() != 2) {
        return 6;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool pass, const char* label) {
        ++checks;
        failures += !pass;
        if (!pass) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    RoguelikeFormationImageAnalyzer away(images[0]);
    check(away.analyze("BlackFlow@RoguelikeFormationOcr"), "actual R19 failed formation is recognizable");
    const auto cards = away.get_result();
    const auto typhon = std::ranges::find_if(cards, [](const auto& x) { return x.name == "提丰"; });
    check(cards.size() == 5 && typhon != cards.end(), "five exact names still read without erasing raw page identity");
    if (typhon == cards.end()) {
        return 7;
    }
    check(
        typhon->expedition_away && typhon->expedition_away_score >= 0.95,
        "actual exact same-card exploring positive");
    check(!typhon->selected, "actual away member was not selected");
    check(
        std::ranges::count_if(cards, [](const auto& x) { return x.expedition_away; }) == 1,
        "other four actual cards remain available");
    RoguelikeFormationImageAnalyzer normal(images[1]);
    check(normal.analyze("BlackFlow@RoguelikeFormationOcr"), "actual earlier wood-corn formation is recognizable");
    check(
        std::ranges::none_of(normal.get_result(), [](const auto& x) { return x.expedition_away; }),
        "real earlier formation has no false away marker");
    RoguelikeFormationImageAnalyzer other_theme(images[0]);
    other_theme.analyze("RoguelikeFormationOcr");
    check(
        std::ranges::none_of(other_theme.get_result(), [](const auto& x) { return x.expedition_away; }),
        "generic theme analyzer does not adopt BlackFlow expedition interpretation");
    auto masked = images[0].clone();
    cv::rectangle(masked, cv::Rect(1027, 116, 115, 60), cv::Scalar(40, 40, 40), cv::FILLED);
    RoguelikeFormationImageAnalyzer grey(masked);
    check(grey.analyze("BlackFlow@RoguelikeFormationOcr"), "controlled grey card retains exact name anchors");
    check(
        std::ranges::none_of(grey.get_result(), [](const auto& x) { return x.expedition_away; }),
        "grey pixels without exploring text do not prove away");
    RoguelikeFormationImageAnalyzer blank(cv::Mat::zeros(720, 1280, CV_8UC3));
    check(!blank.analyze("BlackFlow@RoguelikeFormationOcr"), "blank does not become a valid available roster");

    auto cfg = std::make_shared<RoguelikeConfig>();
    check(cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }), "actual config");
    cfg->status().run_id = "controlled_current_run";
    ProcessTask task({}, nullptr, "ExpeditionFormationReadOnly");
    const auto encounter = task.register_plugin<RoguelikeStageEncounterTaskPlugin>(cfg, nullptr);
    const auto formation = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    encounter->set_task_ptr(&task);
    formation->set_task_ptr(&task);
    auto session = std::make_shared<blackflow::BlackFlowSession>();
    std::string error;
    check(
        session->initialize("ending1", &error) && session->set_current_floor(2, &error),
        "controlled real session floor");
    encounter->set_blackflow_session(session);
    check(!A::available(*formation, *typhon), "restart with no pending ledger still rejects actual exploring marker");
    auto without_marker = *typhon;
    without_marker.expedition_away = false;
    without_marker.expedition_away_score = -1.0;
    check(A::available(*formation, without_marker), "unknown alone is not invented departure proof");
    A::depart(*encounter, cfg->status().run_id, 2);
    check(!A::available(*formation, without_marker), "same-run same-floor actual consumer consults existing ledger");
    session->set_current_floor(1);
    check(!A::available(*formation, without_marker), "not past dispatch floor remains unavailable");
    cfg->status().run_id = "controlled_other_run";
    check(A::available(*formation, without_marker), "wrong-run pending record cannot suppress a current member");
    cfg->status().run_id = "controlled_current_run";
    session->set_current_floor(2);
    cfg->status().opers["提丰"] = RoguelikeOper { .elite = 1, .level = 80 };
    A::observe(*formation, images[0], cards);
    check(!cfg->status().opers.contains("提丰"), "real preparation consumer does not reinsert away stale training");
    check(cfg->status().opers.contains("维什戴尔"), "real preparation still commits other visible training");
    blackflow::FormationRoleProposal proposal;
    std::vector<std::string> actual;
    for (const auto& card : cards) {
        if (A::available(*formation, card)) {
            proposal.requested_members.push_back(card.name);
        }
        if (card.selected) {
            actual.push_back(card.name);
        }
    }
    check(
        proposal.requested_members.size() == 4 && actual.size() == 4 &&
            blackflow::verify_formation_selected_set(proposal, actual),
        "four eligible requested members match all raw actual selected names");
    actual.push_back("提丰");
    check(
        !blackflow::verify_formation_selected_set(proposal, actual),
        "unexpected away selected member is not erased to wash strict closure green");
    session->set_current_floor(3);
    check(A::available(*formation, without_marker), "next floor marker-cleared card is eligible for fresh E2 read");
    check(!A::available(*formation, *typhon), "next floor still-visible exploring marker remains rejected");
    RoguelikeOper returned { .elite = 2, .level = 80 };
    returned.preparation.operator_id = RoguelikeTraining.unique_identity("提丰");
    returned.preparation.training_sequence = 20;
    cfg->status().opers["提丰"] = returned;
    encounter->observe_blackflow_expedition_returns();
    check(A::pending(*encounter) == 0, "original return observer consumes controlled fresh E2/new-sequence evidence");
    check(A::available(*formation, without_marker), "return is not permanently quarantined");
    std::ofstream(output / L"formation_expedition.json") << json::object {
        { "checks", checks },
        { "failures", failures },
        { "actual_away_text_score", typhon->expedition_away_score },
        { "devices", 0 },
        { "controller_inputs", 0 },
        { "full_reselect_executed", false },
        { "return_e2_is_controlled_not_a_current_return_image", true },
        { "origin_continuity_qualified", false },
    };
    std::cout << "EXPEDITION_FORMATION checks=" << checks << " failures=" << failures << " inputs=0\n";
    return failures ? 1 : 0;
}
